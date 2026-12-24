// SPDX-License-Identifier: BSD-2-Clause-Patent
// Zero-kernel-dependency boot-CPU wake-source poll loop for OPD2515 platform sleep
// (phase C: macOS sleep -> s2idle).
//
// Shared by Opd2515PlatformSleep.cpp (kernel) and tests/platform_sleep_host_test.cpp.
//
// ---------------------------------------------------------------------------
// Where this sits
// ---------------------------------------------------------------------------
// Opd2515Suspend.cpp (worker D) owns the sequencer: Preparing -> all prepare() ->
// all off() -> Suspended -> enterPlatformSleep() -> Resuming -> all on(). This file
// is only the body of that one `enterPlatformSleep()` step: the loop the boot CPU
// runs while every registered driver is off.
//
// ---------------------------------------------------------------------------
// How the cores actually stop
// ---------------------------------------------------------------------------
// PWR-03: after `s6 sleep on`, enterPlatformSleep calls patch 0048
// opd2515_s2idle_enter() which parks the other 7 CPUs in PSCI CPU_SUSPEND and
// freeze-loops the boot CPU (IAR1/EOIR1). The settle phase before freeze still
// uses this file's pollStep() so a still-down power key cannot self-wake.
// Patch 0014 OSI last-man (C4/CL5/SS3) remains the PSCI policy; 0048 only adds
// strict last-man so a lighter state cannot last the whole freeze.
// kPollMsMin is 100 ms - comfortably above SS3's 10150 us min-residency.
//
// Explicit PE_cpu_halt() unplugging (patch 0020) is NOT used: re-plugging a core
// through GBL/UEFI PSCI has never been exercised on this board and a failed re-plug
// is an unrecoverable hang, whereas a core that simply idles always comes back.
//
// ---------------------------------------------------------------------------
// Two-tier risk gating (boot-args)
// ---------------------------------------------------------------------------
//   opd-sleep-en=1   (sequencer IOPM interest, default 0) - does NOT set platform_live.
//   s6 sleep on      (PWR-03, default off) - sets platform_live and allows 0048 freeze.
//   opd-ss3-en=1     (this file, default 0) - additionally raises the PSCI idle mode
//                    to 3 (SS3) for the duration of the sleep window.
//
// Tier 0 (default, opd-ss3-en=0): park + poll at whatever idle mode is already live
// (WFI / C4 / CL5). No PSCI mode change at all. This is the first-silicon mode: it
// proves "sleep can wake" with the smallest possible blast radius, because the only
// new behaviour is a thread that sleeps 150 ms at a time.
// Tier 1 (opd-ss3-en=1): the same loop, but SS3 (0x0200b354) becomes eligible for the
// last-man request. Everything else is identical.
#ifndef OPD2515_PLATFORM_SLEEP_PROTO_H
#define OPD2515_PLATFORM_SLEEP_PROTO_H

#include <stdbool.h>
#include <stdint.h>

