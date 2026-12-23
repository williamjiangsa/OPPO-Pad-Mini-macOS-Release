// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// Real-source Mac host C++17 unit test (ASan+UBSan) for the OPD2515 platform-sleep
// boot-CPU wake-source poll loop (phase C enterPlatformSleep).
//
// Directly #includes production header board/opd2515/package/Opd2515PlatformSleepProto.h,
// the same state machine Opd2515PlatformSleep.cpp runs while every driver is off.

#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "../board/opd2515/package/Opd2515PlatformSleepProto.h"

using namespace opd2515_psleep;

namespace {

PollInput sample(uint32_t btn, uint32_t sliceMs, uint8_t lidClosed = 1u,
                 uint8_t cancel = 0u, uint8_t readOk = 1u) {
    PollInput in{};
    in.btnMask = btn;
    in.sliceMs = sliceMs;
    in.lidClosed = lidClosed;
    in.cancelReq = cancel;
    in.readOk = readOk;
    return in;
}

// Drive the loop with the key released until it either finishes or hits `maxIters`.
uint32_t runIdle(const PollConfig &cfg, PollState &st, uint32_t maxIters = 100000u) {
    uint32_t iters = 0u;
    while (st.phase != kPhaseDone && iters < maxIters) {
        pollStep(cfg, st, sample(0u, cfg.pollMs));
        iters++;
    }
    return iters;
}

// --- 1. SS3 parameter must be OPD2515's, never onepluspad's -----------------------
void testPsciConstants() {
    static_assert(kPsciStateSs3 == 0x0200b354u, "SS3 must be the OPD2515 live.dts value");
    static_assert(kPsciStateSs3 != kPsciStateSs3Foreign, "must not use onepluspad's 0x0200c354");
    static_assert(kPsciStateCl5 == 0x01000054u, "CL5 param from patch 0014");
    static_assert(kPsciStateC4 == 0x00000004u, "C4 param from patch 0014");
    static_assert(kPsciModeSs3 == 3u && kPsciModeCl5 == 2u, "patch 0014 mode numbering");
    // The poll period must always leave next_pop above SS3 min-residency, otherwise the
    // last-man check in patch 0014 would reject SS3 every single time.
    static_assert(kPollMsMin * 1000u > kPsciSs3MinResUs, "100 ms poll must clear 10150 us");
    static_assert(kPollMsMin * 1000u > kPsciCl5MinResUs, "100 ms poll must clear 9144 us");
}

// --- 2. Tier gating: only tier 1 ever touches the PSCI mode -----------------------
void testTierGating() {
    PollConfig t0; // default
    assert(t0.tier == kTierPollOnly);
    assert(!psleepShouldRaisePsci(t0));
    assert(psleepTargetPsciMode(t0) == kPsciModeWfi);

    PollConfig t1 = t0;
    t1.tier = kTierSs3;
    assert(psleepShouldRaisePsci(t1));
    assert(psleepTargetPsciMode(t1) == kPsciModeSs3);

    // The default (what ships) must be the low-risk tier, i.e. no SS3 delivery.
    assert(std::strcmp(psleepTierName(PollConfig{}.tier), "poll-only(no-ss3)") == 0);
    // ...and the loop itself is byte-identical between the two tiers.
    PollState a, b;
    a.init(); b.init();
    for (int i = 0; i < 40; ++i) {
        const uint32_t ra = pollStep(t0, a, sample(0u, t0.pollMs));
        const uint32_t rb = pollStep(t1, b, sample(0u, t1.pollMs));
        assert(ra == rb && a.phase == b.phase && a.wake == b.wake);
    }
}

// --- 3. Config validation refuses anything that could hang the device --------------
void testConfigUsable() {
    assert(psleepConfigUsable(PollConfig{}));
    PollConfig c;
    c.maxSleepSec = 0u;                 // unbounded sleep: refused in v1
    assert(!psleepConfigUsable(c));
    c = PollConfig{}; c.maxSleepSec = kMaxSleepSecCap + 1u;
    assert(!psleepConfigUsable(c));
    c = PollConfig{}; c.pollMs = 99u;   // below SS3 min-residency margin
    assert(!psleepConfigUsable(c));
    c = PollConfig{}; c.pollMs = 201u;  // above the responsiveness window
    assert(!psleepConfigUsable(c));
    c = PollConfig{}; c.maxReadFails = 0u;
    assert(!psleepConfigUsable(c));
    for (uint32_t ms : {0u, 1u, 99u}) assert(psleepClampPollMs(ms) == kPollMsMin);
    for (uint32_t ms : {201u, 1000u, 0xffffffffu}) assert(psleepClampPollMs(ms) == kPollMsMax);
    assert(psleepClampPollMs(150u) == 150u);
    assert(psleepClampMaxSleepSec(999999u) == kMaxSleepSecCap);
}

// --- 4. The key that put us to sleep must not wake us immediately ------------------
void testSettleArming() {
    PollConfig cfg;  // settleMs = 400, pollMs = 150
    PollState st; st.init();

    // Power held down across the first samples: must NOT wake, must stay in settle.
    for (int i = 0; i < 20; ++i) {
        const uint32_t next = pollStep(cfg, st, sample(kBtnPower, cfg.pollMs));
        assert(next == cfg.pollMs);
        assert(st.phase == kPhaseSettle);
        assert(st.wake == kWakeNone);
        assert(st.everReleased == 0u);
    }
    // Release: arming still needs the settle dwell, which has long since passed here.
    pollStep(cfg, st, sample(0u, cfg.pollMs));
    assert(st.everReleased == 1u);
    assert(st.phase == kPhaseArmed);
    // Now a press is a real wake.
    assert(pollStep(cfg, st, sample(kBtnPower, cfg.pollMs)) == 0u);
    assert(st.phase == kPhaseDone && st.wake == kWakePowerKey);
    assert(psleepWakeIsUserSource(st.wake));

    // A release that happens before settleMs must still wait for the dwell.
    PollState q; q.init();
    pollStep(cfg, q, sample(0u, 100u));   // t=100 ms, released
    assert(q.everReleased == 1u && q.phase == kPhaseSettle);
    pollStep(cfg, q, sample(0u, 100u));   // t=200
    assert(q.phase == kPhaseSettle);
    pollStep(cfg, q, sample(0u, 100u));   // t=300
    assert(q.phase == kPhaseSettle);
    pollStep(cfg, q, sample(0u, 100u));   // t=400 -> dwell satisfied
    assert(q.phase == kPhaseArmed);
}

// --- 5. Deadman: the loop always terminates, even with a stuck key -----------------
void testDeadman() {
    PollConfig cfg;
    cfg.maxSleepSec = 2u;
    PollState st; st.init();
    // Power key welded down: never arms, so only the deadman can end this.
    uint32_t iters = 0u;
    while (st.phase != kPhaseDone && iters < 1000u) {
        pollStep(cfg, st, sample(kBtnPower, cfg.pollMs));
        iters++;
    }
    assert(st.phase == kPhaseDone);
    assert(st.wake == kWakeDeadman);
    assert(!psleepWakeIsUserSource(st.wake));
    assert(st.elapsedMs >= 2000u);
    assert(st.elapsedMs < 2000u + cfg.pollMs); // fires on the first slice past the limit

    // Idle (nothing pressed at all) also terminates on the deadman, not by hanging.
    PollState idle; idle.init();
    const uint32_t n = runIdle(cfg, idle);
    assert(idle.phase == kPhaseDone && idle.wake == kWakeDeadman);
    assert(n <= (2000u / cfg.pollMs) + 2u);
}

// --- 6. Cancel from the sequencer outranks everything ------------------------------
void testCancel() {
    PollConfig cfg;
    PollState st; st.init();
    pollStep(cfg, st, sample(0u, cfg.pollMs));
    assert(pollStep(cfg, st, sample(0u, cfg.pollMs, 1u, /*cancel*/1u)) == 0u);
    assert(st.phase == kPhaseDone && st.wake == kWakeCancel);
    // Cancel beats a simultaneous deadman and a simultaneous power press.
    PollState s2; s2.init();
    PollConfig c2 = cfg; c2.maxSleepSec = 1u;
    assert(pollStep(c2, s2, sample(kBtnPower, 5000u, 1u, 1u)) == 0u);
    assert(s2.wake == kWakeCancel);
}

// --- 7. A dead SPMI observer bails out instead of sleeping blind -------------------
void testReadFailBailout() {
    PollConfig cfg;
    cfg.maxReadFails = 3u;
    PollState st; st.init();
    pollStep(cfg, st, sample(0u, cfg.pollMs, 1u, 0u, /*readOk*/0u));
    assert(st.readFails == 1u && st.phase == kPhaseSettle);
    pollStep(cfg, st, sample(0u, cfg.pollMs, 1u, 0u, 0u));
    assert(st.readFails == 2u && st.phase == kPhaseSettle);
    assert(pollStep(cfg, st, sample(0u, cfg.pollMs, 1u, 0u, 0u)) == 0u);
    assert(st.phase == kPhaseDone && st.wake == kWakeReadFail);

    // A single glitch in the middle of a healthy run must NOT trip the bail-out.
    PollState g; g.init();
    for (int i = 0; i < 10; ++i) {
        pollStep(cfg, g, sample(0u, cfg.pollMs));
        pollStep(cfg, g, sample(0u, cfg.pollMs, 1u, 0u, 0u)); // one bad sample
        assert(g.readFails == 1u);
        assert(g.phase != kPhaseDone || g.wake != kWakeReadFail);
    }
    // A failed sample must never be interpreted as a key press.
    PollState f; f.init();
    f.phase = kPhaseArmed;
    f.everReleased = 1u;
    pollStep(cfg, f, sample(kBtnPower, cfg.pollMs, 1u, 0u, /*readOk*/0u));
    assert(f.phase != kPhaseDone);
}

// --- 8. Hall lid, when a pollable source exists -------------------------------------
void testHallLid() {
    PollConfig cfg;
    cfg.hallAvailable = 1u;
    PollState st; st.init();
    // Lid closed is the reason we slept: it must not arm until the lid is still closed
    // AND the key is released AND the dwell has passed.
    pollStep(cfg, st, sample(kBtnPower, cfg.pollMs, /*lidClosed*/1u));
    assert(st.phase == kPhaseSettle);
    pollStep(cfg, st, sample(0u, cfg.pollMs, 1u));
    pollStep(cfg, st, sample(0u, cfg.pollMs, 1u));
    pollStep(cfg, st, sample(0u, cfg.pollMs, 1u));
    assert(st.phase == kPhaseArmed);
    // Opening the lid wakes.
    assert(pollStep(cfg, st, sample(0u, cfg.pollMs, /*lidClosed*/0u)) == 0u);
    assert(st.phase == kPhaseDone && st.wake == kWakeHallLid);

    // With no pollable hall source (the shipping default) lidClosed is ignored entirely.
    PollConfig off;
    assert(off.hallAvailable == 0u);
    PollState s2; s2.init();
    for (int i = 0; i < 10; ++i) pollStep(off, s2, sample(0u, off.pollMs, /*lidClosed*/0u));
    assert(s2.phase == kPhaseArmed && s2.wake == kWakeNone);
}

// --- 9. Forensics heartbeat cadence ------------------------------------------------
void testHeartbeat() {
    PollConfig cfg;
    cfg.markEveryN = 4u;
    cfg.maxSleepSec = 3600u;
    PollState st; st.init();
    uint32_t marks = 0u;
    for (uint32_t i = 1u; i <= 40u; ++i) {
        pollStep(cfg, st, sample(0u, cfg.pollMs));
        if (st.markNow) marks++;
        assert((st.markNow != 0u) == (i % 4u == 0u));
    }
    assert(marks == 10u && st.heartbeats == 10u);
    // markEveryN == 0 disables the heartbeat without affecting anything else.
    PollConfig z = cfg; z.markEveryN = 0u;
    PollState s2; s2.init();
    for (int i = 0; i < 50; ++i) {
        pollStep(z, s2, sample(0u, z.pollMs));
        assert(s2.markNow == 0u);
    }
    assert(s2.heartbeats == 0u);
}

// --- 10. Reason mapping onto the SDAM forensics codes -------------------------------
void testForensicsReasonMapping() {
    assert(psleepForensicsReason(kWakePowerKey) == 2u);  // kReasonPowerKey
    assert(psleepForensicsReason(kWakeHallLid) == 3u);   // kReasonHallLid
    assert(psleepForensicsReason(kWakeDeadman) == 5u);   // kReasonRtcAlarm
    assert(psleepForensicsReason(kWakeCancel) == 11u);   // kReasonUserReboot
    assert(psleepForensicsReason(kWakeReadFail) == 7u);  // kReasonUnknownIrq
    assert(psleepForensicsReason(kWakeNone) == 0u);
    for (unsigned w = 0; w < 256u; ++w) {
        assert(psleepForensicsReason(static_cast<uint8_t>(w)) <= 63u); // fits the 6-bit field
        assert(psleepWakeName(static_cast<uint8_t>(w)) != nullptr);
        assert(psleepPhaseName(static_cast<uint8_t>(w)) != nullptr);
    }
}

// --- 11. The loop can never spin forever or return a bad period ----------------------
void testAlwaysTerminates() {
    for (uint32_t maxSec : {1u, 2u, 5u}) {
        for (uint32_t pollMs : {100u, 150u, 200u}) {
            for (uint32_t btn : {0u, 1u, 2u, 4u, 7u}) {
                for (int readOk = 0; readOk < 2; ++readOk) {
                    for (int hall = 0; hall < 2; ++hall) {
                        PollConfig cfg;
                        cfg.maxSleepSec = maxSec;
                        cfg.pollMs = pollMs;
                        cfg.hallAvailable = static_cast<uint8_t>(hall);
                        assert(psleepConfigUsable(cfg));
                        PollState st; st.init();
                        uint32_t iters = 0u;
                        while (st.phase != kPhaseDone && iters < 10000u) {
                            const uint32_t next = pollStep(
                                cfg, st, sample(btn, pollMs, 1u, 0u,
                                                static_cast<uint8_t>(readOk)));
                            if (st.phase != kPhaseDone) {
                                assert(next >= kPollMsMin && next <= kPollMsMax);
                            } else {
                                assert(next == 0u);
                            }
                            iters++;
                        }
                        assert(st.phase == kPhaseDone);
                        assert(st.wake != kWakeNone);
                        // Bounded by the deadman (or by the read-fail bail-out, which is
                        // tighter), never by the iteration guard.
                        assert(iters < 10000u);
                        // Calling again after done is a no-op returning 0.
                        const uint8_t w = st.wake;
                        assert(pollStep(cfg, st, sample(0u, pollMs)) == 0u);
                        assert(st.wake == w);
                    }
                }
            }
        }
    }
}

} // namespace

int main() {
    testPsciConstants();
    testTierGating();
    testConfigUsable();
    testSettleArming();
    testDeadman();
    testCancel();
    testReadFailBailout();
    testHallLid();
    testHeartbeat();
    testForensicsReasonMapping();
    testAlwaysTerminates();
    std::printf("  PASS: platform_sleep_host_test (boot-CPU wake poll loop: SS3=0x0200b354 not "
                "onepluspad c354, tier gating, settle-arming so the sleep key cannot self-wake, "
                "deadman, cancel precedence, SPMI read-fail bail-out, hall lid, heartbeat, "
                "always-terminates sweep ASan+UBSan 100%% OK)\n");
    return 0;
}
