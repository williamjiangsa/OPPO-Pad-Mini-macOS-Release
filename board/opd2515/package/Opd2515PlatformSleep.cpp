// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO Pad Mini (OPD2515 / SM8845P): phase C platform sleep — the real body of the
// sequencer's enterPlatformSleep() step.
//
// ===========================================================================
// Event sequence (`s6 sleep on`, drivers registered, config usable)
// ===========================================================================
//   IOPM kIOMessageSystemWillSleep (only if opd-sleep-en=1, set by s6 sleep on)
//     -> Opd2515Suspend.cpp seqRun(): Preparing, all prepare(), all off()
//        (priority ASC: leaf -> display -> audio -> net -> UFS -> interconnect -> RPMh)
//        UFS off is already AHIT=0 then UIC (PWR-02). usbcon / T1 / T6 stay on this
//        sequencer; they are not replaced by #81 default-on Wi-Fi/RBM.
//     -> state Suspended, enterPlatformSleep()  == opd2515_platform_sleep_enter():
//          1. mark kStageSuspendEnter (0x60), snapshot PMK8550 hw RTC seconds
//          2. opd2515_lpm_set_sleeping(1)  — every remaining periodic worker backs off
//          3. tier 1 only: save PSCI idle mode, mark kStageSs3Enter (0x50),
//             opd2515_psci_idle_set_mode(3)  — SS3 (0x0200b354) becomes eligible
//          4a. settle: IOSleep + SPMI poll until the power key has released
//          4b. opd2515_s2idle_enter() (patch 0048): park 7 CPUs, freeze boot CPU,
//              IAR1/EOIR1, calendar. ops->poll is pollStep (power / cancel / deadman).
//          5. wake source (power key / lid) | cancel | deadman | SPMI read-fail | SPI
//          6. restore PSCI idle mode, opd2515_lpm_set_sleeping(0)
//          7. forensics wake(reason) + poll count, mark kStageSuspendExit (0x61),
//             re-read hw RTC -> real slept seconds
//          8. return 0
//     -> state Resuming, all on() in reverse order, state Awake
//     -> mark kStageResumeDone (0x62) from opd2515_platform_sleep_resume_done()
//
// ===========================================================================
// Watchdog: investigated, NOT fed from here — and the PMIC RTC alarm is unavailable
// ===========================================================================
// onepluspad's #1 s2idle footgun is a watchdog that stops being pet once CX collapses
// (CPU timer IRQs no longer reach the SoC), so it has to be re-hosted on a PMIC RTC
// alarm. On OPD2515 that problem does not arise, and the proposed fix is not even
// possible. Evidence, each independently checkable in this tree:
//
//   1. No APSS hardware watchdog exists in this boot path. There is zero reference to
//      `0x17c10000` / `qcom,msm-watchdog` / any bark-bite register anywhere in board/
//      or in the XNU patch series, no DT node in board/opd2515/dts or board/sm8845/dts,
//      and no petting code. A typical Qualcomm APSS WDT armed with 30 s bark / 60 s bite
//      and never pet would reset the tablet inside a minute of reaching XNU; the project
//      instead measures multi-hour screen-off drain runs (docs/FAQ_AND_RECOVERY.md), so
//      the HLOS APSS watchdog is simply not armed by GBL/UEFI -> DarwinBoot -> XNU.
//   2. XNU's own sleep/wake watchdog is already disabled for this board:
//      board.toml:198 `-no_slto_panic` (sleep/wake latency timeout panic) and
//      board.toml:201 `disable-watchdogd=1` (userspace watchdogd / IOWatchdog).
//   3. The PMIC PON S1/S2 reset timers in pon_hlos@1300 are hardware long-press reset
//      paths, not software-pet timers. They are unaffected by SS3 and this driver never
//      touches pon_hlos (a mis-write there is EDL-only recovery).
//   4. The one timer that really does stop being pet is the SouthChip SC8547D charge-pump
//      WDT (Opd2515FastChgProto.h:270, reg 0x09 bits[2:0] WDT_TIME, reg 0x07 read clears).
//      It fails SAFE: the charge pump disengages and SVOOC falls back to normal charging.
//      Honouring it is the FastChg driver's own power-contract obligation, not this one's.
//
// And the proposed remedy is unavailable regardless: PMK8550 rtc@6100 reports arbiter
// chnl_owner ee=0x4 (Opd2515Rtc.cpp:8), i.e. APPS EE0 is NOT granted a write channel for
// that peripheral, so an RTC alarm cannot be programmed from EL1 at all. The only PMIC
// peripheral this project can write is sdam@7100 (ee=0x0).
//
// What is implemented instead of a watchdog feed is a deadman: a bounded sleep window
// (`opd-sleep-max-s`, default 60 s) after which the loop returns to the sequencer even if
// no wake source fired, plus a read-fail bail-out if the SPMI observer stops answering.
// Both are "resume anyway" paths — the failure mode is a short sleep, never a black brick.
// The deadman rides the ARM generic timer, which is the same mechanism patch 0014 already
// depends on for C4/CL5 wakeups (cpu_data_ptr->rtcPop), and the PMK8550 hardware seconds
// counter is read before and after as an independent cross-check that the timer did not
// lie across the sleep.
//
// ===========================================================================
// Wake sources
// ===========================================================================
// v1 polls the POWER KEY only, via the read-only SPMI v8 Observer channel
// (opd2515_buttons_read_live_mask). The Hall lid (bu52053nvx) is NOT pollable here: it
// is delivered as QMI SNS_CLIENT_SVC msgId 770 over GLINK from the ADSP/SLPI remoteproc
// (Opd2515Sensors.cpp:236), and the whole sensor + remoteproc stack is exactly what the
// sequencer just powered down. hallAvailable therefore stays 0; the loop already supports
// the source for when a directly-readable lid signal exists (see the report for the
// PM8550-GPIO route, which would make it observer-readable like Vol-Down already is).
#include "Opd2515PlatformSleep.h"
#include "Opd2515PlatformSleepProto.h"
#include "Opd2515S2idle.h"
#include "Opd2515S2idleProto.h"
#include "Opd2515SleepForensicsProto.h"

