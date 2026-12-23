// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// Opd2515ButtonPaceProto.h - adaptive poll pacing for the OPD2515 physical-button
// SPMI observer loop (Power / Vol+ / Vol-).
//
// The physical keys are read over the read-only SPMI v8 Observer channel because the
// PMIC-interrupt route is not implementable from the facts recorded in this tree (see
// the feasibility note at the top of Opd2515Buttons.cpp). That makes the poll loop a
// permanent periodic wake source, so while the OLED is off it backs off from the
// historical fixed 30 ms to `offSlowMs`, and snaps back to the fast cadence on the
// first non-idle sample.
//
// Consumers:
//   - board/opd2515/package/Opd2515Buttons.cpp (production SPMI poll thread)
//   - tests/btn_pace_host_test.cpp             (Gate C Mac host ASan+UBSan real-source tests)
//
// Invariants the host test pins down:
//   * Screen-on, debounce and `pm sleep` cadences are byte-identical to the pre-change
//     driver (25 / 15 / 150 ms) - the backoff only ever applies while the OLED is off.
//   * The slow cadence is only entered after the screen has been off for `slowEntryMs`
//     AND nothing has happened for `burstMs`.
//   * A single non-idle sample always drops the loop back to the fast cadence, and while
//     the previous sleep was slow a mask change is accepted on one sample instead of two
//     (otherwise every press would need to be held for 2 * offSlowMs).
//   * offSlowMs <= offFastMs means "adaptive disabled", i.e. the exact legacy behaviour.
#pragma once

#include <stdbool.h>
#include <stdint.h>

namespace opd2515_btn {

// Historical (pre-change) cadences. Kept as named constants so a regression in any of
// them is a test failure rather than a silent responsiveness change.
inline constexpr uint32_t kLegacyScreenOnMs = 25u;
inline constexpr uint32_t kLegacyEdgeMs     = 15u;
inline constexpr uint32_t kLegacyLpmMs      = 150u;
inline constexpr uint32_t kLegacyOffMs      = 30u;

struct PaceConfig {
    uint32_t screenOnMs  = kLegacyScreenOnMs; // OLED lit (unchanged)
    uint32_t edgeMs      = kLegacyEdgeMs;     // debounce confirmation (unchanged)
    uint32_t lpmMs       = kLegacyLpmMs;      // `pm sleep` benchmark backoff (unchanged)
    uint32_t offFastMs   = kLegacyOffMs;      // OLED off, recently active == legacy value
    uint32_t offSlowMs   = 200u;              // OLED off and idle; <= offFastMs disables backoff
    uint32_t slowEntryMs = 3000u;             // screen-off dwell before the backoff may engage
    uint32_t burstMs     = 1500u;             // fast window re-armed by any non-idle sample
};

struct PaceState {
    bool     slowPhase;   // the previous sleep ran at offSlowMs
    uint32_t burstMsLeft; // remaining fast window
    uint32_t lastSleepMs; // length of the previous sleep (used to decay burstMsLeft)
    uint32_t slowPolls;
    uint32_t fastPolls;
    uint32_t burstEnters; // slow -> fast transitions caused by activity

    void init() {
        slowPhase = false;
        burstMsLeft = 0u;
        lastSleepMs = 0u;
        slowPolls = 0u;
        fastPolls = 0u;
        burstEnters = 0u;
    }
};

struct PaceInput {
    uint32_t rawMask;     // decoded live key mask for this sample (0 = all keys idle)
    bool     edgePending; // a candidate mask is still waiting for confirmation
    bool     lpmSleeping; // opd2515_lpm_is_sleeping()
    bool     screenOff;   // OLED is off
    uint32_t screenOffMs; // how long the OLED has been off (0 while lit)
};

inline bool
paceAdaptiveEnabled(const PaceConfig &cfg)
{
    return cfg.offSlowMs > cfg.offFastMs;
}

// Samples that must agree before a mask change is treated as a real transition.
// Must be read BEFORE paceStep() for the current sample, because it describes the
// cadence the sample was taken at.
inline uint32_t
paceNeedStable(const PaceState &st)
{
    return st.slowPhase ? 1u : 2u;
}

// Decide how long to sleep before the next observer sample and advance `st`.
inline uint32_t
paceStep(const PaceConfig &cfg, PaceState &st, const PaceInput &in)
{
    // Any key activity, a pending edge, or the OLED being lit re-arms the fast window.
    if (in.rawMask != 0u || in.edgePending || !in.screenOff) {
        if (st.slowPhase) {
            st.burstEnters++;
        }
        st.burstMsLeft = cfg.burstMs;
    } else if (st.burstMsLeft != 0u) {
        st.burstMsLeft = (st.burstMsLeft > st.lastSleepMs) ? (st.burstMsLeft - st.lastSleepMs) : 0u;
    }

    uint32_t pollMs = cfg.screenOnMs;
    bool nextIsSlow = false;
    if (in.edgePending) {
        pollMs = cfg.edgeMs;
    } else if (in.lpmSleeping) {
        pollMs = cfg.lpmMs;
    } else if (in.screenOff) {
        pollMs = cfg.offFastMs;
        if (paceAdaptiveEnabled(cfg) && st.burstMsLeft == 0u && in.screenOffMs >= cfg.slowEntryMs) {
            pollMs = cfg.offSlowMs;
            nextIsSlow = true;
        }
    }
    if (nextIsSlow) {
        st.slowPolls++;
    } else {
        st.fastPolls++;
    }
    st.slowPhase = nextIsSlow;
    st.lastSleepMs = pollMs;
    return pollMs;
}

// Worst-case milliseconds from a physical power-key press to the driver observing the
// matching release (the power key action fires on release, not on press).
//   adaptive: one slow period to detect (accepted on a single sample), then the release
//             costs one offFastMs sample plus one edgeMs confirmation.
//   legacy:   two offFastMs samples to detect, then the same offFastMs + edgeMs release.
inline uint32_t
paceWorstCaseWakeMs(const PaceConfig &cfg)
{
    const uint32_t detect = paceAdaptiveEnabled(cfg) ? cfg.offSlowMs : (cfg.offFastMs * 2u);
    return detect + cfg.offFastMs + cfg.edgeMs;
}

// Observer transactions per second saved while the screen is off and idle.
inline uint32_t
paceIdleWakeupsPerMinute(const PaceConfig &cfg)
{
    const uint32_t period = paceAdaptiveEnabled(cfg) ? cfg.offSlowMs : cfg.offFastMs;
    return (period == 0u) ? 0u : (60000u / period);
}

} // namespace opd2515_btn