namespace opd2515_psleep {

// ---- PSCI state ids, mirrored from 0014-opd2515-psci-cpu-idle.patch ----------
// Ground truth is OPD2515's own capture/live.dts, NOT onepluspad's SM8750 values.
constexpr uint32_t kPsciStateC4        = 0x00000004u;
constexpr uint32_t kPsciStateCl5       = 0x01000054u;
constexpr uint32_t kPsciStateSs3       = 0x0200b354u; // OPD2515; onepluspad is 0x0200c354
constexpr uint32_t kPsciStateSs3Foreign = 0x0200c354u; // onepluspad SM8750 - must never be used here
constexpr uint32_t kPsciSs3MinResUs    = 10150u;       // live.dts min-residency
constexpr uint32_t kPsciCl5MinResUs    = 9144u;
// patch 0014 idle modes: 0=WFI 1=C4 2=CL5 3=SS3.
constexpr uint32_t kPsciModeWfi = 0u;
constexpr uint32_t kPsciModeC4  = 1u;
constexpr uint32_t kPsciModeCl5 = 2u;
constexpr uint32_t kPsciModeSs3 = 3u;

// ---- Wake-source bits, matching Opd2515Buttons readLiveMask() ----------------
constexpr uint32_t kBtnPower    = 1u << 0;
constexpr uint32_t kBtnVolUp    = 1u << 1;
constexpr uint32_t kBtnVolDown  = 1u << 2;

enum SleepTier : uint8_t {
    kTierPollOnly = 0u, // opd-ss3-en=0: no PSCI mode change (default)
    kTierSs3      = 1u, // opd-ss3-en=1: raise idle mode to SS3 for the sleep window
};

enum WakeReason : uint8_t {
    kWakeNone     = 0u,
    kWakePowerKey = 1u,
    kWakeHallLid  = 2u,
    kWakeCancel   = 3u, // sequencer cancel (IOPM HasPoweredOn / explicit abort)
    kWakeDeadman  = 4u, // max sleep window elapsed, no wake source fired
    kWakeReadFail = 5u, // SPMI observer stopped answering - bail out, do not sleep blind
    kWakeAbort    = 6u, // refused to sleep at all (bad config / not armed)
};

enum PollPhase : uint8_t {
    kPhaseSettle = 0u, // the power key the user just pressed is probably still down
    kPhaseArmed  = 1u, // wake sources are live
    kPhaseDone   = 2u,
};

constexpr uint32_t kPollMsMin     = 100u;
constexpr uint32_t kPollMsMax     = 200u;
constexpr uint32_t kPollMsDefault = 150u;
constexpr uint32_t kMaxSleepSecCap = 3600u;

struct PollConfig {
    uint32_t pollMs        = kPollMsDefault; // boot-CPU wake-source sample period
    uint32_t settleMs      = 400u;           // minimum dwell before wake sources arm
    uint32_t maxSleepSec   = 60u;            // deadman; 0 = unbounded (refused in v1)
    uint32_t markEveryN    = 64u;            // forensics heartbeat every N polls (~9.6 s)
    uint32_t maxReadFails  = 8u;             // consecutive SPMI read failures before bailing
    uint8_t  tier          = kTierPollOnly;
    uint8_t  hallAvailable = 0u;             // 1 only if a pollable lid source exists
};

struct PollState {
    uint8_t  phase;
    uint8_t  wake;
    uint32_t polls;
    uint32_t elapsedMs;
    uint32_t readFails;      // consecutive
    uint32_t heartbeats;
    uint32_t sinceMarkPolls;
    uint8_t  markNow;        // 1 => caller emits a forensics heartbeat mark this step
    uint8_t  everReleased;   // the power key was observed idle at least once

