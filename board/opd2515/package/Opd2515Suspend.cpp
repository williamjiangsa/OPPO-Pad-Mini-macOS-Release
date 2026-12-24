// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO Pad Mini (OPD2515): s2idle sequencer kernel glue (Phase C slice 2).
//
// Default-off: opd-sleep-en=0 keeps the 45s HID keepalive and never auto-runs
// the sequencer. opd-sleep-en=1 attaches IOPMrootDomain sleep/wake interest
// (same hook AWDL uses) and maps WillSleep → suspend_go(), wake → cancel.
// That still FAKE-sleeps until `s6 sleep on` sets platform_live (PWR-03).
//
// Serial:
//   s6 sleep on|off|status — Hot-Toggle 0048 s2idle core (default OFF)
//   pm suspendlist         — registered drivers + off-order
//   pm suspend dryrun      — prepare + cancel rollback, never off()
//   pm sleep status        — opd-sleep-en / interest / last sleep+wake
//   pm sleepstatus         — alias (ThermalPower currently swallows `pm sleep *`)
//   pm suspend status      — alias
#include "Opd2515Suspend.h"
#include "Opd2515SuspendProto.h"
#include "Opd2515S2idleProto.h"
#include "Opd2515NetProto.h"
#include "Opd2515PlatformSleep.h"
#include "Opd2515PeriphSleep.h"
#include "Opd2515PeriphSleepProto.h"
#include "Opd2515Usb.h"

#include <IOKit/IOLib.h>
#include <IOKit/IOMessage.h>
#include <IOKit/IOService.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <kern/clock.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>

extern "C" {
void sm8845_usbcon_printf(const char *fmt, ...) __printflike(1, 2);
void sm8845_usbcon_register_cmd(int (*fn)(const char *line));
void sm8845_usbcon_set_s2idle(int on);
uint32_t sm8845_usbcon_s2idle_busy(void);
}

using namespace opd2515_suspend;
using namespace opd2515_s2i;
using namespace opd2515_periph_sleep;

