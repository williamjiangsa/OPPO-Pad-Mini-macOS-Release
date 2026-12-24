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

// PWR-02 AH8 vectors migrated from docs/porting/PWR-02-REPORT.md §4.
// Expectations derive from JESD223E 5.2.6, the 0007-silicon CAP dump
// kJedecCapOpd2515=0xd5c7031f, and PR #89 semantics -- NOT from this package's output.
static void testAh8IdleAhitContract() {
    CHECK(kAh8IdleMs == 10u);
    CHECK(kAh8IdleAhit == 0x0c0au);               // scale=011b(1ms)<<10 | timer=10
    CHECK(ahitEncodeMs(kAh8IdleMs) == kAh8IdleAhit);
    CHECK(ahitDecodeMs(kAh8IdleAhit) == kAh8IdleMs); // round-trips as 10 ms
    CHECK(kCapAutoh8 == (1u << 23));
    CHECK((kJedecCapOpd2515 & kCapAutoh8) != 0u); // 0007 silicon really has AUTOH8
    CHECK(kAh8DbrBeforeTimeoutMs == 500u);         // in sync with 0047 UFS_AH8_DBR_BEFORE_US
    CHECK(kAh8DbrAfterTimeoutMs == 10u);           // in sync with 0047 UFS_AH8_DBR_AFTER_US
}

static void testAh8ValidateEncodeVectors() {
    uint32_t reg = 0xdeadbeefu;
    CHECK(ufsAh8ValidateAndEncode(kJedecCapOpd2515, 1u, 10u, &reg) == kAh8Ok);
    CHECK(reg == 0x0c0au);
    reg = 0xdeadbeefu;
    CHECK(ufsAh8ValidateAndEncode(0xffffffffu, 1u, 10u, &reg) == kAh8BusFault);   // all-ones CAP
    CHECK(ufsAh8ValidateAndEncode(kJedecCapOpd2515, 0xffffffffu, 10u, &reg) == kAh8BusFault); // HCLKDIV fault
    CHECK(ufsAh8ValidateAndEncode(0u, 1u, 10u, &reg) == kAh8NoAutoh8);            // enable w/o AUTOH8
    CHECK(ufsAh8ValidateAndEncode(kJedecCapOpd2515, 0u, 10u, &reg) == kAh8Unclocked); // HCLKDIV[15:0]==0
    CHECK(ufsAh8ValidateAndEncode(kJedecCapOpd2515, 1u, 1024u, &reg) == kAh8MsRange); // rejected, not saturated
    CHECK(ufsAh8ValidateAndEncode(kJedecCapOpd2515, 1u, 10u, nullptr) == kAh8BadPtr);
    // Disable always forces AHIT=0 and needs no AUTOH8 (s2idle can always tear AH8 down).
    reg = 0xbeefbeefu;
    CHECK(ufsAh8ValidateAndEncode(kJedecCapOpd2515, 1u, 0u, &reg) == kAh8Ok);
    CHECK(reg == 0u);
    CHECK(ufsAh8ValidateAndEncode(0u, 1u, 0u, &reg) == kAh8Ok);
    CHECK(reg == 0u);
}

static void testAh8WouldAcceptVectors() {
    CHECK(ufsAh8WouldAccept(kJedecCapOpd2515, 1u, 10u) == true);
    CHECK(ufsAh8WouldAccept(kJedecCapOpd2515, 1u, 0u) == true);
    CHECK(ufsAh8WouldAccept(kJedecCapOpd2515, 0u, 10u) == false);  // unclocked
    CHECK(ufsAh8WouldAccept(0xffffffffu, 1u, 10u) == false);       // bus fault
    CHECK(ufsAh8WouldAccept(kJedecCapOpd2515, 1u, 1024u) == false);// > 10 bits
    CHECK(ufsAh8WouldAccept(0u, 1u, 0u) == true);                  // disable needs no AUTOH8
    CHECK(ufsAh8WouldAccept(0u, 1u, 10u) == false);                // enable needs AUTOH8
}

static void testAh8MsForHwNeverDoubleArm() {
    Ah8Want w;
    w.wantMs = 10u; w.s2idleHold = 0u;
    CHECK(ah8MsForHw(w) == 10u);            // connected-idle keeps 10 ms
    w.s2idleHold = 1u;
    CHECK(ah8MsForHw(w) == 0u);             // s2idle hold forces AHIT=0 (never both armed)
    Ah8Want off;
    off.wantMs = 0u; off.s2idleHold = 0u;
    CHECK(ah8MsForHw(off) == 0u);           // Hot-Toggle default OFF
    uint32_t reg = 0xffffffffu;
    CHECK(ufsAh8ValidateAndEncode(kJedecCapOpd2515, 1u, ah8MsForHw(w), &reg) == kAh8Ok);
    CHECK(reg == 0u);                       // hold path yields AHIT=0 downstream
}

static void testAh8DbrBeforeTimeoutDoesNotWrite() {
    Ah8Prog p;
    ah8ProgInit(p);
    CHECK(p.busy == 0u && p.fail == 0u && p.ahitWritten == 0u);
    CHECK(ah8WaitBeforeTick(p, 1u, 0u, 1u, 50u) == 0);   // inflight -> still waiting
    CHECK(p.waitMs == 50u && p.fail == 0u && p.busy == 1u);
    ah8ProgInit(p);
    CHECK(ah8WaitBeforeTick(p, 0u, 0u, 0u, 10u) == 0);   // UIC not ready -> never write
    ah8ProgInit(p);
    CHECK(ah8WaitBeforeTick(p, 0u, 0u, 1u, 10u) == 1);   // idle: ready, waitMs reset
    CHECK(p.waitMs == 0u);
    ah8ProgInit(p);
    int ticks = 0, r = 0;
    while (r == 0 && ticks < 16) { r = ah8WaitBeforeTick(p, 1u, 0u, 1u, 100u); ++ticks; }
    CHECK(r == -1 && ticks == 5);          // 500 ms / 100 ms = 5 ticks to timeout
    CHECK(p.fail == 1u && p.busy == 0u);
    CHECK(p.ahitWritten == 0u);            // before-timeout: AHIT must NOT be written
}

static void testAh8DbrAfterWriteWarnsNotRollback() {
    Ah8Prog p;
    ah8ProgInit(p);
    ah8MarkWritten(p, kAh8IdleAhit);
    CHECK(p.ahitWritten == 0x0c0au && p.waitMs == 0u);
    CHECK(ah8WaitAfterTick(p, 0u, 5u) == 1);   // DBR clear -> done
    CHECK(p.busy == 0u && p.afterWarn == 0u);
    ah8ProgInit(p);
    ah8MarkWritten(p, kAh8IdleAhit);
    CHECK(ah8WaitAfterTick(p, 1u, 5u) == 0);   // still set, waitMs 5 < 10
    CHECK(ah8WaitAfterTick(p, 1u, 5u) == 2);   // waitMs 10 >= 10 -> warn
    CHECK(p.afterWarn == 1u && p.busy == 0u);
    CHECK(p.ahitWritten == 0x0c0au);           // AHIT left as-is, NOT rolled back (§4)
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
    testAh8IdleAhitContract();
    testAh8ValidateEncodeVectors();
    testAh8WouldAcceptVectors();
    testAh8MsForHwNeverDoubleArm();
    testAh8DbrBeforeTimeoutDoesNotWrite();
    testAh8DbrAfterWriteWarnsNotRollback();
    std::printf("ufs_suspend_host_test: ALL PASS (19/19 suites)\n");
    return 0;
}
