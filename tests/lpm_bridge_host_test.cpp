// SPDX-License-Identifier: BSD-2-Clause-Patent
// Gate C host unit tests (ASan + UBSan) for Opd2515LpmBridge.h: the lpm<->ThermalProfile
// mapping, the kernel sysctl write state machine, the manual profile retarget while latched,
// and the userland notification edge-coalesce debounce. The production header is compiled
// directly (board/opd2515/package via -I); no copy of the logic lives here.
#include "Opd2515LpmBridge.h"

#include <cstdio>
#include <cstring>
#include <initializer_list>

using namespace opd2515_lpm_bridge;

static int gFails = 0;

#define CHECK(cond, msg)                                                          \
    do {                                                                          \
        if (!(cond)) {                                                            \
            std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); \
            gFails++;                                                             \
        }                                                                         \
    } while (0)

// Balanced=0, Perf=1, Legacy=2: the thermal_profile ABI (Opd2515ThermalPower.cpp:710-711,
// and its static_assert :42 pinning kLpmConservativeProfile == kThermalProfileBalanced).
static constexpr uint32_t kPerf = 1u, kLegacy = 2u;

static void test_constants_and_validators() {
    CHECK(kLpmConservativeProfile == 0u, "conservative profile == Balanced(0)");
    CHECK(kLpmProfileMax == 2u, "profile max == Legacy(2)");
    CHECK(kLpmOff == 0 && kLpmOn == 1, "lpm off/on values");
    CHECK(kLpmStatusOk == 0, "ok status == 0");
    CHECK(kLpmStatusInvalid == 22, "invalid status == 22 (EINVAL, the ABI the sysctl returns)");
    CHECK(std::strcmp(kLpmSysctlName, "kern.opd2515.lpm") == 0, "sysctl name frozen");

    CHECK(lpmValueIsValid(kLpmOff) && lpmValueIsValid(kLpmOn), "0/1 valid");
    CHECK(!lpmValueIsValid(-1) && !lpmValueIsValid(2) && !lpmValueIsValid(12345), "others invalid");
    CHECK(!lpmValueIsValid(INT32_MIN) && !lpmValueIsValid(INT32_MAX), "extremes invalid");

    CHECK(lpmClampProfile(0u) == 0u && lpmClampProfile(kPerf) == kPerf && lpmClampProfile(kLegacy) == kLegacy,
          "in-range profiles pass through");
    CHECK(lpmClampProfile(3u) == 0u && lpmClampProfile(9u) == 0u && lpmClampProfile(0xffffffffu) == 0u,
          "out-of-range profiles clamp to Balanced");

    CHECK(lpmTargetProfile(kLpmOn, kPerf) == 0u && lpmTargetProfile(kLpmOn, kLegacy) == 0u, "lpm=1 -> Balanced");
    CHECK(lpmTargetProfile(kLpmOff, kPerf) == kPerf && lpmTargetProfile(kLpmOff, kLegacy) == kLegacy,
          "lpm=0 -> saved profile");
    CHECK(lpmTargetProfile(kLpmOff, 7u) == 0u, "lpm=0 -> saved out-of-range clamps");
    CHECK(lpmTargetProfile(2, kPerf) == 0u, "any non-zero lpm acts as on");
}

