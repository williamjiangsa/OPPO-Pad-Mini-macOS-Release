// SPDX-License-Identifier: BSD-2-Clause-Patent
// Real-source host tests for OPD2515 s2idle sequencer (Opd2515SuspendProto.h).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "Opd2515SuspendProto.h"
#include "Opd2515DisplayProto.h"

using namespace opd2515_suspend;

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        std::exit(1); \
    } \
} while (0)

struct FakeClock { uint64_t ms; };

static uint64_t clkNow(void *c) {
    return static_cast<FakeClock *>(c)->ms;
}

struct Mock {
    const char *name;
    int prepareRc, offRc, onRc;
    uint32_t prepareCost, offCost, onCost;
    uint32_t prepareN, offN, onN;
    uint8_t power; // kOpdPowerOn / kOpdPowerOff
    FakeClock *clk;
    Sequencer *seq;
    bool cancelOnPrepare;
    char log[12][24];
    uint32_t logN;
};

static Mock *gLogSink = nullptr;

static void slog(Mock *m, const char *op) {
    if (!gLogSink || gLogSink->logN >= 12u) return;
    std::snprintf(gLogSink->log[gLogSink->logN], 24, "%s.%s", m->name, op);
    gLogSink->logN++;
}

static int mPrepare(void *ctx) {
    Mock *m = static_cast<Mock *>(ctx);
    m->prepareN++;
    if (m->clk) m->clk->ms += m->prepareCost;
    slog(m, "prepare");
    if (m->cancelOnPrepare && m->seq) seqRequestCancel(*m->seq);
    return m->prepareRc;
}

static int mOff(void *ctx) {
    Mock *m = static_cast<Mock *>(ctx);
    m->offN++;
    if (m->clk) m->clk->ms += m->offCost;
    m->power = kOpdPowerOff;
    slog(m, "off");
    return m->offRc;
}

static int mOn(void *ctx) {
    Mock *m = static_cast<Mock *>(ctx);
    m->onN++;
    if (m->clk) m->clk->ms += m->onCost;
    m->power = kOpdPowerOn;
    slog(m, "on");
    return m->onRc;
}

static int platformOk(void *ctx) {
    uint32_t *n = static_cast<uint32_t *>(ctx);
    if (n) (*n)++;
    return 0;
}

static int platformFail(void *) { return -1; }

static Opd2515PowerDriver mkDrv(Mock &m, uint8_t prio, uint8_t canCancel = 1u) {
    Opd2515PowerDriver d = {};
    d.name = m.name;
    d.priority = prio;
    d.canCancel = canCancel;
    d.prepare = mPrepare;
    d.off = mOff;
    d.on = mOn;
    d.ctx = &m;
    return d;
}

static void resetMock(Mock &m, const char *name, FakeClock *clk) {
    std::memset(&m, 0, sizeof(m));
    m.name = name;
    m.power = kOpdPowerOn;
    m.clk = clk;
}

