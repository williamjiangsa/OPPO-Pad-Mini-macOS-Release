// SPDX-License-Identifier: BSD-2-Clause-Patent
// GPU-03 host vectors (board/, not tests/: worker C occupies that tree).
// Not registered in scripts/preflight_audit.py this ticket.
// Compile:
//   clang++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined \
//     -I board/opd2515/package -o /tmp/agx_exit_reclaim_host_test \
//     board/opd2515/agx_exit_reclaim_host_test.cpp
#include "Opd2515AgxExitReclaimProto.h"

#include <cstdio>
#include <cstdlib>

using namespace opd2515_agx_exit;

static int gFail;

static void expect(bool ok, const char *msg)
{
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        gFail++;
    }
}

int main()
{
    expect(kExitReclaimDefaultOn == 1u, "default ON (correctness, not Hot-Toggle)");
    expect(parseExitReclaimWrite(0) == 0u, "escape 0");
    expect(parseExitReclaimWrite(1) == 1u, "on 1");
    expect(parseExitReclaimWrite(2) == 0xffu, "bad write");
    expect(parseExitReclaimWrite(-1) == 0xffu, "neg write");

    expect(exitAction(1u, 0u, 1u, 1u) == kExitReleaseIdle, "idle close → release");
    expect(mayReleaseNow(kExitReleaseIdle) == 1u, "idle may release");
    expect(exitAction(1u, 0u, 0u, 1u) == kExitDeferPending, "pending close + reclaim → defer");
    expect(mayReleaseNow(kExitDeferPending) == 0u, "defer does not release now");
    expect(exitAction(0u, 0u, 0u, 1u) == kExitLeakLegacy, "pending close + escape → leak");
    expect(exitAction(0u, 1u, 0u, 0u) == kExitKeepMapped, "stop + recovery hang → keep");
    expect(exitAction(0u, 0u, 0u, 0u) == kExitLeakLegacy, "stop + no recovery → leak");
    expect(exitAction(1u, 1u, 0u, 1u) == kExitDeferPending, "close + reclaim wins over keep");

    expect(!mayReleaseBo(1u, 0u, 1u), "GPU-06 in-use");
    expect(mayReleaseBo(1u, 1u, 0u), "GPU-06 idle");
    expect(jobKeptMapped(1u, 0u) && !jobKeptMapped(1u, 1u), "GPU-06 keep");

    // T7.1: idle close → own 0, leak 0
    T71Snap s{ 16ull << 20, 0, 0, 0, 0 };
    applyExit(s, kExitReleaseIdle, 16ull << 20, 8u);
    expect(s.own == 0 && s.leak == 0 && s.deferred == 0, "idle own/leak zero");
    expect(t71ExitClean(s) == 1u, "idle clean");

    // T7.1: pending + reclaim → defer, leak stays 0; fence done → deferred 0
    s = { 32ull << 20, 0, 0, 0, 0 };
    applyExit(s, kExitDeferPending, 32ull << 20, 4u);
    expect(s.own == 0 && s.leak == 0 && s.deferred == (32ull << 20) && s.defBos == 4u,
           "defer: own 0 leak 0 pend");
    expect(t71ExitClean(s) == 0u, "defer not yet clean");
    applyDeferDone(s, 32ull << 20, 4u);
    expect(t71ExitClean(s) == 1u, "defer done → T7.1 zero");

    // T7.1: escape hatch matches historical leak
    s = { 8ull << 20, 0, 0, 0, 0 };
    applyExit(s, kExitLeakLegacy, 8ull << 20, 2u);
    expect(s.own == 0 && s.leak == (8ull << 20) && s.leakBos == 2u, "legacy leak");
    expect(t71ExitClean(s) == 0u, "legacy not clean");

    // KeepMapped does not steal own from a live connection
    s = { 4ull << 20, 0, 0, 0, 0 };
    applyExit(s, kExitKeepMapped, 4ull << 20, 1u);
    expect(s.own == (4ull << 20) && s.leak == 0, "keep mapped own stays");

    if (gFail) {
        std::fprintf(stderr, "FAIL: agx_exit_reclaim_host_test (%d)\n", gFail);
        return 1;
    }
    std::printf("PASS: agx_exit_reclaim_host_test (default ON, defer vs leak, T7.1 zero, GPU-06 no in-use)\n");
    return 0;
}