// Enter/exit for the three starting profiles (Perf / Legacy / Balanced), the 1->1 and 0->0
// idempotency, and the persistence of the snapshot across the exit edge.
static void test_enter_exit_restore_matrix() {
    for (const uint32_t start : {kPerf, kLegacy, 0u}) {
        LpmKernelState st = {};  // fresh kernel: lpm=0, no snapshot
        const auto in = lpmEvaluateWrite(st, kLpmOn, start);
        CHECK(in.error == kLpmStatusOk, "enter: accepted");
        CHECK(in.newLpmOn == 1u, "enter: lpm becomes 1");
        CHECK(in.saveUserProfile == 1u && in.savedUserProfile == start, "enter: pre-switch profile remembered");
        if (start == 0u) {
            CHECK(in.applyProfile == 0u, "enter from Balanced: no redundant write");
        } else {
            CHECK(in.applyProfile == 1u && in.profile == 0u, "enter: target is Balanced");
        }
        lpmCommitWrite(&st, in);
        CHECK(st.lpmOn == 1u && st.savedValid == 1u && st.savedUserProfile == start, "enter: committed");
        const uint32_t cur = 0u;  // LPM holds the machine at Balanced

        const auto again = lpmEvaluateWrite(st, kLpmOn, cur);  // 1->1: idempotent, no re-snapshot
        CHECK(again.error == kLpmStatusOk && again.newLpmOn == 1u, "re-enter: accepted");
        CHECK(again.applyProfile == 0u && again.saveUserProfile == 0u, "re-enter: no switch, snapshot untouched");
        lpmCommitWrite(&st, again);
        CHECK(st.savedUserProfile == start, "re-enter: snapshot not overwritten with Balanced");

        const auto out = lpmEvaluateWrite(st, kLpmOff, cur);  // 1->0: restore
        CHECK(out.error == kLpmStatusOk && out.newLpmOn == 0u, "exit: accepted");
        CHECK(out.saveUserProfile == 0u, "exit: no re-snapshot");
        if (start == 0u) {
            CHECK(out.applyProfile == 0u, "exit to Balanced: no switch (already there)");
        } else {
            CHECK(out.applyProfile == 1u && out.profile == start, "exit: restores the pre-switch profile");
        }
        lpmCommitWrite(&st, out);
        CHECK(st.lpmOn == 0u, "exit: committed");
        CHECK(st.savedValid == 1u && st.savedUserProfile == start, "exit: snapshot survives for the RCA trail");

        const auto off = lpmEvaluateWrite(st, kLpmOff, start == 0u ? 0u : start);  // 0->0: idempotent
        CHECK(off.error == kLpmStatusOk && off.newLpmOn == 0u, "re-off: accepted");
        CHECK(off.applyProfile == 0u && off.saveUserProfile == 0u, "re-off: no switch, no snapshot");
    }
}

// The state machine's defensive edges: a 1->0 with no snapshot restores nothing, an
// out-of-range currentProfile behaves as clamped, and a second latch cycle re-snapshots.
static void test_state_machine_edges() {
    LpmKernelState st = {};
    st.lpmOn = 1u;  // latched with NO snapshot (e.g. state rebuilt after a partial init)
    const auto out = lpmEvaluateWrite(st, kLpmOff, kLegacy);
    CHECK(out.error == kLpmStatusOk && out.applyProfile == 0u, "exit without snapshot: current profile kept");
    lpmCommitWrite(&st, out);
    CHECK(st.lpmOn == 0u && st.savedValid == 0u, "exit without snapshot: nothing invented");

    LpmKernelState fresh = {};
    const auto in = lpmEvaluateWrite(fresh, kLpmOn, 9u);  // out-of-range currentProfile
    CHECK(in.error == kLpmStatusOk && in.savedUserProfile == 0u, "enter: currentProfile clamps before snapshot");
    CHECK(in.applyProfile == 0u, "enter with clamped-to-Balanced current: no redundant write");

    LpmKernelState cyc = {};  // Perf -> LPM -> exit -> Perf again -> LPM -> Legacy chosen... full cycle
    lpmCommitWrite(&cyc, lpmEvaluateWrite(cyc, kLpmOn, kPerf));
    lpmCommitWrite(&cyc, lpmEvaluateWrite(cyc, kLpmOff, 0u));
    CHECK(cyc.lpmOn == 0u && cyc.savedUserProfile == kPerf, "cycle 1: back to Perf");
    const auto in2 = lpmEvaluateWrite(cyc, kLpmOn, kPerf);
    CHECK(in2.saveUserProfile == 1u && in2.savedUserProfile == kPerf, "cycle 2: re-snapshots the live profile");
    lpmCommitWrite(&cyc, in2);
    const auto out2 = lpmEvaluateWrite(cyc, kLpmOff, 0u);
    CHECK(out2.applyProfile == 1u && out2.profile == kPerf, "cycle 2: restores again");
}