#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>

extern "C" {
void sm8845_usbcon_printf(const char *fmt, ...) __printflike(1, 2);
void sm8845_usbcon_register_cmd(int (*fn)(const char *line));
void opd2515_periph_sleep_resume_hooks(void);

// Opd2515Buttons.cpp — read-only SPMI v8 Observer wake-source sample.
int opd2515_buttons_read_live_mask(uint32_t *outMask);

// Opd2515Rtc.cpp — read-only PMK8550 hardware seconds counter (CPU-timebase independent).
int opd2515_rtc_read_hw_seconds(uint32_t *outSec);

// 0014-opd2515-psci-cpu-idle.patch — manual idle-mode delivery (same path as `pm idle ss3`).
int      opd2515_psci_idle_set_mode(uint32_t mode);
uint32_t opd2515_psci_idle_get_mode(void);
void     opd2515_psci_register_forensics_hook(void (*fn)(uint32_t));
void     opd2515_psci_idle_get_cl5_obs(uint64_t *enter, uint64_t *try_cnt, uint64_t *denied,
                                       uint64_t *c4_fb, uint64_t *res_ns, uint64_t *downgrade);

// Opd2515Lpm.h — global sleep hint; makes the remaining periodic workers back off.
void opd2515_lpm_set_sleeping(int sleeping);

// Opd2515Suspend.h — live is flipped only by `s6 sleep on`, not by init().
void opd2515_suspend_set_platform_live(uint32_t live);
void opd2515_suspend_request_cancel(void);
uint32_t opd2515_suspend_cancel_latched(void);

// Opd2515SleepForensics.cpp — SDAM cross-reset milestones.
void opd2515_forensics_mark(uint32_t stage_code);
void opd2515_forensics_wake(uint32_t reason);
void opd2515_forensics_set_poll_count(uint32_t polls);
int  opd2515_forensics_is_armed(void);
}

using namespace opd2515_psleep;
using namespace opd2515_s2i;
namespace fx = opd2515_forensics;

