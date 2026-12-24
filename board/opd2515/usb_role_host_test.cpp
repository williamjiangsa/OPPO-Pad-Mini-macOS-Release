// SPDX-License-Identifier: BSD-2-Clause-Patent
// 3C / 8e85e37b HostGate same-connection data-role resume (board/, not tests/).
// Compile (also Gate C):
//   clang++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined \
//     -I board/opd2515/package -o /tmp/usb_role_host_test \
//     board/opd2515/usb_role_host_test.cpp
#include "Opd2515UsbProto.h"

#include <cstdio>

using namespace opd2515_usb;

static int gFail;

static void expect(bool ok, const char *msg)
{
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        gFail++;
    }
}

static void testLeaveBars()
{
    expect(!hostLeaveBars(kHostLeaveUnplug) && !hostLeaveBars(kHostLeaveRole),
           "unplug and role do not bar (8e85e37b loanEndBars)");
    expect(hostLeaveBars(kHostLeaveFail), "failure bars the connection");
    expect(hostLeaveKind(true, true) == kHostLeaveRole, "still connected → role");
    expect(hostLeaveKind(false, true) == kHostLeaveUnplug, "gone → unplug");
    expect(hostLeaveKind(true, false) == kHostLeaveNone, "not leaving");
    expect(parseHostRoleResumeWrite(0) == 0u && parseHostRoleResumeWrite(1) == 1u, "0/1");
    expect(parseHostRoleResumeWrite(2) == 0xffu && parseHostRoleResumeWrite(-1) == 0xffu, "bad write");
    expect(kHostRoleResumeDefaultOn == 1u, "correctness default ON");
}

static void testSameConnectionUfpDfpUfp()
{
    HostGate g = {};
    expect(hostGateStep(&g, true, true, 1u, false, 1000u, 1000u) == 0, "debounce start");
    expect(hostGateStep(&g, true, true, 1u, false, 1999u, 1000u) == 0, "debounce hold");
    expect(hostGateStep(&g, true, true, 1u, false, 2000u, 1000u) == 1, "enter host");

    // Partner swaps to DFP on the same generation.
    expect(hostGateStep(&g, false, true, 1u, true, 3000u, 1000u) == -1, "DFP → leave");
    hostGateApplyLeave(&g, 1u, kHostLeaveRole, 1u);
    expect(g.lastLeave == kHostLeaveRole && g.failedGenPlus1 == 0u,
           "role leave does not latch failedGen");

    expect(hostGateStep(&g, true, true, 1u, false, 3000u, 1000u) == 0,
           "UFP again: debounce (same connection)");
    expect(hostGateStep(&g, true, true, 1u, false, 4000u, 1000u) == 1,
           "after debounce: re-enter host");
}

static void testFailStillBarsUntilUnplug()
{
    HostGate g = {};
    expect(hostGateStep(&g, true, true, 1u, false, 1000u, 1000u) == 0, "debounce");
    expect(hostGateStep(&g, true, true, 1u, false, 2000u, 1000u) == 1, "enter");
    hostGateMarkFailed(&g, 1u);
    expect(g.lastLeave == kHostLeaveFail, "xhci fail classified");
    expect(hostGateStep(&g, true, true, 1u, false, 5000u, 1000u) == 0,
           "startup failure bars until unplug");
    expect(hostGateStep(&g, false, false, 2u, false, 5100u, 1000u) == 0, "unplug");
    expect(g.failedGenPlus1 == 0u, "unplug clears the bar");
    expect(hostGateStep(&g, true, true, 2u, false, 5100u, 1000u) == 0, "next plug debounce");
    expect(hostGateStep(&g, true, true, 2u, false, 6100u, 1000u) == 1, "next plug enters");
}

static void testEscapeBarsRole()
{
    HostGate g = {};
    expect(hostGateStep(&g, true, true, 1u, false, 0u, 1000u) == 0, "deb");
    expect(hostGateStep(&g, true, true, 1u, false, 1000u, 1000u) == 1, "enter");
    expect(hostGateStep(&g, false, true, 1u, true, 2000u, 1000u) == -1, "role leave");
    hostGateApplyLeave(&g, 1u, kHostLeaveRole, 0u);
    expect(g.failedGenPlus1 == 2u && g.lastLeave == kHostLeaveRole,
           "escape 0 restores OnePlus bar-on-role");
    expect(hostGateStep(&g, true, true, 1u, false, 4000u, 1000u) == 0,
           "same connection stays barred");
}

static void testUsbconResumeGate()
{
    expect(!hostRoleMayEnter(1u, 0u), "s2idle: do not enter host");
    expect(hostRoleMayEnter(1u, 1u), "after usbcon resume: may enter");
    expect(hostRoleMayEnter(0u, 0u), "escape: no extra usbcon-ready gate");
    expect(hostRoleUsbconReadyFromS2idle(1) == 0u, "conOff → not ready");
    expect(hostRoleUsbconReadyFromS2idle(0) == 1u, "conOn → ready (after usbcon resume)");

    // Existing HostGate interlocks must not regress.
    expect(!hostGateOpen(true, true, kPartnerDfp, false, true), "DFP never opens");
    expect(autoPoweredDockHostOpen(true, true, true, kPartnerUfp, false, false, false),
           "self-powered UFP dock still auto-opens");
}

int main()
{
    testLeaveBars();
    testSameConnectionUfpDfpUfp();
    testFailStillBarsUntilUnplug();
    testEscapeBarsRole();
    testUsbconResumeGate();
    if (gFail) {
        std::fprintf(stderr, "FAIL: usb_role_host_test (%d)\n", gFail);
        return 1;
    }
    std::printf("PASS: usb_role_host_test (8e85e37b UFP-DFP-UFP + fail bar + usbcon-resume gate)\n");
    return 0;
}
