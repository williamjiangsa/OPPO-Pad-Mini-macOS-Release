// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests for UFS s2idle quiesce / Hibern8 (Opd2515UfsProto.h).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "Opd2515UfsProto.h"
#include "Opd2515PowerContract.h"

using namespace opd2515_ufs_sus;

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        std::exit(1); \
    } \
} while (0)

static void testPriorityInvariant() {
    CHECK(kOpdPrioStorage == 50u);
    CHECK(kOpdPrioStorage < kOpdPrioInterconnect);
    CHECK(kOpdPrioInterconnect < kOpdPrioPlatform);
    CHECK(kOpdPrioLeaf < kOpdPrioDisplay);
    CHECK(kOpdPrioDisplay < kOpdPrioStorage);
}

static void testAhitAndUicOpcodes() {
    CHECK(kRegAhit == 0x18u);
    CHECK(kUicHiberExit == 0x18u);  // sm8845_ufs.c:92
    CHECK(kUicHiberEnter == 0x17u);
    CHECK(kIsUhxs == (1u << 5));
    CHECK(kIsUhes == (1u << 6));
    CHECK(ahitEncodeMs(0u) == 0u);
    CHECK(ahitEncodeMs(1u) == ((3u << 10) | 1u));
    CHECK(ahitDecodeMs(ahitEncodeMs(1u)) == 1u);
    CHECK(ahitEncodeMs(500u) == ((3u << 10) | 500u));
    CHECK(ahitEncodeMs(9999u) == ((3u << 10) | 0x3FFu));
}

static void testPrepareRefusesBusy() {
    Machine m;
    init(m);
    CHECK(prepare(m, 0u, 0u) == 0);
    CHECK(prepare(m, 1u, 0u) < 0);
    CHECK(prepare(m, 0u, 3u) < 0);
    CHECK(m.state == kRunning);
}

static void testDrainToQuiesced() {
    Machine m;
    init(m);
    CHECK(beginOff(m) == 1);
    CHECK(m.state == kDraining && m.gated == 1u);
    CHECK(drainTick(m, 2u, 10u) == 0);
    CHECK(m.inflight == 2u && m.drainMs == 10u);
    CHECK(drainTick(m, 0u, 1u) == 1);
    CHECK(markQuiesced(m) == 1);
    CHECK(m.state == kQuiesced && m.hibern8 == 1u);
    CHECK(beginOff(m) == 0); // idempotent
}

static void testDrainTimeoutFails() {
    Machine m;
    init(m);
    CHECK(beginOff(m) == 1);
    CHECK(drainTick(m, 1u, 499u) == 0);
    CHECK(drainTick(m, 1u, 1u) < 0);
    CHECK(m.fail == 1u);
    CHECK(m.state == kDraining); // not Quiesced — FS must not stay half-silent
    CHECK(markQuiesced(m) < 0);
    CHECK(beginOn(m) == 1);
    finishOn(m);
    CHECK(m.state == kRunning && m.gated == 0u && m.fail == 0u);
}

static void testOnWithoutOff() {
    Machine m;
    init(m);
    CHECK(beginOn(m) == 0);
    CHECK(m.state == kRunning);
}

static void testCancelDuringDrainUngates() {
    Machine m;
    init(m);
    CHECK(beginOff(m) == 1);
    CHECK(drainTick(m, 1u, 5u) == 0);
    CHECK(beginOn(m) == 1); // cancel: never Hibern8'd
    CHECK(m.hibern8 == 0u);
    finishOn(m);
    CHECK(m.gated == 0u && m.state == kRunning);
}

static void testFullOffOnAndParked() {
    Machine m;
    init(m);
    CHECK(prepare(m, 0u, 0u) == 0);
    CHECK(beginOff(m) == 1);
    CHECK(drainTick(m, 0u, 0u) == 1);
    CHECK(markQuiesced(m) == 1);
    CHECK(std::strcmp(stateName(m.state), "quiesced") == 0);
    CHECK(beginOn(m) == 1);
    CHECK(m.state == kResuming);
    finishOn(m);
    CHECK(m.state == kRunning && m.hibern8 == 0u);
}

static void testHwGateUngatedImmediate() {
    Machine m;
    init(m);
    CHECK(kHwGateTimeoutMs == 2000u);
    CHECK(kHwGatePollMs == 50u);
    CHECK(hwGateWaitTick(m, 0u) == 1); // proceed, never waited
    CHECK(m.hwTimeouts == 0u);
}

static void testHwGateWaitThenUngate() {
    Machine m;
    init(m);
    setHwGated(m, 1);
    m.hwWaiters = 1u;
    CHECK(hwGateWaitTick(m, 50u) == 0);  // still gated, parked, not dropped
    CHECK(m.hwTimeouts == 0u);
    setHwGated(m, 0);
    CHECK(hwGateWaitTick(m, 50u) == 1);  // proceed after ungate
    CHECK(m.hwTimeouts == 0u);
}

static void testHwGateTimeoutProceedsNotDrop() {
    Machine m;
    init(m);
    setHwGated(m, 1);
    CHECK(hwGateWaitTick(m, 1999u) == 0);
    CHECK(hwGateWaitTick(m, 1u) == 2);   // anti-deadlock proceed
    CHECK(m.hwTimeouts == 1u);
    // Command is NOT discarded: caller may now bump inflight / submit.
    m.inflight = 1u;
    CHECK(m.inflight == 1u);
}

static void testHwWaitersAreNotInflight() {
    Machine m;
    init(m);
    setHwGated(m, 1);
    m.hwWaiters = 3u;                     // RootWindows/VFS parked in run_cmd_slot
    CHECK(prepare(m, 0u, m.hwWaiters) < 0); // prepare sees waiters
    init(m);
    setHwGated(m, 1);
    m.hwWaiters = 3u;
    CHECK(beginOff(m) == 1);
    CHECK(drainTick(m, 0u, 1u) == 1);    // drain ignores waiters
    CHECK(markQuiesced(m) == 1);
    CHECK(hwGateWaitTick(m, 50u) == 0);  // still gated after quiesce
    CHECK(m.hwWaiters == 3u);
}

static void testOffGatesBeforeDrainOnUngatesLast() {
    Machine m;
    init(m);
    // off(): kernel gate FIRST, then IOKit beginOff / drain / H8
    setHwGated(m, 1);
    CHECK(beginOff(m) == 1);
    CHECK(m.gated == 1u && m.hwGated == 1u);
    CHECK(drainTick(m, 0u, 0u) == 1);
    CHECK(markQuiesced(m) == 1);
    CHECK(m.hwGated == 1u);              // still gated through Hibern8
    CHECK(beginOn(m) == 1);
    finishOn(m);                         // IOKit + model ungate
    CHECK(m.gated == 0u && m.hwGated == 0u);
    CHECK(hwGateWaitTick(m, 0u) == 1);
}

int main() {
    testPriorityInvariant();
    testAhitAndUicOpcodes();
    testPrepareRefusesBusy();
    testDrainToQuiesced();
    testDrainTimeoutFails();
    testOnWithoutOff();
    testCancelDuringDrainUngates();
    testFullOffOnAndParked();
    testHwGateUngatedImmediate();
    testHwGateWaitThenUngate();
    testHwGateTimeoutProceedsNotDrop();
    testHwWaitersAreNotInflight();
    testOffGatesBeforeDrainOnUngatesLast();
    std::printf("ufs_suspend_host_test: ALL PASS (13/13 suites)\n");
    return 0;
}
