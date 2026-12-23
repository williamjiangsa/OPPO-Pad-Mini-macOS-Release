// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO Pad Mini (OPD2515): s2idle sequencer kernel glue (Phase C, skeleton only).
//
// No existing driver is registered here. Serial commands:
//   pm suspendlist         — registered drivers + off-order
//   pm suspend dryrun      — prepare + cancel rollback, never off()
#include "Opd2515Suspend.h"
#include "Opd2515SuspendProto.h"

#include <kern/clock.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <stdint.h>
#include <string.h>

extern "C" {
void sm8845_usbcon_printf(const char *fmt, ...) __printflike(1, 2);
void sm8845_usbcon_register_cmd(int (*fn)(const char *line));
}

using namespace opd2515_suspend;

namespace {

enum { kCmdList = 1u, kCmdDry = 2u };

static Sequencer     gSeq;
static bool          gInited = false;
static thread_call_t gWork = nullptr;
static volatile uint32_t gPending = 0u;

uint64_t kernelNowMs(void *) {
    uint64_t abs = mach_absolute_time();
    uint64_t ns = 0ULL;
    absolutetime_to_nanoseconds(abs, &ns);
    return ns / 1000000ULL;
}

} // namespace

extern "C" int opd2515_enter_platform_sleep(void) {
    // =====================================================================
    // STUB — Phase C slice 1 does NOT idle the SoC.
    //
    // Next owner (LPM / PSCI, patch 0014) must replace this body with:
    //
    //   1. Watchdog: stop feeding any CPU-local timer. CX collapse makes
    //      SoC timer IRQs unreachable — this is onepluspad's #1 s2idle
    //      footgun. Arm a PMIC RTC alarm (Opd2515Rtc) as the only feed
    //      and as a deadman to resume if wake sources fail.
    //   2. Park application CPUs; keep ONE boot CPU in a low-rate poll of
    //      wake sources. First wake sources: power button + hall lid.
    //      USB / volume / keyboard exist on onepluspad but stay OFF until
    //      those drivers join the contract.
    //   3. Deliver PSCI CPU_SUSPEND SS3 using patch 0014's *manual* path
    //      only (`opd2515_psci_idle_set_mode(3)` / `pm idle ss3`).
    //      State id is OPD2515 `0x0200b354` (live.dts), NOT onepluspad's
    //      `0x0200c354`. Do NOT auto-enable SS3. SMC #0 (not HVC/Gunyah).
    //   4. On wake: return 0 so the sequencer enters Resuming and calls
    //      on() in reverse off-order. Return <0 to force the same resume
    //      path but with a platform fail record.
    //
    // UFS must already be off (priority band kOpdPrioStorage) before any
    // RPMh MC0/SH0 vote is dropped — DDR <16.5 GB/s with live UFS DMA
    // corrupts APFS hashes (HARDWARE_REFERENCE.md:16).
    // =====================================================================
    return 0;
}

namespace {

int platformSleepThunk(void *) {
    return opd2515_enter_platform_sleep();
}

void dumpList() {
    sm8845_usbcon_printf("\r\n[pm] suspend state=%s n=%u timeout=%ums (off-order, low prio first)\r\n",
                         seqStateName(gSeq.state), gSeq.n, gSeq.stepTimeoutMs);
    if (gSeq.n == 0u) {
        sm8845_usbcon_printf("[pm] suspendlist: none registered (drivers opt in later)\r\n");
        return;
    }
    for (uint8_t i = 0u; i < gSeq.n; ++i) {
        const Opd2515PowerDriver &d = seqOffSlotC(gSeq, i);
        sm8845_usbcon_printf("  [%u] prio=%u can_cancel=%u %s\r\n",
                             i, d.priority, d.canCancel, d.name ? d.name : "?");
    }
}

void runDry() {
    const int rc = seqRun(gSeq, true);
    sm8845_usbcon_printf(
        "\r\n[pm] suspend dryrun: rc=%d state=%s end=%u prepared=%u offed=%u (must be 0) "
        "fail=%u phase=%u code=%u name=%s\r\n",
        rc, seqStateName(gSeq.state), gSeq.endReason, gSeq.prepared, gSeq.offed,
        gSeq.failCount, gSeq.lastFail.phase, gSeq.lastFail.code,
        gSeq.lastFail.name[0] ? gSeq.lastFail.name : "-");
}

void onWork(thread_call_param_t, thread_call_param_t) {
    for (;;) {
        const uint32_t m = __atomic_exchange_n(&gPending, 0u, __ATOMIC_ACQ_REL);
        if (m == 0u) break;
        if (m & kCmdList) dumpList();
        if (m & kCmdDry)  runDry();
    }
}

void queueCmd(uint32_t bits) {
    __atomic_fetch_or(&gPending, bits, __ATOMIC_ACQ_REL);
    if (gWork) thread_call_enter(gWork);
}

int cmdSuspend(const char *line) {
    if (!line) return 0;
    if (strcmp(line, "pm suspendlist") == 0 || strcmp(line, "pm suspend list") == 0) {
        queueCmd(kCmdList);
        return 1;
    }
    if (strcmp(line, "pm suspend dryrun") == 0 || strcmp(line, "pm suspend dry-run") == 0) {
        queueCmd(kCmdDry);
        return 1;
    }
    return 0;
}

} // namespace

extern "C" void opd2515_suspend_init(void) {
    if (gInited) return;
    seqInit(gSeq, kernelNowMs, nullptr, kDefaultTimeoutMs);
    gSeq.enterPlatformSleep = platformSleepThunk;
    gWork = thread_call_allocate(onWork, nullptr);
    if (!gWork) return;
    sm8845_usbcon_register_cmd(cmdSuspend);
    gInited = true;
}

extern "C" int opd2515_power_register(const Opd2515PowerDriver *d) {
    if (!d) return -1;
    if (!gInited) opd2515_suspend_init();
    return seqRegister(gSeq, *d);
}

extern "C" void opd2515_suspend_request_cancel(void) {
    seqRequestCancel(gSeq);
}

extern "C" int opd2515_suspend_dryrun(void) {
    if (!gInited) opd2515_suspend_init();
    return seqRun(gSeq, true);
}

extern "C" int opd2515_suspend_go(void) {
    if (!gInited) opd2515_suspend_init();
    return seqRun(gSeq, false);
}

extern "C" uint8_t opd2515_suspend_state(void) {
    return gSeq.state;
}

extern "C" uint32_t opd2515_suspend_driver_count(void) {
    return gSeq.n;
}

extern "C" int opd2515_suspend_copy_fail(Opd2515SuspendFail *out) {
    if (!out) return -1;
    *out = gSeq.lastFail;
    return 0;
}
