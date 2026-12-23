// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests for USB-net / USB-console / AWDL s2idle park (Opd2515NetProto.h).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "Opd2515NetProto.h"
#include "Opd2515PowerContract.h"
#include "Opd2515SuspendProto.h"

using namespace opd2515_net_sus;

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        std::exit(1); \
    } \
} while (0)

static void testNetPriorityBand() {
    CHECK(kOpdPrioNet == 40u);
    CHECK(kOpdPrioDisplay < kOpdPrioNet);
    CHECK(kOpdPrioNet < kOpdPrioStorage);
    CHECK(kOpdPrioAudio < kOpdPrioNet);
}

static void testUsbNetPrepareRefusesInflight() {
    Machine m;
    init(m, kUsbNet);
    CHECK(prepare(m) == 0);
    m.inflightTx = 1u;
    CHECK(prepare(m) < 0);
    m.inflightTx = 0u;
    m.inflightRx = 2u;
    CHECK(prepare(m) < 0);
}

static void testUsbNetParkAndResume() {
    Machine m;
    init(m, kUsbNet);
    CHECK(beginOff(m) == 1);
    CHECK(m.gated == 1u && m.state == kDraining);
    CHECK(drainTick(m, 1u, 10u) == 0);
    CHECK(drainTick(m, 0u, 1u) == 1);
    CHECK(markGated(m) == 1);
    CHECK(m.state == kGated);
    CHECK(beginOff(m) == 0); // idempotent
    CHECK(beginOn(m) == 1);
    finishOn(m);
    CHECK(m.gated == 0u && m.state == kRunning);
    CHECK(beginOn(m) == 0); // idempotent on
}

static void testUsbNetDrainTimeout() {
    Machine m;
    init(m, kUsbNet);
    CHECK(beginOff(m) == 1);
    CHECK(drainTick(m, 1u, 199u) == 0);
    CHECK(drainTick(m, 1u, 1u) < 0);
    CHECK(m.fail == 1u && m.state == kDraining);
    CHECK(markGated(m) < 0);
    CHECK(beginOn(m) == 1);
    finishOn(m);
    CHECK(m.gated == 0u);
}

static void testConsolePauseVsDebug() {
    Machine m;
    init(m, kUsbCon);
    CHECK(conSleepSliceMs(m) == kConBrightMs);
    CHECK(beginOff(m) == 1);
    CHECK(m.conPollMs == 0u); // default pause
    CHECK(conSleepSliceMs(m) == kConPauseSliceMs);
    CHECK(drainTick(m, 0u, 0u) == 1);
    CHECK(markGated(m) == 1);
    CHECK(beginOn(m) == 1);
    finishOn(m);
    CHECK(m.conPollMs == kConBrightMs);

    init(m, kUsbCon);
    m.conKeepPoll = 1u;
    CHECK(beginOff(m) == 1);
    CHECK(m.conPollMs == kConDebugMs);
    CHECK(conSleepSliceMs(m) == kConDebugMs);
}

static void testAwdlIdempotentAfterIopm() {
    Machine m;
    init(m, kAwdl);
    m.awdlSleeping = 1u; // IOPM WillSleep already ran handle_sleep
    CHECK(beginOff(m) == 0); // nop, no second quiesce
    CHECK(m.gated == 1u && m.state == kGated);
    CHECK(m.awdlDidQuiesce == 0u);
    CHECK(beginOn(m) == 1);
    finishOn(m);
    CHECK(m.awdlSleeping == 0u);

    init(m, kAwdl);
    CHECK(beginOff(m) == 1); // contract first
    CHECK(drainTick(m, 0u, 0u) == 1);
    CHECK(markGated(m) == 1);
    CHECK(m.awdlSleeping == 1u && m.awdlDidQuiesce == 1u);
    CHECK(beginOff(m) == 0); // second off nops
}

static int stubOp(void *) { return 0; }

static void testSequencerOffOrderWithNet() {
    using namespace opd2515_suspend;
    Sequencer s;
    seqInit(s, nullptr, nullptr, 200u);
    Opd2515PowerDriver gpu = {}; gpu.name = "gpu"; gpu.priority = kOpdPrioLeaf;
    gpu.prepare = stubOp; gpu.off = stubOp; gpu.on = stubOp;
    Opd2515PowerDriver net = {}; net.name = "usbnet"; net.priority = kOpdPrioNet;
    net.prepare = stubOp; net.off = stubOp; net.on = stubOp;
    Opd2515PowerDriver con = {}; con.name = "usbcon"; con.priority = kOpdPrioNet;
    con.prepare = stubOp; con.off = stubOp; con.on = stubOp;
    Opd2515PowerDriver ufs = {}; ufs.name = "ufs"; ufs.priority = kOpdPrioStorage;
    ufs.prepare = stubOp; ufs.off = stubOp; ufs.on = stubOp;
    CHECK(seqRegister(s, gpu) == 0);
    CHECK(seqRegister(s, ufs) == 0);
    CHECK(seqRegister(s, net) == 0);
    CHECK(seqRegister(s, con) == 0);
    CHECK(std::strcmp(seqOffSlotC(s, 0).name, "gpu") == 0);
    CHECK(std::strcmp(seqOffSlotC(s, 1).name, "usbnet") == 0 ||
          std::strcmp(seqOffSlotC(s, 1).name, "usbcon") == 0);
    CHECK(std::strcmp(seqOffSlotC(s, 3).name, "ufs") == 0);
}

int main() {
    testNetPriorityBand();
    testUsbNetPrepareRefusesInflight();
    testUsbNetParkAndResume();
    testUsbNetDrainTimeout();
    testConsolePauseVsDebug();
    testAwdlIdempotentAfterIopm();
    testSequencerOffOrderWithNet();
    std::printf("net_suspend_host_test: ALL PASS (7/7 suites)\n");
    return 0;
}