// Invalid lpm writes are refused with kLpmStatusInvalid and commit must not touch the state.
static void test_invalid_inputs_rejected() {
    LpmKernelState st = {};
    st.lpmOn = 0u;
    st.savedUserProfile = kLegacy;
    st.savedValid = 1u;
    for (const int32_t bad : {-1, 2, 3, 12345, INT32_MIN, INT32_MAX}) {
        const auto d = lpmEvaluateWrite(st, bad, kPerf);
        CHECK(d.error == kLpmStatusInvalid, "invalid lpm value rejected");
        CHECK(d.newLpmOn == st.lpmOn, "invalid: echo of the current state");
        CHECK(d.applyProfile == 0u && d.saveUserProfile == 0u, "invalid: no side effects offered");
        lpmCommitWrite(&st, d);
        CHECK(st.lpmOn == 0u && st.savedValid == 1u && st.savedUserProfile == kLegacy, "invalid: commit is a no-op");
    }
    {  // defense in depth: a hand-built failed decision must never be applied, whatever it claims
        LpmKernelState keep = {0u, kLegacy, 1u};
        LpmKernelDecision poison = {};
        poison.error = kLpmStatusInvalid;
        poison.newLpmOn = 1u;
        poison.saveUserProfile = 1u;
        poison.savedUserProfile = 3u;
        lpmCommitWrite(&keep, poison);
        CHECK(keep.lpmOn == 0u && keep.savedUserProfile == kLegacy && keep.savedValid == 1u,
              "commit refuses a decision flagged with an error");
    }
    lpmCommitWrite(nullptr, lpmEvaluateWrite(st, kLpmOn, kPerf));  // null state: survives (ASan)
    lpmCommitUserProfileWrite(nullptr, lpmEvaluateUserProfileWrite(st, kPerf));
}

// The debt's core case: while LPM latches lpm=1, a manual thermal_profile write retargets
// what the next lpm=0 will restore; while lpm=0 it changes no snapshot.
static void test_user_profile_retarget_while_latched() {
    LpmKernelState st = {};  // user on Perf
    lpmCommitWrite(&st, lpmEvaluateWrite(st, kLpmOn, kPerf));  // LPM enters, snapshot = Perf
    CHECK(st.savedUserProfile == kPerf && st.lpmOn == 1u, "latched with the Perf snapshot");

    const auto ud = lpmEvaluateUserProfileWrite(st, kLegacy);  // user taps Legacy under LPM
    CHECK(ud.updateSaved == 1u && ud.savedUserProfile == kLegacy, "latched: retarget offered");
    lpmCommitUserProfileWrite(&st, ud);
    CHECK(st.savedUserProfile == kLegacy && st.savedValid == 1u && st.lpmOn == 1u,
          "latched: snapshot rewritten, latch kept (the daemon owns lpm)");

    const auto out = lpmEvaluateWrite(st, kLpmOff, 0u);  // exit LPM
    CHECK(out.error == kLpmStatusOk && out.applyProfile == 1u && out.profile == kLegacy,
          "exit restores the user's NEW choice, not the stale pre-LPM snapshot");

    LpmKernelState idle = {};  // lpm=0: the same manual write must not touch any snapshot
    const auto id = lpmEvaluateUserProfileWrite(idle, kPerf);
    CHECK(id.updateSaved == 0u, "not latched: retarget is a no-op (the 0->1 edge will snapshot live)");
    lpmCommitUserProfileWrite(&idle, id);
    CHECK(idle.savedValid == 0u && idle.savedUserProfile == 0u && idle.lpmOn == 0u, "not latched: state untouched");

    const LpmKernelState latched = {1u, kPerf, 1u};  // out-of-range request clamps, never corrupts
    const auto bad = lpmEvaluateUserProfileWrite(latched, 9u);
    CHECK(bad.updateSaved == 1u && bad.savedUserProfile == 0u, "latched: out-of-range retarget clamps to Balanced");
    LpmKernelState off = {0u, kPerf, 1u};
    lpmCommitUserProfileWrite(&off, lpmEvaluateUserProfileWrite(off, 9u));
    CHECK(off.savedUserProfile == kPerf, "not latched: even a clamped request never writes the snapshot");
}