static void testFullOffOn() {
    FakeClock clk = { 0 };
    Sequencer s;
    seqInit(s, clkNow, &clk, 200u);
    uint32_t plat = 0;
    s.enterPlatformSleep = platformOk;
    s.plat = &plat;

    Mock gpu, dpu, ufs, sink;
    std::memset(&sink, 0, sizeof(sink));
    gLogSink = &sink;
    resetMock(gpu, "gpu", &clk);
    resetMock(dpu, "dpu", &clk);
    resetMock(ufs, "ufs", &clk);

    // Register out of order: UFS 50, GPU 10, DPU 20 → off gpu, dpu, ufs.
    CHECK(seqRegister(s, mkDrv(ufs, kOpdPrioStorage)) == 0);
    CHECK(seqRegister(s, mkDrv(gpu, kOpdPrioLeaf)) == 0);
    CHECK(seqRegister(s, mkDrv(dpu, kOpdPrioDisplay)) == 0);
    CHECK(s.n == 3u);
    CHECK(std::strcmp(seqOffSlotC(s, 0).name, "gpu") == 0);
    CHECK(std::strcmp(seqOffSlotC(s, 1).name, "dpu") == 0);
    CHECK(std::strcmp(seqOffSlotC(s, 2).name, "ufs") == 0);

    CHECK(seqRun(s, false) == 0);
    CHECK(s.state == kAwake);
    CHECK(s.endReason == 0u);
    CHECK(plat == 1u);
    CHECK(gpu.offN == 1u && dpu.offN == 1u && ufs.offN == 1u);
    CHECK(gpu.onN == 1u && dpu.onN == 1u && ufs.onN == 1u);
    CHECK(gpu.power == kOpdPowerOn && dpu.power == kOpdPowerOn && ufs.power == kOpdPowerOn);
    CHECK(s.offed == 3u && s.prepared == 3u);
    CHECK(sink.logN == 9u); // 3 prep + 3 off + 3 on
    CHECK(std::strcmp(sink.log[0], "gpu.prepare") == 0);
    CHECK(std::strcmp(sink.log[2], "ufs.prepare") == 0);
    CHECK(std::strcmp(sink.log[3], "gpu.off") == 0);
    CHECK(std::strcmp(sink.log[5], "ufs.off") == 0);
    CHECK(std::strcmp(sink.log[6], "ufs.on") == 0); // reverse
    CHECK(std::strcmp(sink.log[8], "gpu.on") == 0);
    gLogSink = nullptr;
}

static void testPrepareFailRollback() {
    FakeClock clk = { 0 };
    Sequencer s;
    seqInit(s, clkNow, &clk, 200u);
    uint32_t plat = 0;
    s.enterPlatformSleep = platformOk;
    s.plat = &plat;

    Mock a, b, c;
    resetMock(a, "a", &clk);
    resetMock(b, "b", &clk);
    resetMock(c, "c", &clk);
    b.prepareRc = -7;
    CHECK(seqRegister(s, mkDrv(a, 10)) == 0);
    CHECK(seqRegister(s, mkDrv(b, 20)) == 0);
    CHECK(seqRegister(s, mkDrv(c, 30)) == 0);

    CHECK(seqRun(s, false) < 0);
    CHECK(s.state == kAwake);
    CHECK(s.endReason == 2u);
    CHECK(a.prepareN == 1u && b.prepareN == 1u && c.prepareN == 0u);
    CHECK(a.offN == 0u && b.offN == 0u && c.offN == 0u);
    CHECK(plat == 0u);
    CHECK(a.onN == 1u && b.onN == 0u); // only A prepared
    CHECK(a.power == kOpdPowerOn);
    CHECK(s.lastFail.phase == kOpdSusPhasePrepare);
    CHECK(s.lastFail.code == kOpdSusFailPrepare);
    CHECK(std::strcmp(s.lastFail.name, "b") == 0);
    CHECK(s.failCount == 1u);
    CHECK(s.failLogN == 1u);
}

static void testCancelRaceDuringPrepare() {
    FakeClock clk = { 0 };
    Sequencer s;
    seqInit(s, clkNow, &clk, 200u);

    Mock a, b, c;
    resetMock(a, "a", &clk);
    resetMock(b, "b", &clk);
    resetMock(c, "c", &clk);
    a.seq = &s;
    a.cancelOnPrepare = true; // wake arrives at end of A's prepare
    CHECK(seqRegister(s, mkDrv(a, 10)) == 0);
    CHECK(seqRegister(s, mkDrv(b, 20)) == 0);
    CHECK(seqRegister(s, mkDrv(c, 30)) == 0);

    CHECK(seqRun(s, false) == 0); // expected cancel is not a hard fail
    CHECK(s.state == kAwake);
    CHECK(s.endReason == 1u);
    CHECK(a.prepareN == 1u && b.prepareN == 0u && c.prepareN == 0u);
    CHECK(a.offN == 0u && b.offN == 0u);
    CHECK(a.onN == 1u && b.onN == 0u);
    CHECK(a.power == kOpdPowerOn);
}