namespace {

struct PlatState {
    volatile uint32_t lock;
    bool      inited;
    bool      armed;        // s6 sleep on AND config usable
    bool      coreOn;       // Hot-Toggle; default 0
    bool      inSleep;      // currently inside settle or freeze
    PollConfig cfg;
    PollState freezeSt;     // sampled by s2iPoll with IRQs masked
    uint64_t  lastS2iOut[6];
    int       lastS2iRc;
    uint8_t   didFreeze;    // 1 after 0048 s2idle_enter() in this cycle

    // Last completed platform sleep.
    uint32_t  lastWake;
    uint32_t  lastPolls;
    uint32_t  lastHeartbeats;
    uint32_t  lastElapsedMs;   // measured with mach_absolute_time()
    uint32_t  lastRtcSec;      // measured with the PMK8550 hardware seconds counter
    int       lastRtcRc;
    uint32_t  lastPhase;
    uint32_t  lastReadFails;
    uint32_t  savedPsciMode;
    uint32_t  psciModeRc;
    uint32_t  sleeps;          // completed platform sleeps
    uint32_t  aborts;          // refused entries
    uint64_t  cl5EnterAtEntry;
    uint64_t  cl5EnterAtExit;
};

PlatState gPs = {};

void psLock() {
    while (__atomic_exchange_n(&gPs.lock, 1u, __ATOMIC_ACQUIRE) != 0u) {
        __asm__ volatile("yield" ::: "memory");
    }
}
void psUnlock() { __atomic_store_n(&gPs.lock, 0u, __ATOMIC_RELEASE); }

uint32_t nowMs() {
    uint64_t ns = 0ULL;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return static_cast<uint32_t>(ns / 1000000ULL);
}

void markStage(uint32_t stage) {
    if (opd2515_forensics_is_armed() != 0) {
        opd2515_forensics_mark(stage);
    }
}

// 0048 callbacks: IRQs masked, no locks / alloc / blocking. discoverButtons
// already ran in the settle loop (IRQs on). irq() is NULL — unknown SPI wakes.
extern "C" void s2iQuiesce(void) {}
extern "C" void s2iActive(void) {}

extern "C" int s2iPoll(void) {
    uint32_t mask = 0u;
    const int rc = opd2515_buttons_read_live_mask(&mask);
    PollInput in;
    in.btnMask   = mask;
    in.sliceMs   = gPs.cfg.pollMs;
    in.lidClosed = 1u;
    in.cancelReq = static_cast<uint8_t>(opd2515_suspend_cancel_latched() ? 1u : 0u);
    in.readOk    = (rc == 0) ? 1u : 0u;
    (void)pollStep(gPs.cfg, gPs.freezeSt, in);
    if (gPs.freezeSt.phase == kPhaseDone) {
        return static_cast<int>(gPs.freezeSt.wake);
    }
    return 0;
}

// ---------------------------------------------------------------------------
// The platform sleep itself.
// ---------------------------------------------------------------------------
int enterPlatformSleepLocked() {
    if (!gPs.coreOn || !gPs.armed || !psleepConfigUsable(gPs.cfg)) {
        gPs.aborts++;
        gPs.lastWake = kWakeAbort;
        sm8845_usbcon_printf("[pm] platformsleep REFUSED: core=%u armed=%u poll=%ums max=%us tier=%s "
                             "(need `s6 sleep on`)\r\n",
                             gPs.coreOn ? 1u : 0u, gPs.armed ? 1u : 0u,
                             gPs.cfg.pollMs, gPs.cfg.maxSleepSec,
                             psleepTierName(gPs.cfg.tier));
        return -1;
    }

    const PollConfig cfg = gPs.cfg;
    gPs.inSleep = true;
    gPs.didFreeze = 0u;

    // 1. Entry milestone + CPU-independent time reference.
    markStage(fx::kStageSuspendEnter);
    uint32_t rtcIn = 0u;
    const int rtcInRc = opd2515_rtc_read_hw_seconds(&rtcIn);
    const uint32_t t0 = nowMs();
    {
        uint64_t e = 0ULL;
        opd2515_psci_idle_get_cl5_obs(&e, nullptr, nullptr, nullptr, nullptr, nullptr);
        gPs.cl5EnterAtEntry = e;
    }

    // 2. Let every remaining periodic worker back off (Buttons poll, governor tick, ...).
    opd2515_lpm_set_sleeping(1);

    // 3. Tier 1 only: raise the PSCI idle mode so the OSI last-man can request SS3.
    //    Tier 0 leaves the idle mode completely untouched — that is the whole point of
    //    the default: settle then 0048 freeze at the existing idle mode (no SS3 raise).
    gPs.savedPsciMode = opd2515_psci_idle_get_mode();
    gPs.psciModeRc = 0u;
    if (psleepShouldRaisePsci(cfg)) {
        markStage(fx::kStageSs3Enter);
        const int rc = opd2515_psci_idle_set_mode(kPsciModeSs3);
        gPs.psciModeRc = static_cast<uint32_t>(rc == 0 ? 0 : -rc);
        if (rc != 0) {
            sm8845_usbcon_printf("[pm] platformsleep: psci set_mode(3) rc=%d — "
                                 "continuing at mode %u (poll-only)\r\n", rc, gPs.savedPsciMode);
        }
    }

    // 4a. Settle with IRQs on (IOSleep): power key that entered sleep must release,
    //     and discoverButtonsReadOnly() must finish before the freeze poll.
    PollState st;
    st.init();
    uint32_t slice = 0u;
    for (;;) {
        uint32_t mask = 0u;
        const int rc = opd2515_buttons_read_live_mask(&mask);

        PollInput in;
        in.btnMask   = mask;
        in.sliceMs   = slice;
        in.lidClosed = 1u;                    // no pollable lid source — see the header note
        in.cancelReq = static_cast<uint8_t>(opd2515_suspend_cancel_latched() ? 1u : 0u);
        in.readOk    = (rc == 0) ? 1u : 0u;

        const uint32_t next = pollStep(cfg, st, in);
        if (st.markNow) {
            markStage(fx::kStageSuspendEnter);
        }
        if (st.phase == kPhaseDone) break;
        if (st.phase == kPhaseArmed) break; // key released; freeze from here
        slice = next;
        IOSleep(slice);
    }

    // 4b. Park 7 CPUs + boot-CPU freeze (patch 0048). IAR1/EOIR1 live in the core.
    gPs.didFreeze = 0u;
    if (st.phase != kPhaseDone) {
        gPs.freezeSt = st;
        gPs.didFreeze = 1u;
        struct opd2515_s2idle_ops ops = {};
        ops.quiesce = s2iQuiesce;
        ops.poll    = s2iPoll;
        ops.active  = s2iActive;
        ops.arm     = nullptr;
        ops.irq     = nullptr;
        uint64_t out[6] = {};
        const uint32_t maxMs = s2iRemainingMaxMs(cfg.maxSleepSec, st.elapsedMs, cfg.pollMs);
        const int s2iRc = opd2515_s2idle_enter(maxMs, cfg.pollMs, &ops, out);
        gPs.lastS2iRc = s2iRc;
        for (uint32_t i = 0u; i < 6u; ++i) gPs.lastS2iOut[i] = out[i];
        st = gPs.freezeSt;
        if (st.phase != kPhaseDone) {
            st.phase = kPhaseDone;
            st.wake = mapS2idleRcToWake(s2iRc);
        }
    } else {
        gPs.lastS2iRc = 0;
        for (uint32_t i = 0u; i < 6u; ++i) gPs.lastS2iOut[i] = 0;
    }

    // 5/6. Restore the idle mode and the sleep hint before anything else can run.
    if (psleepShouldRaisePsci(cfg)) {
        (void)opd2515_psci_idle_set_mode(gPs.savedPsciMode);
        markStage(fx::kStageSs3Exit);
    }
    opd2515_lpm_set_sleeping(0);

    const uint32_t t1 = nowMs();
    uint32_t rtcOut = 0u;
    const int rtcOutRc = opd2515_rtc_read_hw_seconds(&rtcOut);
    {
        uint64_t e = 0ULL;
        opd2515_psci_idle_get_cl5_obs(&e, nullptr, nullptr, nullptr, nullptr, nullptr);
        gPs.cl5EnterAtExit = e;
    }

    gPs.lastWake       = st.wake;
    gPs.lastPolls      = st.polls;
    gPs.lastHeartbeats = st.heartbeats;
    gPs.lastElapsedMs  = (t1 >= t0) ? (t1 - t0) : 0u;
    gPs.lastPhase      = st.phase;
    gPs.lastReadFails  = st.readFails;
    gPs.lastRtcRc      = (rtcInRc == 0 && rtcOutRc == 0) ? 0 : -1;
    gPs.lastRtcSec     = (gPs.lastRtcRc == 0 && rtcOut >= rtcIn) ? (rtcOut - rtcIn) : 0u;
    gPs.sleeps++;
    gPs.inSleep = false;

    // 7. Persist the wake reason and the poll count (two SPMI writes, once per sleep).
    if (opd2515_forensics_is_armed() != 0) {
        opd2515_forensics_wake(psleepForensicsReason(st.wake));
        opd2515_forensics_set_poll_count(st.polls);
    }
    markStage(fx::kStageSuspendExit);

    sm8845_usbcon_printf(
        "\r\n[pm] platformsleep done: wake=%s tier=%s polls=%u hb=%u elapsed=%ums "
        "rtc=%us(rc=%d) cl5+%llu psci_mode=%u->%u\r\n",
        psleepWakeName(st.wake), psleepTierName(cfg.tier), st.polls, st.heartbeats,
        gPs.lastElapsedMs, gPs.lastRtcSec, gPs.lastRtcRc,
        (unsigned long long)(gPs.cl5EnterAtExit - gPs.cl5EnterAtEntry),
        gPs.savedPsciMode, opd2515_psci_idle_get_mode());

    // A bail-out still resumes, but the sequencer should record it as a platform fail so
    // `pm sleep status` and the SDAM record agree that this was not a clean sleep.
    return s2iSequencerRcFromWake(st.wake);
}

void dumpStatus() {
    uint64_t cl5Enter = 0ULL, cl5Try = 0ULL, cl5Den = 0ULL, c4fb = 0ULL, res = 0ULL, down = 0ULL;
    opd2515_psci_idle_get_cl5_obs(&cl5Enter, &cl5Try, &cl5Den, &c4fb, &res, &down);
    sm8845_usbcon_printf(
        "\r\n[pm] platformsleep status: core=%u armed=%u tier=%s ss3_en=%u ss3_param=0x%08x "
        "poll=%ums settle=%ums max=%us markN=%u hall=%u in_sleep=%u\r\n"
        "[pm] platformsleep last: wake=%s phase=%s polls=%u heartbeats=%u elapsed=%ums "
        "rtc_delta=%us(rc=%d) read_fails=%u sleeps=%u aborts=%u psci_rc=%u s2i_rc=%d\r\n"
        "[pm] platformsleep s2i: slept_ns=%llu polls=%llu ipi=%llu other=%llu last_intid=%llu missed=%#llx\r\n"
        "[pm] platformsleep psci: mode=%u cl5_enter=%llu try=%llu denied=%llu c4_fb=%llu "
        "res=%llums downgrades=%llu fx_armed=%u\r\n",
        gPs.coreOn ? 1u : 0u, gPs.armed ? 1u : 0u, psleepTierName(gPs.cfg.tier),
        opd2515_platform_sleep_ss3_enabled(), kPsciStateSs3,
        gPs.cfg.pollMs, gPs.cfg.settleMs, gPs.cfg.maxSleepSec, gPs.cfg.markEveryN,
        gPs.cfg.hallAvailable, gPs.inSleep ? 1u : 0u,
        psleepWakeName(static_cast<uint8_t>(gPs.lastWake)),
        psleepPhaseName(static_cast<uint8_t>(gPs.lastPhase)),
        gPs.lastPolls, gPs.lastHeartbeats, gPs.lastElapsedMs, gPs.lastRtcSec, gPs.lastRtcRc,
        gPs.lastReadFails, gPs.sleeps, gPs.aborts, gPs.psciModeRc, gPs.lastS2iRc,
        (unsigned long long)gPs.lastS2iOut[0], (unsigned long long)gPs.lastS2iOut[1],
        (unsigned long long)gPs.lastS2iOut[2], (unsigned long long)gPs.lastS2iOut[3],
        (unsigned long long)gPs.lastS2iOut[4], (unsigned long long)gPs.lastS2iOut[5],
        opd2515_psci_idle_get_mode(),
        (unsigned long long)cl5Enter, (unsigned long long)cl5Try, (unsigned long long)cl5Den,
        (unsigned long long)c4fb, (unsigned long long)(res / 1000000ULL),
        (unsigned long long)down, opd2515_forensics_is_armed() ? 1u : 0u);
}

uint32_t parseU32(const char *p) {
    uint32_t v = 0u;
    while (*p == ' ') ++p;
    for (; *p >= '0' && *p <= '9'; ++p) {
        v = v * 10u + static_cast<uint32_t>(*p - '0');
        if (v > 1000000u) return 1000000u;
    }
    return v;
}

int cmdPlatformSleep(const char *line) {
    if (!line) return 0;
    const char *arg = line;
    if (strncmp(arg, "pm ", 3) == 0) arg += 3;
    while (*arg == ' ') ++arg;
    if (strncmp(arg, "platformsleep", 13) != 0 ||
        (arg[13] != '\0' && arg[13] != ' ')) {
        return 0; // not ours — let the other usbcon hooks see the line
    }
    const char *sub = arg + 13;
    while (*sub == ' ') ++sub;

    if (*sub == '\0' || strcmp(sub, "status") == 0) {
        psLock();
        dumpStatus();
        psUnlock();
        return 1;
    }
    if (strcmp(sub, "help") == 0) {
        sm8845_usbcon_printf(
            "\r\n[pm] platformsleep (PWR-03 s2idle core, default OFF):\r\n"
            "  s6 sleep on|off|status     - Hot-Toggle the 0048 freeze path (required)\r\n"
            "  pm platformsleep           - core / ss3-en / last duration / wake / s2i out\r\n"
            "  pm platformsleep ss3 <0|1> - gate SS3 delivery at runtime (boot-arg opd-ss3-en)\r\n"
            "  pm platformsleep poll <ms> - wake-source poll period (%u..%u ms)\r\n"
            "  pm platformsleep max <s>   - deadman window (1..%u s, 0 refused)\r\n"
            "  tier0 = 0048 park at the existing idle mode; tier1 = raise PSCI to SS3 0x%08x\r\n",
            kPollMsMin, kPollMsMax, kMaxSleepSecCap, kPsciStateSs3);
        return 1;
    }
    if (strncmp(sub, "ss3 ", 4) == 0) {
        const uint32_t v = parseU32(sub + 4);
        psLock();
        gPs.cfg.tier = (v != 0u) ? kTierSs3 : kTierPollOnly;
        const uint8_t tier = gPs.cfg.tier;
        psUnlock();
        sm8845_usbcon_printf("\r\n[pm] platformsleep tier=%s (ss3 param 0x%08x)\r\n",
                             psleepTierName(tier), kPsciStateSs3);
        return 1;
    }
    if (strncmp(sub, "poll ", 5) == 0) {
        const uint32_t ms = psleepClampPollMs(parseU32(sub + 5));
        psLock();
        gPs.cfg.pollMs = ms;
        psUnlock();
        sm8845_usbcon_printf("\r\n[pm] platformsleep poll=%ums\r\n", ms);
        return 1;
    }
    if (strncmp(sub, "max ", 4) == 0) {
        const uint32_t s = psleepClampMaxSleepSec(parseU32(sub + 4));
        psLock();
        if (s != 0u) gPs.cfg.maxSleepSec = s;
        const uint32_t cur = gPs.cfg.maxSleepSec;
        psUnlock();
        sm8845_usbcon_printf("\r\n[pm] platformsleep deadman=%us%s\r\n", cur,
                             (s == 0u) ? " (0 refused: an unbounded sleep has no way back)" : "");
        return 1;
    }
    sm8845_usbcon_printf("\r\n[pm] unknown; try 'pm platformsleep help'\r\n");
    return 1;
}

} // namespace

