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

int main() {
    testPriorityInvariant();
    testAhitAndUicOpcodes();
    testPrepareRefusesBusy();
    testDrainToQuiesced();
    testDrainTimeoutFails();
    testOnWithoutOff();
    testCancelDuringDrainUngates();
    testFullOffOnAndParked();
    std::printf("ufs_suspend_host_test: ALL PASS (8/8 suites)\n");
    return 0;
}