static void testDryRunNeverOffs() {
    FakeClock clk = { 0 };
    Sequencer s;
    seqInit(s, clkNow, &clk, 200u);
    uint32_t plat = 0;
    s.enterPlatformSleep = platformOk;
    s.plat = &plat;

    Mock a, b;
    resetMock(a, "a", &clk);
    resetMock(b, "b", &clk);
    CHECK(seqRegister(s, mkDrv(a, 10)) == 0);
    CHECK(seqRegister(s, mkDrv(b, 20)) == 0);
    CHECK(seqRun(s, true) == 0);
    CHECK(s.state == kAwake);
    CHECK(s.endReason == 1u);
    CHECK(a.prepareN == 1u && b.prepareN == 1u);
    CHECK(a.offN == 0u && b.offN == 0u);
    CHECK(plat == 0u);
    CHECK(a.onN == 1u && b.onN == 1u); // rollback on() reverse: b then a
    CHECK(s.offed == 0u);
}

static void testTimeoutAccounting() {
    FakeClock clk = { 0 };
    Sequencer s;
    seqInit(s, clkNow, &clk, 10u); // 10 ms budget

    Mock a, b;
    resetMock(a, "slow", &clk);
    resetMock(b, "fast", &clk);
    a.prepareCost = 50u; // exceeds 10 ms, but prepareRc=0 → still rollback
    CHECK(seqRegister(s, mkDrv(a, 10)) == 0);
    CHECK(seqRegister(s, mkDrv(b, 20)) == 0);

    CHECK(seqRun(s, false) < 0);
    CHECK(s.state == kAwake);
    CHECK(s.lastFail.code == kOpdSusFailTimeout);
    CHECK(s.lastFail.phase == kOpdSusPhasePrepare);
    CHECK(std::strcmp(s.lastFail.name, "slow") == 0);
    CHECK(s.lastFail.elapsedMs >= 50u);
    CHECK(a.prepareN == 1u && b.prepareN == 0u);
    CHECK(a.onN == 1u); // executed prepare is rolled back
    CHECK(a.offN == 0u);
    CHECK(s.failCount == 1u);
}

static void testBusyAndDupAndPlatformFail() {
    FakeClock clk = { 0 };
    Sequencer s;
    seqInit(s, clkNow, &clk, 200u);
    Mock a;
    resetMock(a, "a", &clk);
    CHECK(seqRegister(s, mkDrv(a, 10)) == 0);
    CHECK(seqRegister(s, mkDrv(a, 10)) < 0); // duplicate name
    CHECK(seqBegin(s, false) == 0);
    Mock b;
    resetMock(b, "b", &clk);
    CHECK(seqRegister(s, mkDrv(b, 20)) < 0); // not Awake
    // abandon in-flight begin by pumping to awake via cancel
    seqRequestCancel(s);
    while (s.state != kAwake) (void)seqStep(s);

    s.enterPlatformSleep = platformFail;
    CHECK(seqRun(s, false) < 0);
    CHECK(s.state == kAwake);
    CHECK(s.lastFail.phase == kOpdSusPhasePlatform);
    CHECK(a.onN >= 1u);
    CHECK(a.power == kOpdPowerOn);
}

static void testSingleStepObservesSuspended() {
    FakeClock clk = { 0 };
    Sequencer s;
    seqInit(s, clkNow, &clk, 200u);
    uint32_t plat = 0;
    s.enterPlatformSleep = platformOk;
    s.plat = &plat;
    Mock a;
    resetMock(a, "a", &clk);
    CHECK(seqRegister(s, mkDrv(a, 10)) == 0);
    CHECK(seqBegin(s, false) == 0);
    CHECK(seqStep(s) == 0); // prepare
    CHECK(s.state == kPreparing && s.prepared == 1u);
    CHECK(seqStep(s) == 0); // off
    CHECK(s.state == kPreparing && s.offed == 1u);
    CHECK(seqStep(s) == 0); // → Suspended
    CHECK(s.state == kSuspended);
    CHECK(seqStep(s) == 0); // platform → Resuming
    CHECK(plat == 1u);
    CHECK(s.state == kResuming);
    CHECK(seqStep(s) == 0); // on
    CHECK(s.state == kAwake);
}