namespace {

enum {
    kCmdList     = 1u << 0,
    kCmdDry      = 1u << 1,
    kCmdGo       = 1u << 2,
    kCmdStatus   = 1u << 3,
    kCmdInterest = 1u << 4,
};

static Sequencer     gSeq;
static bool          gInited = false;
static thread_call_t gWork = nullptr;
static volatile uint32_t gPending = 0u;

// Boot-arg opd-sleep-en. Default 0: HID keepalive stays, sequencer is dryrun-only.
static volatile uint32_t gSleepEn = 0u;
static volatile uint32_t gInterestOn = 0u;
static volatile uint32_t gInterestTries = 0u;
// 0 until `s6 sleep on`. opd-sleep-en alone does not set this.
static volatile uint32_t gPlatformLive = 0u;

static volatile uint32_t gLastSleepMsg = 0u;
static volatile uint32_t gLastWakeMsg  = 0u;
static volatile uint64_t gLastSleepMs  = 0ULL;
static volatile uint64_t gLastWakeMs   = 0ULL;
static volatile int      gLastGoRc     = 0;
static volatile uint32_t gSleepGoN     = 0u;
static volatile uint32_t gSleepWakeN   = 0u;
static volatile uint32_t gFakeWarnN    = 0u;

// USB console s2idle adapter (cross-layer: 0046 exports).
static opd2515_net_sus::Machine gConSus;
static uint32_t gConReg = 0u;

int conPrepare(void *) {
    if (sm8845_usbcon_s2idle_busy()) return -1;
    return opd2515_net_sus::prepare(gConSus);
}

int conOff(void *) {
    const int started = opd2515_net_sus::beginOff(gConSus);
    if (started < 0) return started;
    sm8845_usbcon_set_s2idle(1);
    opd2515_usb_on_usbcon_s2idle(1);
    (void)opd2515_net_sus::drainTick(gConSus, 0u, 0u);
    (void)opd2515_net_sus::markGated(gConSus);
    sm8845_usbcon_printf("[usbcon] s2idle OFF (poll %s)\r\n",
                         gConSus.conKeepPoll ? "250ms debug" : "paused");
    return 0;
}

int conOn(void *) {
    const int need = opd2515_net_sus::beginOn(gConSus);
    if (need == 0) return 0;
    sm8845_usbcon_set_s2idle(0);
    opd2515_net_sus::finishOn(gConSus);
    opd2515_usb_on_usbcon_s2idle(0);
    sm8845_usbcon_printf("[usbcon] s2idle ON (4ms poll restored)\r\n");
    return 0;
}

int periphPrepare(void *) {
    return opd2515_periph_sleep_prepare();
}
int periphOff(void *) {
    return opd2515_periph_sleep_off();
}
int periphOn(void *) {
    return opd2515_periph_sleep_on();
}

void registerPeriphContract() {
    static volatile uint32_t sReg = 0u;
    if (__atomic_exchange_n(&sReg, 1u, __ATOMIC_ACQ_REL) != 0u) return;
    static const Opd2515PowerDriver kDrv = {
        "periph", kOpdPrioAudio, 1u, periphPrepare, periphOff, periphOn, nullptr
    };
    const int rc = opd2515_power_register(&kDrv);
    sm8845_usbcon_printf("[periph] power contract register rc=%d (prio=%u, default OFF)\r\n",
                         rc, kOpdPrioAudio);
}

void registerConsoleContract() {
    if (__atomic_exchange_n(&gConReg, 1u, __ATOMIC_ACQ_REL) != 0u) return;
    opd2515_net_sus::init(gConSus, opd2515_net_sus::kUsbCon);
    uint32_t keep = 0u;
    (void)PE_parse_boot_argn("opd-con-sleep", &keep, sizeof(keep));
    gConSus.conKeepPoll = keep ? 1u : 0u;
    static const Opd2515PowerDriver kDrv = {
        "usbcon", kOpdPrioNet, 1u, conPrepare, conOff, conOn, nullptr
    };
    const int rc = opd2515_power_register(&kDrv);
    sm8845_usbcon_printf("[usbcon] power contract register rc=%d (prio=%u opd-con-sleep=%u)\r\n",
                         rc, kOpdPrioNet, gConSus.conKeepPoll);
}

uint64_t kernelNowMs(void *) {
    uint64_t abs = mach_absolute_time();
    uint64_t ns = 0ULL;
    absolutetime_to_nanoseconds(abs, &ns);
    return ns / 1000000ULL;
}

void queueCmd(uint32_t bits);

} // namespace

extern "C" int opd2515_enter_platform_sleep(void) {
    // PWR-03: sequencer already ran prepare/off (UFS AHIT=0→UIC, usbcon, T1/T6
    // stay as IOKit coordination). PlatformSleep settle + patch 0048 freeze.
    // Default OFF: without `s6 sleep on`, platform_live=0 and seqRun skips this.
    return opd2515_platform_sleep_enter();
}