// Debounce: identical consecutive observations coalesce against the last COMMITTED value;
// a failed (never committed) write retries on the next notification; invalid marks ignored.
static void test_debounce_edge_coalescing() {
    LpmDebounceState ds;
    lpmDebounceInit(&ds);
    CHECK(ds.lastObserved == -1 && ds.lastCommitted == -1, "init: nothing observed or committed");

    int emits = 0, switches = 0;  // the real edges the kernel will see (latched off -> on -> off -> on)
    for (const bool note : {true, true, true, false, false, true, true, true}) {
        const auto d = lpmDebounceObserve(&ds, note);
        if (!d.emitWrite) continue;
        CHECK(d.value == (note ? kLpmOn : kLpmOff), "emit carries the observed value");
        emits++;
        if (d.value == kLpmOn) switches++;
        lpmDebounceMarkCommitted(&ds, d.value);  // the sysctl write succeeded
    }
    CHECK(emits == 3, "eight notifications, three real edges -> three writes");
    CHECK(switches == 2, "two ON edges");
    CHECK(ds.lastObserved == kLpmOn && ds.lastCommitted == kLpmOn, "settled at the last committed value");

    // A fast flicker OFF->ON with only the first write landing: the bounce-back costs no
    // extra write (committed is still 1), and the pending OFF was the single switch.
    CHECK(lpmDebounceObserve(&ds, false).emitWrite, "flicker down: emits");  // NOT committed (write failed)
    const auto back = lpmDebounceObserve(&ds, true);  // flickered back before the daemon wrote
    CHECK(!back.emitWrite, "flicker back to the committed value: no second write (one effective switch)");

    // An uncommitted value re-emits on every notification (edge coalesce only: zero timers,
    // never a silent drop): with commits suppressed, each change of mind must resurface.
    LpmDebounceState nf;
    lpmDebounceInit(&nf);
    CHECK(lpmDebounceObserve(&nf, true).emitWrite, "first ever observation syncs");
    CHECK(lpmDebounceObserve(&nf, true).emitWrite, "uncommitted identical repeat re-emits (coalescing is commit-based)");
    CHECK(lpmDebounceObserve(&nf, false).emitWrite, "change without commit: emits");
    CHECK(lpmDebounceObserve(&nf, false).emitWrite, "still uncommitted: retries (no silent loss)");
    lpmDebounceMarkCommitted(&nf, kLpmOff);
    CHECK(!lpmDebounceObserve(&nf, false).emitWrite, "once committed: identical repeats coalesce");

    lpmDebounceMarkCommitted(&ds, 5);  // invalid: ignored
    CHECK(ds.lastCommitted == kLpmOn, "invalid commit value ignored");
    lpmDebounceMarkCommitted(nullptr, kLpmOn);  // nulls survive under ASan
    const auto nul = lpmDebounceObserve(nullptr, true);
    CHECK(!nul.emitWrite && nul.value == kLpmOn, "null state: no emit, value still reported");

    // End-to-end: the debounce's writes drive the kernel machine; repeats change nothing.
    LpmKernelState st = {};
    LpmDebounceState daemon;
    lpmDebounceInit(&daemon);
    int applied = 0;
    for (const bool note : {true, true, true, true}) {  // burst of identical ON notifications
        const auto d = lpmDebounceObserve(&daemon, note);
        if (!d.emitWrite) continue;
        const auto k = lpmEvaluateWrite(st, d.value, kPerf);
        if (k.applyProfile) applied++;
        lpmCommitWrite(&st, k);
        lpmDebounceMarkCommitted(&daemon, d.value);
        CHECK(st.savedUserProfile == kPerf, "burst: the snapshot is the pre-switch profile, written once");
    }
    CHECK(applied == 1, "four notifications -> one profile switch");
}

int main() {
    test_constants_and_validators();
    test_enter_exit_restore_matrix();
    test_state_machine_edges();
    test_invalid_inputs_rejected();
    test_user_profile_retarget_while_latched();
    test_debounce_edge_coalescing();
    if (gFails == 0) {
        std::printf("PASS: lpm_bridge_host_test (6/6 suites)\n");
        return 0;
    }
    std::fprintf(stderr, "FAIL: lpm_bridge_host_test (%d failures)\n", gFails);
    return 1;
}