extern "C" void opd2515_platform_sleep_init(void) {
    psLock();
    if (gPs.inited) { psUnlock(); return; }
    gPs.inited = true;
    gPs.cfg = PollConfig{};
    gPs.lastWake = kWakeNone;
    gPs.lastPhase = kPhaseDone;

    uint32_t ss3 = 0u, pollMs = kPollMsDefault, maxS = gPs.cfg.maxSleepSec;
    (void)PE_parse_boot_argn("opd-ss3-en", &ss3, sizeof(ss3));
    (void)PE_parse_boot_argn("opd-sleep-poll-ms", &pollMs, sizeof(pollMs));
    (void)PE_parse_boot_argn("opd-sleep-max-s", &maxS, sizeof(maxS));
    gPs.cfg.tier = (ss3 != 0u) ? kTierSs3 : kTierPollOnly;
    gPs.cfg.pollMs = psleepClampPollMs(pollMs);
    gPs.cfg.maxSleepSec = psleepClampMaxSleepSec(maxS ? maxS : PollConfig{}.maxSleepSec);
    gPs.cfg.hallAvailable = 0u; // no pollable lid source on this platform — see header

    gPs.coreOn = false;
    gPs.armed = false; // Hot-Toggle: `s6 sleep on` only
    gPs.lastS2iRc = 0;
    const PollConfig cfg = gPs.cfg;
    psUnlock();

    sm8845_usbcon_register_cmd(cmdPlatformSleep);
    // CL5/SS3 arm & disarm milestones come from patch 0014's set_mode(), thread context
    // only — never from the idle path.
    opd2515_psci_register_forensics_hook(opd2515_forensics_mark);

    sm8845_usbcon_printf(
        "[pm] platformsleep init: core=0 armed=0 tier=%s poll=%ums settle=%ums deadman=%us "
        "ss3_param=0x%08x (opd-ss3-en=%u; use `s6 sleep on`)\r\n",
        psleepTierName(cfg.tier), cfg.pollMs, cfg.settleMs,
        cfg.maxSleepSec, kPsciStateSs3, ss3);
}