namespace {

int platformSleepThunk(void *) {
    return opd2515_enter_platform_sleep();
}

void tryRegisterInterest();

IOReturn sleepInterest(void *, void *, natural_t message, IOService *, void *, vm_size_t) {
    const uint64_t now = kernelNowMs(nullptr);
    if (message == kIOMessageSystemWillSleep) {
        __atomic_store_n(&gLastSleepMsg, message, __ATOMIC_RELEASE);
        __atomic_store_n(&gLastSleepMs, now, __ATOMIC_RELEASE);
        __atomic_fetch_add(&gSleepGoN, 1u, __ATOMIC_RELAXED);
        if (__atomic_load_n(&gSleepEn, __ATOMIC_ACQUIRE) != 0u) {
            queueCmd(kCmdGo);
        }
    } else if (message == kIOMessageSystemHasPoweredOn ||
               message == kIOMessageSystemWillNotSleep) {
        __atomic_store_n(&gLastWakeMsg, message, __ATOMIC_RELEASE);
        __atomic_store_n(&gLastWakeMs, now, __ATOMIC_RELEASE);
        __atomic_fetch_add(&gSleepWakeN, 1u, __ATOMIC_RELAXED);
        seqRequestCancel(gSeq);
    }
    return kIOReturnSuccess;
}

void tryRegisterInterest() {
    if (__atomic_load_n(&gInterestOn, __ATOMIC_ACQUIRE) != 0u) return;
    if (__atomic_load_n(&gSleepEn, __ATOMIC_ACQUIRE) == 0u) return;
    if (!IOService::getPMRootDomain()) return;
    // Same hook as AWDL (Opd2515WifiAwdl.cpp). Return type is IONotifier*;
    // a non-null root domain is the attach predicate used in-tree.
    (void)registerSleepWakeInterest(sleepInterest, nullptr, nullptr);
    __atomic_store_n(&gInterestOn, 1u, __ATOMIC_RELEASE);
    sm8845_usbcon_printf("[pm] sleep interest attached (opd-sleep-en=1)\r\n");
}

void scheduleInterestRetry() {
    if (!gWork) return;
    if (__atomic_load_n(&gSleepEn, __ATOMIC_ACQUIRE) == 0u) return;
    if (__atomic_load_n(&gInterestOn, __ATOMIC_ACQUIRE) != 0u) return;
    const uint32_t tries = __atomic_load_n(&gInterestTries, __ATOMIC_ACQUIRE);
    if (tries >= 5u) return;
    __atomic_store_n(&gInterestTries, tries + 1u, __ATOMIC_RELEASE);
    uint64_t delta = 0ULL;
    nanoseconds_to_absolutetime(2000000000ULL, &delta);
    __atomic_fetch_or(&gPending, kCmdInterest, __ATOMIC_ACQ_REL);
    thread_call_enter_delayed(gWork, mach_absolute_time() + delta);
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

void dumpSleepStatus() {
    tryRegisterInterest();
    const uint32_t en = __atomic_load_n(&gSleepEn, __ATOMIC_ACQUIRE);
    const uint32_t interest = __atomic_load_n(&gInterestOn, __ATOMIC_ACQUIRE);
    const uint32_t live = __atomic_load_n(&gPlatformLive, __ATOMIC_ACQUIRE);
    const uint8_t skip = seqComputeSkipPlatform(gSeq.n, static_cast<uint8_t>(live ? 1u : 0u));
    sm8845_usbcon_printf(
        "\r\n[pm] sleep status: opd-sleep-en=%u interest=%u n=%u platform_live=%u "
        "s2i_core=%u skip=%u state=%s\r\n",
        en, interest, gSeq.n, live, opd2515_platform_sleep_core_on(), skip,
        seqStateName(gSeq.state));
    sm8845_usbcon_printf(
        "[pm] sleep last: sleep_msg=0x%x sleep_ms=%llu wake_msg=0x%x wake_ms=%llu "
        "go_rc=%d go_n=%u wake_n=%u end=%s fake_warn=%u\r\n",
        __atomic_load_n(&gLastSleepMsg, __ATOMIC_ACQUIRE),
        __atomic_load_n(&gLastSleepMs, __ATOMIC_ACQUIRE),
        __atomic_load_n(&gLastWakeMsg, __ATOMIC_ACQUIRE),
        __atomic_load_n(&gLastWakeMs, __ATOMIC_ACQUIRE),
        __atomic_load_n(&gLastGoRc, __ATOMIC_ACQUIRE),
        __atomic_load_n(&gSleepGoN, __ATOMIC_ACQUIRE),
        __atomic_load_n(&gSleepWakeN, __ATOMIC_ACQUIRE),
        seqEndName(gSeq.endReason),
        __atomic_load_n(&gFakeWarnN, __ATOMIC_ACQUIRE));
}

void runDry() {
    const int rc = seqRun(gSeq, true);
    sm8845_usbcon_printf(
        "\r\n[pm] suspend dryrun: rc=%d state=%s end=%s prepared=%u offed=%u (must be 0) "
        "fail=%u phase=%u code=%u name=%s\r\n",
        rc, seqStateName(gSeq.state), seqEndName(gSeq.endReason), gSeq.prepared, gSeq.offed,
        gSeq.failCount, gSeq.lastFail.phase, gSeq.lastFail.code,
        gSeq.lastFail.name[0] ? gSeq.lastFail.name : "-");
}

int runGoLocked() {
    const uint8_t live = static_cast<uint8_t>(
        __atomic_load_n(&gPlatformLive, __ATOMIC_ACQUIRE) ? 1u : 0u);
    gSeq.skipPlatform = seqComputeSkipPlatform(gSeq.n, live);
    if (gSeq.skipPlatform) {
        __atomic_fetch_add(&gFakeWarnN, 1u, __ATOMIC_RELAXED);
        sm8845_usbcon_printf(
            "\r\n[pm] sleep FAKE: n=%u platform_live=%u — prepare/off then immediate resume "
            "(need `s6 sleep on` and registered drivers; will not hang)\r\n",
            gSeq.n, live);
    }
    return seqRun(gSeq, false);
}

void runGo() {
    const int rc = runGoLocked();
    __atomic_store_n(&gLastGoRc, rc, __ATOMIC_RELEASE);
    opd2515_platform_sleep_resume_done();
    sm8845_usbcon_printf(
        "\r\n[pm] sleep go: rc=%d state=%s end=%s skip=%u prepared=%u offed=%u resumed=%u\r\n",
        rc, seqStateName(gSeq.state), seqEndName(gSeq.endReason), gSeq.skipPlatform,
        gSeq.prepared, gSeq.offed, gSeq.resumed);
}

void onWork(thread_call_param_t, thread_call_param_t) {
    for (;;) {
        const uint32_t m = __atomic_exchange_n(&gPending, 0u, __ATOMIC_ACQ_REL);
        if (m == 0u) break;
        if (m & kCmdInterest) {
            tryRegisterInterest();
            scheduleInterestRetry();
        }
        if (m & kCmdList)   dumpList();
        if (m & kCmdStatus) dumpSleepStatus();
        if (m & kCmdDry)    runDry();
        if (m & kCmdGo)     runGo();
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
    // `pm sleep status` is the requested name. ThermalPower.cpp currently
    // matches any `pm sleep <arg>` first and will steal this string until
    // a one-line exclusion is added there. `pm sleepstatus` / `pm suspend status`
    // do not collide and work today.
    if (strcmp(line, "pm sleep status") == 0 ||
        strcmp(line, "pm sleepstatus") == 0 ||
        strcmp(line, "pm suspend status") == 0) {
        queueCmd(kCmdStatus);
        return 1;
    }
    return 0;
}

int handleS6Sleep(const char *arg) {
    const uint8_t tok = parseS6SleepArg(arg);
    if (tok == kS6SleepBad) {
        sm8845_usbcon_printf("\r\n[s6] sleep: unknown; try 's6 sleep on|off|status'\r\n");
        return 1;
    }
    if (tok == kS6SleepOn) {
        __atomic_store_n(&gSleepEn, 1u, __ATOMIC_RELEASE);
        opd2515_platform_sleep_set_core(1u);
        __atomic_store_n(&gPlatformLive, 1u, __ATOMIC_RELEASE);
        tryRegisterInterest();
        scheduleInterestRetry();
        sm8845_usbcon_printf(
            "\r\n[s6] sleep ON (platform_live=1 s2i_core=1 opd-sleep-en=1; "
            "UFS AHIT=0→UIC already on sequencer off(); SS3 still opd-ss3-en)\r\n");
        return 1;
    }
    if (tok == kS6SleepOff) {
        seqRequestCancel(gSeq);
        __atomic_store_n(&gPlatformLive, 0u, __ATOMIC_RELEASE);
        opd2515_platform_sleep_set_core(0u);
        __atomic_store_n(&gSleepEn, 0u, __ATOMIC_RELEASE);
        sm8845_usbcon_printf("\r\n[s6] sleep OFF (platform_live=0; next go is FAKE)\r\n");
        return 1;
    }
    dumpSleepStatus();
    return 1;
}

} // namespace

extern "C" void opd2515_suspend_init(void) {
    // Lazy + re-entrant: DPU probe registers before rproc_init. seqInit must
    // run once; a failed thread_call must not wipe a driver that already
    // seqRegister'd (gInited stays false only until the table exists).
    if (!gInited) {
        seqInit(gSeq, kernelNowMs, nullptr, kDefaultTimeoutMs);
        gSeq.enterPlatformSleep = platformSleepThunk;
        uint32_t en = 0u;
        (void)PE_parse_boot_argn("opd-sleep-en", &en, sizeof(en));
        __atomic_store_n(&gSleepEn, en ? 1u : 0u, __ATOMIC_RELEASE);
        gInited = true;
        sm8845_usbcon_printf("[pm] suspend init opd-sleep-en=%u platform_live=0 (lazy registry live)\r\n",
                             __atomic_load_n(&gSleepEn, __ATOMIC_ACQUIRE));
        opd2515_platform_sleep_init();
        registerConsoleContract();
        registerPeriphContract();
    }
    if (!gWork) gWork = thread_call_allocate(onWork, nullptr);
    if (gWork) {
        static bool cmdReg = false;
        if (!cmdReg) {
            sm8845_usbcon_register_cmd(cmdSuspend);
            cmdReg = true;
        }
    }
    if (__atomic_load_n(&gSleepEn, __ATOMIC_ACQUIRE) != 0u) {
        tryRegisterInterest();
        scheduleInterestRetry();
    }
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
    const int rc = runGoLocked();
    __atomic_store_n(&gLastGoRc, rc, __ATOMIC_RELEASE);
    opd2515_platform_sleep_resume_done();
    return rc;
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

extern "C" uint32_t opd2515_suspend_sleep_enabled(void) {
    return __atomic_load_n(&gSleepEn, __ATOMIC_ACQUIRE);
}

extern "C" void opd2515_suspend_set_platform_live(uint32_t live) {
    __atomic_store_n(&gPlatformLive, live ? 1u : 0u, __ATOMIC_RELEASE);
}

extern "C" uint32_t opd2515_suspend_platform_live(void) {
    return __atomic_load_n(&gPlatformLive, __ATOMIC_ACQUIRE);
}

extern "C" int opd2515_periph_sleep_prepare(void) {
    return 0;
}

extern "C" int opd2515_periph_sleep_off(void) {
    const uint8_t armed = periphArmed(
        static_cast<uint8_t>(__atomic_load_n(&gSleepEn, __ATOMIC_ACQUIRE) ? 1u : 0u),
        static_cast<uint8_t>(__atomic_load_n(&gPlatformLive, __ATOMIC_ACQUIRE) ? 1u : 0u));
    if (!armed) return 0;
    opd2515_wifi_s2idle_quiesce();
    opd2515_bt_s2idle_set(1u);
    opd2515_audio_s2idle_pause();
    sm8845_usbcon_printf("[periph] s2idle OFF (wifi hold + bt rx pause + audio pump pause; no GRAPH_STOP)\r\n");
    return 0;
}

extern "C" int opd2515_periph_sleep_on(void) {
    const uint8_t armed = periphArmed(
        static_cast<uint8_t>(__atomic_load_n(&gSleepEn, __ATOMIC_ACQUIRE) ? 1u : 0u),
        static_cast<uint8_t>(__atomic_load_n(&gPlatformLive, __ATOMIC_ACQUIRE) ? 1u : 0u));
    const int froze = static_cast<int>(opd2515_platform_sleep_did_freeze());
    opd2515_bt_s2idle_set(0u);
    opd2515_audio_s2idle_resume(froze);
    opd2515_wifi_s2idle_resume(froze);
    if (armed) {
        sm8845_usbcon_printf("[periph] s2idle ON (bt rx + wifi pace restored, froze=%d)\r\n", froze);
    }
    return 0;
}

extern "C" void opd2515_periph_sleep_resume_hooks(void) {
    const uint8_t armed = periphArmed(
        static_cast<uint8_t>(__atomic_load_n(&gSleepEn, __ATOMIC_ACQUIRE) ? 1u : 0u),
        static_cast<uint8_t>(__atomic_load_n(&gPlatformLive, __ATOMIC_ACQUIRE) ? 1u : 0u));
    if (!armed) return;
    opd2515_tfa_s2idle_resume();
    sm8845_usbcon_printf("[periph] resume_done: TFA init+unmute (0x34=0x0210, 0x35=0x0211)\r\n");
}

extern "C" uint32_t opd2515_suspend_cancel_latched(void) {
    return gSeq.cancelReq ? 1u : 0u;
}

extern "C" int opd2515_suspend_handle_s6_sleep(const char *arg) {
    if (!gInited) opd2515_suspend_init();
    return handleS6Sleep(arg);
}