    void init() {
        phase = kPhaseSettle;
        wake = kWakeNone;
        polls = 0u;
        elapsedMs = 0u;
        readFails = 0u;
        heartbeats = 0u;
        sinceMarkPolls = 0u;
        markNow = 0u;
        everReleased = 0u;
    }
};

struct PollInput {
    uint32_t btnMask;   // fresh readLiveMask() sample
    uint32_t sliceMs;   // how long we actually slept before taking this sample
    uint8_t  lidClosed; // 1 = cover closed; only meaningful when cfg.hallAvailable
    uint8_t  cancelReq; // sequencer cancel latched
    uint8_t  readOk;    // 0 = this SPMI observer sample failed
};

inline uint32_t
psleepClampPollMs(uint32_t ms)
{
    if (ms < kPollMsMin) return kPollMsMin;
    if (ms > kPollMsMax) return kPollMsMax;
    return ms;
}

inline uint32_t
psleepClampMaxSleepSec(uint32_t s)
{
    return (s > kMaxSleepSecCap) ? kMaxSleepSecCap : s;
}

// A config is only usable if the poll period sits inside the window that keeps the
// boot CPU's next_pop above SS3 min-residency, and if a deadman is set. An unbounded
// sleep with a single unproven wake source is exactly the "black screen, no way back"
// failure this whole phase exists to avoid.
inline bool
psleepConfigUsable(const PollConfig &cfg)
{
    if (cfg.pollMs < kPollMsMin || cfg.pollMs > kPollMsMax) return false;
    if (cfg.maxSleepSec == 0u || cfg.maxSleepSec > kMaxSleepSecCap) return false;
    if (cfg.maxReadFails == 0u) return false;
    if (cfg.pollMs * 1000u < kPsciSs3MinResUs) return false;
    return true;
}

// Tier 1 is the only configuration that touches the PSCI idle mode.
inline bool
psleepShouldRaisePsci(const PollConfig &cfg)
{
    return cfg.tier == kTierSs3;
}

inline uint32_t
psleepTargetPsciMode(const PollConfig &cfg)
{
    return psleepShouldRaisePsci(cfg) ? kPsciModeSs3 : kPsciModeWfi;
}

// One iteration of the boot-CPU poll loop. Returns the number of milliseconds to sleep
// before the next sample, or 0 once st.phase == kPhaseDone (st.wake says why).
inline uint32_t
pollStep(const PollConfig &cfg, PollState &st, const PollInput &in)
{
    if (st.phase == kPhaseDone) return 0u;

    st.polls++;
    st.elapsedMs += in.sliceMs;
    st.markNow = 0u;

    // 1. A dead observer channel means we can no longer see the power key. Resuming is
    //    strictly better than sleeping blind, so bail out after maxReadFails in a row.
    if (in.readOk == 0u) {
        st.readFails++;
        if (st.readFails >= cfg.maxReadFails) {
            st.phase = kPhaseDone;
            st.wake = kWakeReadFail;
            return 0u;
        }
    } else {
        st.readFails = 0u;
    }

    // 2. Sequencer cancel always wins (IOPM HasPoweredOn, explicit abort).
    if (in.cancelReq != 0u) {
        st.phase = kPhaseDone;
        st.wake = kWakeCancel;
        return 0u;
    }

    // 3. Deadman. Checked before the wake sources so a stuck key cannot pin us forever.
    if (cfg.maxSleepSec != 0u && st.elapsedMs >= cfg.maxSleepSec * 1000u) {
        st.phase = kPhaseDone;
        st.wake = kWakeDeadman;
        return 0u;
    }

    if (in.readOk != 0u) {
        const bool powerDown = (in.btnMask & kBtnPower) != 0u;
        if (!powerDown) st.everReleased = 1u;

        if (st.phase == kPhaseSettle) {
            // 4. Arming. The user almost certainly pressed power to get here, so the key
            //    is still physically down on the first samples. Arm only once it has been
            //    seen released AND the settle dwell has passed - otherwise every sleep
            //    would wake itself on the very first poll.
            if (st.everReleased != 0u && st.elapsedMs >= cfg.settleMs &&
                (cfg.hallAvailable == 0u || in.lidClosed != 0u)) {
                st.phase = kPhaseArmed;
            }
        } else {
            // 5. Live wake sources.
            if (powerDown) {
                st.phase = kPhaseDone;
                st.wake = kWakePowerKey;
                return 0u;
            }
            if (cfg.hallAvailable != 0u && in.lidClosed == 0u) {
                st.phase = kPhaseDone;
                st.wake = kWakeHallLid;
                return 0u;
            }
        }
    }

    // 6. Forensics heartbeat so a hang inside the loop still leaves a trail in SDAM.
    if (cfg.markEveryN != 0u) {
        st.sinceMarkPolls++;
        if (st.sinceMarkPolls >= cfg.markEveryN) {
            st.sinceMarkPolls = 0u;
            st.heartbeats++;
            st.markNow = 1u;
        }
    }
    return psleepClampPollMs(cfg.pollMs);
}

// Did the loop end on a real user wake source (as opposed to a bail-out)?
inline bool
psleepWakeIsUserSource(uint8_t wake)
{
    return wake == kWakePowerKey || wake == kWakeHallLid;
}

inline const char *
psleepWakeName(uint8_t w)
{
    switch (w) {
    case kWakeNone:     return "none";
    case kWakePowerKey: return "power-key";
    case kWakeHallLid:  return "hall-lid";
    case kWakeCancel:   return "cancel";
    case kWakeDeadman:  return "deadman";
    case kWakeReadFail: return "spmi-read-fail";
    case kWakeAbort:    return "abort";
    default:            return "?";
    }
}

inline const char *
psleepTierName(uint8_t t)
{
    switch (t) {
    case kTierPollOnly: return "poll-only(no-ss3)";
    case kTierSs3:      return "ss3";
    default:            return "?";
    }
}

inline const char *
psleepPhaseName(uint8_t p)
{
    switch (p) {
    case kPhaseSettle: return "settle";
    case kPhaseArmed:  return "armed";
    case kPhaseDone:   return "done";
    default:           return "?";
    }
}

// Map a wake reason onto an Opd2515SleepForensicsProto.h FxReason code. Kept here as
// plain integers so this header stays dependency-free.
inline uint8_t
psleepForensicsReason(uint8_t wake)
{
    switch (wake) {
    case kWakePowerKey: return 2u;  // kReasonPowerKey
    case kWakeHallLid:  return 3u;  // kReasonHallLid
    case kWakeDeadman:  return 5u;  // kReasonRtcAlarm (closest: timed deadman)
    case kWakeCancel:   return 11u; // kReasonUserReboot (host-initiated abort)
    case kWakeReadFail: return 7u;  // kReasonUnknownIrq
    default:            return 0u;  // kReasonNone
    }
}

} // namespace opd2515_psleep

#endif /* OPD2515_PLATFORM_SLEEP_PROTO_H */