extern "C" int opd2515_platform_sleep_enter(void) {
    if (!gPs.inited) opd2515_platform_sleep_init();
    psLock();
    const int rc = enterPlatformSleepLocked();
    psUnlock();
    return rc;
}

// Called by the sequencer owner once every on() has completed (see the report for the
// one-line hook in Opd2515Suspend.cpp). Safe to call unconditionally.
extern "C" void opd2515_platform_sleep_resume_done(void) {
    markStage(fx::kStageResumeDone);
    const uint8_t froze = gPs.didFreeze;
    gPs.didFreeze = 0u;
    if (froze) {
        opd2515_periph_sleep_resume_hooks();
    }
}

extern "C" uint32_t opd2515_platform_sleep_did_freeze(void) {
    return gPs.didFreeze ? 1u : 0u;
}

extern "C" uint32_t opd2515_platform_sleep_ss3_enabled(void) {
    return (gPs.cfg.tier == kTierSs3) ? 1u : 0u;
}

extern "C" uint32_t opd2515_platform_sleep_armed(void) {
    return gPs.armed ? 1u : 0u;
}

extern "C" uint32_t opd2515_platform_sleep_core_on(void) {
    return gPs.coreOn ? 1u : 0u;
}

extern "C" void opd2515_platform_sleep_set_core(uint32_t on) {
    if (!gPs.inited) opd2515_platform_sleep_init();
    psLock();
    gPs.coreOn = (on != 0u);
    gPs.armed = gPs.coreOn && psleepConfigUsable(gPs.cfg);
    const uint32_t core = gPs.coreOn ? 1u : 0u;
    const uint32_t armed = gPs.armed ? 1u : 0u;
    psUnlock();
    sm8845_usbcon_printf("[pm] platformsleep core=%u armed=%u (Hot-Toggle, default 0)\r\n",
                         core, armed);
}
