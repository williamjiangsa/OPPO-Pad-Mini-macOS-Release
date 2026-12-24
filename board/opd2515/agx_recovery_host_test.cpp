// SPDX-License-Identifier: BSD-2-Clause-Patent
// GPU-06 host vectors (not in tests/: worker C occupies that tree).
// Compile:
//   clang++ -std=c++17 -fsanitize=address,undefined -I board/opd2515/package \
//     -o /tmp/agx_recovery_host_test board/opd2515/agx_recovery_host_test.cpp
// Adapted from onepluspad hang-recovery.cpp (829 lines) *invariants*:
// culprit-only SMMU, hang replay of innocents, WindowServer not blamed if
// another job is inflight, watchdog 250/500, default OFF, no in-use release.
#include "Opd2515AgxRecoveryProto.h"

#include <cstdio>
#include <cstdlib>

using namespace opd2515_agx_rec;

static int gFail;

static void expect(bool ok, const char *msg)
{
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        gFail++;
    }
}

static int nop(void *) { return 0; }
static int failHook(void *) { return -1; }

int main()
{
    expect(kRecoveryDefaultOn == 0u, "default OFF");
    expect(kWdPeriodMs == 250u && kWdLimitMs == 500u, "linux hangcheck");
    expect(kStepCount == 11u, "11 steps");
    expect(parseFaultTestWrite(1) == kInjectWatchdog, "test 1");
    expect(parseFaultTestWrite(2) == kInjectHang, "test 2");
    expect(parseFaultTestWrite(0) == kInjectNone, "test 0");
    expect(parseFaultTestWrite(3) == kInjectNone, "test 3");
    expect(faultHoldPidOk(2) && !faultHoldPidOk(1) && !faultHoldPidOk(0), "hold pid");
    expect(isRenderServerName("WindowServer") && !isRenderServerName("Safari"), "WS name");

    Plan p{};
    planSmmu(p, 7u);
    expect(p.global == 0u && p.culpritConn == 7u && p.failed == 1u, "smmu one conn");

    Job jobs[3] = {};
    jobs[0] = {1u, 10u, 100, 1u, 1u}; // WS fence 1 inflight
    jobs[1] = {2u, 11u, 200, 1u, 0u}; // Safari
    jobs[2] = {3u, 10u, 100, 1u, 1u}; // WS later
    uint32_t failed = planHang(p, jobs, 3u, 0u, kCauseHang);
    expect(failed == 1u, "hang failed=1");
    expect(p.global == 1u, "hang global");
    expect(p.culpritConn == 11u && p.culpritFence == 2u, "WS not blamed when other inflight");
    expect(p.replayN == 2u, "two WS jobs replayed");
    expect(p.replayConn[0] == 10u && p.replayConn[1] == 10u, "replay WS");

    Job onlyWs[1] = {{4u, 10u, 100, 1u, 1u}};
    (void)planHang(p, onlyWs, 1u, 0u, kCauseHang);
    expect(p.culpritConn == 10u, "WS blamed only if alone");

    (void)planHang(p, jobs, 3u, 0u, kCauseGmu);
    expect(p.failed == 0u && p.replayN == 3u, "gmu: no client culprit, replay all");

    expect(jobKeptMapped(1u, 0u) && !jobKeptMapped(1u, 1u), "keep mapped hang+on");
    expect(!mayReleaseBo(1u, 0u, 1u), "never release in-use");
    expect(mayReleaseBo(1u, 1u, 0u), "idle may release");

    Wd wd{};
    expect(!wdTick(wd, 0, 0, 0, 0, 0), "idle no hang");
    expect(!wdTick(wd, 1000, 1, 5, 10, 1), "arm");
    expect(!wdTick(wd, 1000 + 1000000ull, 1, 5, 10, 1), "under 500ms");
    expect(wdTick(wd, 1000 + 500000000ull, 1, 5, 10, 1), "500ms hang");

    Machine m{};
    machineInit(m);
    expect(m.enabled == 0u && m.gate == kGateOpen, "init");
    HwOps ops{};
    ops.irqMask = nop; ops.snapshot = nop; ops.gbifHalt = nop; ops.gmuOff = nop;
    ops.fwReload = nop; ops.hwInit = nop; ops.resume = nop; ops.fenceWake = nop;
    ops.irqRestore = nop; ops.zapResident = 1u;
    expect(recoverHang(m, ops, kCauseHang) == -2, "disabled refuses recover");
    m.enabled = 1u;
    expect(recoverHang(m, ops, kCauseHang) == 0, "11-step ok");
    expect(m.gate == kGateOpen && m.recoveries == 1u && m.lost == 0u, "open after recover");
    expect(recoverHang(m, ops, kCauseSmmu) == 0 && m.smmuPunish == 1u, "smmu no global");
    expect(m.gate == kGateOpen, "smmu does not close gate");

    Machine m2{};
    machineInit(m2);
    m2.enabled = 1u;
    HwOps bad = ops;
    bad.gmuOff = failHook;
    expect(recoverHang(m2, bad, kCauseHang) < 0, "step fail loses");
    expect(m2.lost == 1u && m2.gate == kGateLost && m2.failures == 1u, "lost on step fail");
    expect(m2.recoveries == 0u, "no recovery count");

    if (gFail) {
        std::fprintf(stderr, "%d failed\n", gFail);
        return 1;
    }
    std::printf("agx_recovery_host_test: PASS\n");
    return 0;
}
