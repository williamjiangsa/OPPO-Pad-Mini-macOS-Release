// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// Real-source Mac host C++17 unit test (ASan+UBSan) for the OPD2515 physical-button
// adaptive SPMI observer poll pacing (periodic wake-source reduction).
//
// Directly #includes production header board/opd2515/package/Opd2515ButtonPaceProto.h,
// the same state machine the Opd2515Buttons.cpp poll thread runs.

#include <cassert>
#include <cstdio>
#include <initializer_list>

#include "../board/opd2515/package/Opd2515ButtonPaceProto.h"

using namespace opd2515_btn;

namespace {

PaceInput idleScreenOff(uint32_t offMs) {
    PaceInput in{};
    in.rawMask = 0u;
    in.edgePending = false;
    in.lpmSleeping = false;
    in.screenOff = true;
    in.screenOffMs = offMs;
    return in;
}

PaceInput idleScreenOn() {
    PaceInput in{};
    in.rawMask = 0u;
    in.edgePending = false;
    in.lpmSleeping = false;
    in.screenOff = false;
    in.screenOffMs = 0u;
    return in;
}

// Run the loop with the screen off and nothing happening until it settles, returning
// the total simulated milliseconds spent and the period it settled at.
uint32_t settleToSlow(const PaceConfig &cfg, PaceState &st, uint32_t startOffMs,
                      uint32_t *outLastPeriod, uint32_t maxIters = 10000u) {
    uint32_t t = startOffMs;
    uint32_t period = 0u;
    for (uint32_t i = 0; i < maxIters; ++i) {
        period = paceStep(cfg, st, idleScreenOff(t));
        t += period;
        if (st.slowPhase) break;
    }
    if (outLastPeriod) *outLastPeriod = period;
    return t - startOffMs;
}

// --- 1. Screen-on / debounce / pm-sleep cadences must not regress -----------------
void testFastCadencesUnchanged() {
    PaceConfig cfg;
    PaceState st; st.init();

    // OLED lit, nothing pressed -> historical 25 ms.
    assert(paceStep(cfg, st, idleScreenOn()) == kLegacyScreenOnMs);
    assert(!st.slowPhase);

    // Pending edge always wins, screen on or off, idle or not.
    for (int screenOff = 0; screenOff < 2; ++screenOff) {
        for (int lpm = 0; lpm < 2; ++lpm) {
            PaceState e; e.init();
            PaceInput in = screenOff ? idleScreenOff(600000u) : idleScreenOn();
            in.edgePending = true;
            in.lpmSleeping = (lpm != 0);
            assert(paceStep(cfg, e, in) == kLegacyEdgeMs);
            assert(!e.slowPhase);
        }
    }

    // `pm sleep` backoff is owned by the LPM driver and must stay exactly 150 ms even
    // after the screen has been off for hours.
    PaceState l; l.init();
    PaceInput lin = idleScreenOff(8u * 3600u * 1000u);
    lin.lpmSleeping = true;
    for (int i = 0; i < 50; ++i) {
        assert(paceStep(cfg, l, lin) == kLegacyLpmMs);
    }
    assert(l.slowPolls == 0u);
}

// --- 2. The backoff only engages after both gates are satisfied ------------------
void testSlowEntryGates() {
    PaceConfig cfg;
    PaceState st; st.init();

    // Screen just went off: the burst window was armed while the OLED was lit, so the
    // first samples must stay at the legacy 30 ms.
    assert(paceStep(cfg, st, idleScreenOn()) == cfg.screenOnMs);
    assert(st.burstMsLeft == cfg.burstMs);

    uint32_t t = 0u;
    while (t < cfg.burstMs) {
        const uint32_t p = paceStep(cfg, st, idleScreenOff(t));
        assert(p == cfg.offFastMs);   // burst window not expired yet
        assert(!st.slowPhase);
        t += p;
    }
    // Burst expired but the 3 s screen-off dwell has not: still fast.
    while (t < cfg.slowEntryMs) {
        const uint32_t p = paceStep(cfg, st, idleScreenOff(t));
        assert(p == cfg.offFastMs);
        assert(!st.slowPhase);
        t += p;
    }
    // Both gates satisfied -> slow.
    assert(paceStep(cfg, st, idleScreenOff(t)) == cfg.offSlowMs);
    assert(st.slowPhase);
    assert(st.slowPolls == 1u);
    // Total time before the first slow sample is bounded by the dwell gate (+1 period).
    assert(t <= cfg.slowEntryMs + cfg.offFastMs);
}

// --- 3. One non-idle sample snaps straight back to the fast cadence ---------------
void testActivitySnapsBackToFast() {
    PaceConfig cfg;
    PaceState st; st.init();
    uint32_t period = 0u;
    (void)settleToSlow(cfg, st, 0u, &period);
    assert(st.slowPhase && period == cfg.offSlowMs);
    const uint32_t burstsBefore = st.burstEnters;

    // A single sample with the power bit set.
    PaceInput press = idleScreenOff(600000u);
    press.rawMask = 1u;
    assert(paceStep(cfg, st, press) == cfg.offFastMs);
    assert(!st.slowPhase);
    assert(st.burstEnters == burstsBefore + 1u);
    assert(st.burstMsLeft == cfg.burstMs);

    // ...and it stays fast until the burst window has been consumed by fast sleeps.
    // The window is decayed by the *previous* sleep and checked post-decay, so the
    // sample that drains it to 0 is already the first slow one.
    uint32_t t = 0u;
    while (true) {
        const uint32_t p = paceStep(cfg, st, idleScreenOff(600000u));
        if (st.slowPhase) {
            assert(p == cfg.offSlowMs);
            break;
        }
        assert(p == cfg.offFastMs);
        t += p;
        assert(t <= cfg.burstMs); // must not stay fast longer than the window
    }
    // The fast window really did cover ~burstMs of wall time (one period of slack).
    assert(t + cfg.offFastMs >= cfg.burstMs);
}

// --- 4. Presses are still detected: single-sample accept on the slow phase --------
void testSlowPhaseAcceptsOnOneSample() {
    PaceConfig cfg;
    PaceState st; st.init();
    (void)settleToSlow(cfg, st, 0u, nullptr);
    assert(st.slowPhase);
    // A sample taken right after a slow sleep is accepted on its own; two 200 ms
    // samples would require a >=400 ms hold.
    assert(paceNeedStable(st) == 1u);

    // Every fast cadence keeps the historical two-sample debounce.
    PaceInput press = idleScreenOff(600000u);
    press.rawMask = 1u;
    (void)paceStep(cfg, st, press);
    assert(!st.slowPhase);
    assert(paceNeedStable(st) == 2u);

    PaceState on; on.init();
    (void)paceStep(cfg, on, idleScreenOn());
    assert(paceNeedStable(on) == 2u);
}

// --- 5. Wake latency stays inside the <300 ms budget ------------------------------
void testWakeLatencyBudget() {
    PaceConfig cfg;
    assert(paceAdaptiveEnabled(cfg));
    // 200 ms detect + 30 ms next sample + 15 ms confirm = 245 ms.
    assert(paceWorstCaseWakeMs(cfg) == 245u);
    assert(paceWorstCaseWakeMs(cfg) < 300u);

    // The whole documented tuning range must stay inside budget at <=250 ms, and the
    // 300 ms end of the brief's range is the first value that exceeds it.
    for (uint32_t slow = 30u; slow <= 1000u; slow += 5u) {
        PaceConfig c = cfg;
        c.offSlowMs = slow;
        const uint32_t w = paceWorstCaseWakeMs(c);
        assert(w == (paceAdaptiveEnabled(c) ? slow + 45u : 105u));
        if (slow <= 250u) assert(w <= 295u);
    }

    // Legacy/rollback config: 2x30 ms detect (two-sample debounce) + 30 + 15 = 105 ms.
    PaceConfig legacy = cfg;
    legacy.offSlowMs = kLegacyOffMs;
    assert(!paceAdaptiveEnabled(legacy));
    assert(paceWorstCaseWakeMs(legacy) == 105u);
    // The adaptive default costs at most 140 ms more than the legacy fixed poll.
    assert(paceWorstCaseWakeMs(cfg) - paceWorstCaseWakeMs(legacy) == 140u);
}

// --- 6. Rollback really is the old behaviour --------------------------------------
void testRollbackIsByteIdentical() {
    for (uint32_t slow : {0u, 1u, 29u, kLegacyOffMs}) {
        PaceConfig cfg;
        cfg.offSlowMs = slow;
        assert(!paceAdaptiveEnabled(cfg));
        PaceState st; st.init();
        // Screen off for a week, nothing happening: still the historical 30 ms.
        for (int i = 0; i < 500; ++i) {
            assert(paceStep(cfg, st, idleScreenOff(7u * 24u * 3600u * 1000u)) == kLegacyOffMs);
            assert(!st.slowPhase);
            assert(paceNeedStable(st) == 2u);
        }
        assert(st.slowPolls == 0u);
        assert(st.fastPolls == 500u);
        assert(paceIdleWakeupsPerMinute(cfg) == 2000u); // 60000 / 30
    }
}

// --- 7. The actual power win --------------------------------------------------------
void testWakeupReduction() {
    PaceConfig legacy;
    legacy.offSlowMs = kLegacyOffMs;
    PaceConfig adaptive;                     // 200 ms default
    const uint32_t before = paceIdleWakeupsPerMinute(legacy);   // 2000/min == 33.3/s
    const uint32_t after = paceIdleWakeupsPerMinute(adaptive);  //  300/min ==  5/s
    assert(before == 2000u && after == 300u);
    assert(((before - after) * 100u) / before == 85u);          // 85% fewer idle wakeups

    // Long-idle steady state: essentially every sample runs at the slow cadence.
    PaceState st; st.init();
    (void)settleToSlow(adaptive, st, 0u, nullptr);
    const uint32_t fastAtSettle = st.fastPolls;
    uint32_t t = 600000u;
    for (int i = 0; i < 1000; ++i) {
        t += paceStep(adaptive, st, idleScreenOff(t));
    }
    assert(st.fastPolls == fastAtSettle); // zero extra fast samples once settled
    assert(st.slowPolls >= 1000u);
}

// --- 8. No state can wedge the loop (sleep is always a sane, bounded period) --------
void testNoWedge() {
    for (uint32_t slow : {0u, 30u, 200u, 1000u}) {
        PaceConfig cfg;
        cfg.offSlowMs = slow;
        for (uint32_t raw = 0u; raw <= 7u; ++raw) {
            for (int edge = 0; edge < 2; ++edge) {
                for (int lpm = 0; lpm < 2; ++lpm) {
                    for (int off = 0; off < 2; ++off) {
                        for (uint32_t offMs : {0u, 100u, 2999u, 3000u, 600000u}) {
                            PaceState st; st.init();
                            PaceInput in{};
                            in.rawMask = raw;
                            in.edgePending = (edge != 0);
                            in.lpmSleeping = (lpm != 0);
                            in.screenOff = (off != 0);
                            in.screenOffMs = offMs;
                            for (int rep = 0; rep < 3; ++rep) {
                                const uint32_t p = paceStep(cfg, st, in);
                                assert(p >= kLegacyEdgeMs);
                                assert(p <= 1000u);
                                // The slow cadence is unreachable unless every gate holds.
                                if (st.slowPhase) {
                                    assert(paceAdaptiveEnabled(cfg));
                                    assert(in.screenOff && !in.edgePending && !in.lpmSleeping);
                                    assert(in.rawMask == 0u);
                                    assert(in.screenOffMs >= cfg.slowEntryMs);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

} // namespace

int main() {
    testFastCadencesUnchanged();
    testSlowEntryGates();
    testActivitySnapsBackToFast();
    testSlowPhaseAcceptsOnOneSample();
    testWakeLatencyBudget();
    testRollbackIsByteIdentical();
    testWakeupReduction();
    testNoWedge();
    std::printf("  PASS: btn_pace_host_test (adaptive screen-off SPMI poll: 30->200ms idle, "
                "-85%% wakeups, 245ms worst-case wake, fast/debounce/pm-sleep cadences "
                "unchanged, boot-arg rollback ASan+UBSan 100%% OK)\n");
    return 0;
}