static void testFakeSleepSkipPlatform() {
    CHECK(seqComputeSkipPlatform(0u, 0u) == 1u);
    CHECK(seqComputeSkipPlatform(0u, 1u) == 1u);
    CHECK(seqComputeSkipPlatform(3u, 0u) == 1u);
    CHECK(seqComputeSkipPlatform(3u, 1u) == 0u);

    FakeClock clk = { 0 };
    Sequencer s;
    seqInit(s, clkNow, &clk, 200u);
    uint32_t plat = 0;
    s.enterPlatformSleep = platformOk;
    s.plat = &plat;
    s.skipPlatform = seqComputeSkipPlatform(2u, 0u); // stub

    Mock gpu, ufs, sink;
    std::memset(&sink, 0, sizeof(sink));
    gLogSink = &sink;
    resetMock(gpu, "gpu", &clk);
    resetMock(ufs, "ufs", &clk);
    CHECK(seqRegister(s, mkDrv(gpu, kOpdPrioLeaf)) == 0);
    CHECK(seqRegister(s, mkDrv(ufs, kOpdPrioStorage)) == 0);

    CHECK(seqRun(s, false) == 0);
    CHECK(s.state == kAwake);
    CHECK(s.endReason == 3u); // fake
    CHECK(std::strcmp(seqEndName(s.endReason), "fake") == 0);
    CHECK(plat == 0u); // enterPlatformSleep must not run
    CHECK(gpu.offN == 1u && ufs.offN == 1u);
    CHECK(gpu.onN == 1u && ufs.onN == 1u);
    CHECK(gpu.power == kOpdPowerOn && ufs.power == kOpdPowerOn);
    CHECK(sink.logN == 6u); // 2 prep + 2 off + 2 on, no platform
    CHECK(std::strcmp(sink.log[0], "gpu.prepare") == 0);
    CHECK(std::strcmp(sink.log[2], "gpu.off") == 0);
    CHECK(std::strcmp(sink.log[4], "ufs.on") == 0);
    CHECK(std::strcmp(sink.log[5], "gpu.on") == 0);
    gLogSink = nullptr;
}

static void testFakeSleepZeroDriversAndStepSkip() {
    FakeClock clk = { 0 };
    Sequencer s;
    seqInit(s, clkNow, &clk, 200u);
    uint32_t plat = 0;
    s.enterPlatformSleep = platformOk;
    s.plat = &plat;
    s.skipPlatform = seqComputeSkipPlatform(0u, 0u);

    CHECK(seqRun(s, false) == 0);
    CHECK(s.state == kAwake);
    CHECK(s.n == 0u);
    CHECK(s.endReason == 3u);
    CHECK(plat == 0u);
    CHECK(s.prepared == 0u && s.offed == 0u && s.resumed == 0u);

    // Step-level: last off → Resuming, never Suspended, platform untouched.
    Sequencer t;
    seqInit(t, clkNow, &clk, 200u);
    uint32_t plat2 = 0;
    t.enterPlatformSleep = platformOk;
    t.plat = &plat2;
    t.skipPlatform = 1u;
    Mock a;
    resetMock(a, "a", &clk);
    CHECK(seqRegister(t, mkDrv(a, 10)) == 0);
    CHECK(seqBegin(t, false) == 0);
    CHECK(seqStep(t) == 0); // prepare
    CHECK(seqStep(t) == 0); // off
    CHECK(seqStep(t) == 0); // skip Suspended → Resuming
    CHECK(t.state == kResuming);
    CHECK(t.endReason == 3u);
    CHECK(plat2 == 0u);
    CHECK(seqStep(t) == 0); // on
    CHECK(t.state == kAwake);
    CHECK(a.power == kOpdPowerOn);
}

static void testGpuSnapRestoreNotBlindOn() {
    using namespace opd2515_gpu_sus;
    CHECK(prepare(10u, 10u, 0u) == 0);
    CHECK(prepare(11u, 10u, 0u) < 0); // in-flight fence
    CHECK(prepare(10u, 10u, 1u) < 0); // display watch in flight

    Snap s = { 1u, 0u, 0u, 0u, 0u };
    capture(s, 0u, 1u, 1u, 7u); // IFPC off, MINBW on, DCVS on, OPP 7
    CHECK(s.ifpcWant == 0u && s.minbwWant == 1u && s.dcvsWant == 1u && s.opp == 7u);
    CHECK(beginOff(s) == 1);
    CHECK(s.contract == 0u);
    CHECK(beginOff(s) == 0); // idempotent

    uint8_t ifpc = 1, minbw = 0, dcvs = 0;
    uint32_t opp = 1;
    CHECK(beginOn(s, ifpc, minbw, dcvs, opp) == 1);
    CHECK(ifpc == 0u && minbw == 1u && dcvs == 1u && opp == 7u); // not blindly enabled
    CHECK(s.contract == 1u);

    // on() without off() (cancel after prepare): no-op, wants unchanged
    uint8_t ifpc2 = 9, minbw2 = 9, dcvs2 = 9;
    uint32_t opp2 = 99;
    CHECK(beginOn(s, ifpc2, minbw2, dcvs2, opp2) == 0);
    CHECK(ifpc2 == 9 && minbw2 == 9 && dcvs2 == 9 && opp2 == 99);
}

static void testDispSnapKeepScreenOff() {
    using namespace opd2515_disp_sus;
    Snap s = { 1u, 0u, 0u, 55u };
    CHECK(beginOff(s, 1u, 1u, 40u) == kNop); // already DCS-asleep + ULPS
    CHECK(s.panelWasAsleep == 1u);
    CHECK(beginOn(s) == kNop); // must NOT wake a Buttons screen-off panel
    CHECK(s.contract == 1u);

    Snap t = { 1u, 0u, 0u, 55u };
    CHECK(beginOff(t, 1u, 0u, 40u) == kEnsureUlps); // deepen lanes only
    CHECK(beginOn(t) == kNop);

    Snap u = { 1u, 0u, 0u, 55u };
    CHECK(beginOff(u, 0u, 0u, 55u) == kSleepIn);
    CHECK(beginOn(u) == kWakeOut);
    CHECK(beginOn(u) == kNop); // on without a new off
    CHECK(beginOff(u, 0u, 0u, 55u) == kSleepIn);
    CHECK(beginOff(u, 0u, 0u, 55u) == kNop); // idempotent off
}

static void testNetPriorityBetweenDisplayAndStorage() {
    CHECK(kOpdPrioNet == 40u);
    CHECK(kOpdPrioDisplay < kOpdPrioNet);
    CHECK(kOpdPrioNet < kOpdPrioStorage);
}

int main() {
    testFullOffOn();
    testPrepareFailRollback();
    testCancelRaceDuringPrepare();
    testDryRunNeverOffs();
    testTimeoutAccounting();
    testBusyAndDupAndPlatformFail();
    testSingleStepObservesSuspended();
    testFakeSleepSkipPlatform();
    testFakeSleepZeroDriversAndStepSkip();
    testGpuSnapRestoreNotBlindOn();
    testDispSnapKeepScreenOff();
    testNetPriorityBetweenDisplayAndStorage();
    std::printf("suspend_host_test: ALL PASS (12/12 suites)\n");
    return 0;
}
