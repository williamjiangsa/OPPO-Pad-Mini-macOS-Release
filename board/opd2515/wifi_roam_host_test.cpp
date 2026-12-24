// SPDX-License-Identifier: BSD-2-Clause-Patent
// 3C / 8e42b0e6 join ranking + weak-signal refresh host vectors (board/, not tests/).
// Compile (also Gate C):
//   clang++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined \
//     -I board/opd2515/package -o /tmp/wifi_roam_host_test \
//     board/opd2515/wifi_roam_host_test.cpp
#include "Opd2515WifiScan.h"

#include <cstdio>
#include <cstring>

using opd2515_a80211::selectJoinBss;
using opd2515_wifi_roam::BeaconSignal;
using opd2515_wifi_roam::JoinRankConfig;
using opd2515_wifi_roam::kBgScanAfterOpenMs;
using opd2515_wifi_roam::kJoinRankLegacy;
using opd2515_wifi_roam::kJoinRankV0141;
using opd2515_wifi_roam::kJoinRankV0141Cfg;
using opd2515_wifi_roam::kRoamScan;
using opd2515_wifi_roam::kRoamScanIntervalMs;
using opd2515_wifi_roam::kRoamSkipBusy;
using opd2515_wifi_roam::kRoamSkipHold;
using opd2515_wifi_roam::kRoamSkipNoEdge;
using opd2515_wifi_roam::kRoamSkipNotUp;
using opd2515_wifi_roam::kRoamSkipRateLimit;
using opd2515_wifi_roam::kRoamSkipYoung;
using opd2515_wifi_roam::kRoamTriggerDbm;
using opd2515_wifi_roam::roamScanVerdict;

static int gFail;

static void expect(bool ok, const char *msg)
{
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        gFail++;
    }
}

static Opd2515WifiBss makeAp(const uint8_t *ssid, uint8_t ssidLen, const uint8_t *bssid,
                             uint16_t freq, int16_t rssi, uint64_t lastSeen)
{
    Opd2515WifiBss ap = {};
    std::memcpy(ap.ssid, ssid, ssidLen);
    ap.ssidLen = ssidLen;
    std::memcpy(ap.bssid, bssid, 6u);
    ap.freqMhz = freq;
    ap.rssiDbm = rssi;
    ap.lastSeenMs = lastSeen;
    return ap;
}

static int pick(const Opd2515WifiBss *aps, uint32_t n, const uint8_t *ssid, uint8_t slen,
                uint64_t now, uint32_t mode, JoinRankConfig cfg = kJoinRankV0141Cfg)
{
    return selectJoinBss(aps, n, ssid, slen, nullptr, now, mode, cfg);
}

static void testLegacyRegression()
{
    constexpr uint64_t now = 400000;
    const uint8_t ssid[] = {'a', 0, 'p'};
    const uint8_t tb[] = {0x02, 1, 2, 3, 4, 5};
    Opd2515WifiBss aps[2] = {};
    auto &b = aps[0];
    auto &a = aps[1];
    a = makeAp(ssid, sizeof(ssid), tb, 2417, -87, now - 100);
    b = a;
    b.bssid[5]++;
    b.freqMhz = 5240;
    b.rssiDbm = -82;
    b.lastSeenMs = now - 358000;
    expect(selectJoinBss(aps, 2, ssid, sizeof(ssid), nullptr, now) == 1,
           "legacy: 358s stale 5 GHz loses to fresh 2.4");

    a.rssiDbm = -47;
    a.lastSeenMs = now;
    b.freqMhz = 5000;
    b.rssiDbm = -72;
    b.lastSeenMs = now - 1;
    expect(selectJoinBss(aps, 2, ssid, sizeof(ssid), nullptr, now) == 1,
           "legacy: equal score (-72+25 vs -47) prefers newer");
    a.lastSeenMs = now - 60000;
    expect(selectJoinBss(aps, 2, ssid, sizeof(ssid), nullptr, now) == 0,
           "legacy: equal score prefers the remaining fresh BSS");
    b.freqMhz = 5240;
    b.rssiDbm = -73;
    a.rssiDbm = -50;
    a.lastSeenMs = now;
    expect(selectJoinBss(aps, 2, ssid, sizeof(ssid), nullptr, now) == 1,
           "legacy: 5 GHz -73 does not get the -72 bonus");
}

static void testV0141Rank()
{
    constexpr uint64_t now = 400000;
    const uint8_t ssid[] = {'h', 'o', 't', 'e', 'l'};
    const uint8_t b24[] = {0x02, 1, 2, 3, 4, 0x24};
    const uint8_t b5[]  = {0x02, 1, 2, 3, 4, 0x05};
    const uint8_t br[]  = {0x02, 1, 2, 3, 4, 0xdf};
    Opd2515WifiBss aps[3] = {};

    // Stronger permitted radar 5 GHz beats a weaker non-radar 5 GHz (8e42b0e6).
    aps[0] = makeAp(ssid, sizeof(ssid), b5, 5180, -73, now);
    aps[1] = makeAp(ssid, sizeof(ssid), br, 5260, -70, now);
    expect(pick(aps, 2, ssid, sizeof(ssid), now, kJoinRankV0141) == 1,
           "v0141: radar -70 beats non-radar -73");
    aps[1].rssiDbm = -73;
    expect(pick(aps, 2, ssid, sizeof(ssid), now, kJoinRankV0141) == 0,
           "v0141: equal RSSI, non-radar wins the radar tie-break");
    aps[1].rssiDbm = -72;
    expect(pick(aps, 2, ssid, sizeof(ssid), now, kJoinRankV0141) == 1,
           "v0141: radar -72 beats non-radar -73");

    // Cache order must not change the winner.
    aps[0] = makeAp(ssid, sizeof(ssid), br, 5260, -70, now);
    aps[1] = makeAp(ssid, sizeof(ssid), b5, 5180, -73, now);
    expect(pick(aps, 2, ssid, sizeof(ssid), now, kJoinRankV0141) == 0,
           "v0141: reversed cache still picks stronger radar");

    // Weak 5 GHz yields to 2.4 (minRssi5 = -82).
    aps[0] = makeAp(ssid, sizeof(ssid), b24, 2417, -45, now);
    aps[1] = makeAp(ssid, sizeof(ssid), b5, 5180, -88, now);
    expect(pick(aps, 2, ssid, sizeof(ssid), now, kJoinRankV0141) == 0,
           "v0141: 5 GHz -88 yields to 2.4 -45");
    aps[1].rssiDbm = -82;
    expect(pick(aps, 2, ssid, sizeof(ssid), now, kJoinRankV0141) == 1,
           "v0141: 5 GHz at minRssi5 still preferred over 2.4");
    aps[1].rssiDbm = -60;
    expect(pick(aps, 2, ssid, sizeof(ssid), now, kJoinRankV0141) == 1,
           "v0141: usable 5 GHz beats stronger 2.4");

    JoinRankConfig no5 = kJoinRankV0141Cfg;
    no5.prefer5 = false;
    expect(pick(aps, 2, ssid, sizeof(ssid), now, kJoinRankV0141, no5) == 0,
           "v0141: prefer5=0 picks strongest RSSI (2.4 -45 over 5 GHz -60)");

    JoinRankConfig tight = kJoinRankV0141Cfg;
    tight.minRssi5Dbm = -70;
    aps[1].rssiDbm = -72;
    expect(pick(aps, 2, ssid, sizeof(ssid), now, kJoinRankV0141, tight) == 0,
           "tunable minRssi5: -72 is weak and yields to 2.4");

    // 358 s stale 5 GHz still loses (freshness is independent of rank mode).
    aps[0] = makeAp(ssid, sizeof(ssid), b24, 2417, -87, now - 100);
    aps[1] = makeAp(ssid, sizeof(ssid), b5, 5240, -40, now - 358000);
    expect(pick(aps, 2, ssid, sizeof(ssid), now, kJoinRankV0141) == 0,
           "v0141: 358s stale 5 GHz is not fresh");

    // BSSID pin still wins, including a hidden beacon.
    const uint8_t pin[] = {0x02, 1, 2, 3, 4, 0x05};
    aps[0] = makeAp(ssid, sizeof(ssid), b24, 2417, -30, now);
    aps[1] = makeAp(ssid, sizeof(ssid), pin, 5180, -90, now);
    aps[1].ssidLen = 0;
    expect(selectJoinBss(aps, 2, ssid, sizeof(ssid), pin, now, kJoinRankV0141) == 1,
           "v0141: pinned hidden BSSID");

    // Hotel lobby: three same-SSID APs, pick the strongest usable 5 GHz.
    aps[0] = makeAp(ssid, sizeof(ssid), b24, 2412, -40, now);
    aps[1] = makeAp(ssid, sizeof(ssid), b5, 5180, -68, now);
    aps[2] = makeAp(ssid, sizeof(ssid), br, 5500, -55, now);
    expect(pick(aps, 3, ssid, sizeof(ssid), now, kJoinRankV0141) == 2,
           "hotel: strongest DFS 5 GHz among same SSID");

    expect(kJoinRankLegacy == 0u, "legacy mode id");
}

static void testBeaconSignalAndHold()
{
    BeaconSignal signal;
    expect(!signal.update(-74, true) && signal.dbm == -74, "above trigger is not weak");
    expect(signal.update(-75, true) && signal.weak, "rising edge at kMacRoamTriggerDbm");
    expect(!signal.update(-76, true), "already weak: no second edge");
    const int badSamples[] = {0, -1, -128, 2, -129};
    for (int bad : badSamples) {
        expect(!signal.update(bad, true) && signal.dbm == -76, "empty/full RSSI ignored");
    }
    expect(!signal.update(-79, true), "still weak");
    expect(!signal.update(-74, true) && !signal.weak, "recovered");
    expect(signal.update(-75, true), "second rising edge after recovery");
    signal.reset();
    expect(signal.dbm == 0 && !signal.weak, "reset");
    expect(!signal.update(-78, false) && signal.update(-78, true), "unauthorized then authorized");

    constexpr uint64_t now = 90000;
    expect(roamScanVerdict(false, false, false, now - kBgScanAfterOpenMs, 0, now, true) == kRoamSkipNotUp,
           "not associated");
    expect(roamScanVerdict(true, true, false, now - kBgScanAfterOpenMs, 0, now, true) == kRoamSkipHold,
           "PWR-05 hold blocks roam scan even on a weak edge");
    expect(roamScanVerdict(true, false, false, 0, 0, now, true) == kRoamSkipYoung, "staUpAtMs=0");
    expect(roamScanVerdict(true, false, false, now + 1, 0, now, true) == kRoamSkipYoung, "clock skew");
    expect(roamScanVerdict(true, false, false, now - 9999, 0, now, true) == kRoamSkipYoung, "9.999 s");
    expect(roamScanVerdict(true, false, false, now - kBgScanAfterOpenMs, 0, now, true) == kRoamScan,
           "10 s after open + weak edge");
    expect(roamScanVerdict(true, false, true, now - kBgScanAfterOpenMs, 0, now, true) == kRoamSkipBusy,
           "scan already running");
    expect(roamScanVerdict(true, false, false, now - kBgScanAfterOpenMs, now - (kRoamScanIntervalMs - 1),
                           now, true) == kRoamSkipRateLimit,
           "rate limit");
    expect(roamScanVerdict(true, false, false, now - kBgScanAfterOpenMs, 0, now, false) == kRoamSkipNoEdge,
           "no rising edge");

    // After sleep hold, disarm so a still-weak sample is a new edge.
    signal.weak = true;
    signal.disarm();
    expect(!signal.weak && signal.update(-80, true), "hold disarm retriggers");
    expect(kRoamTriggerDbm == -75, "Apple HT206207 roam trigger");
}

int main()
{
    testLegacyRegression();
    testV0141Rank();
    testBeaconSignalAndHold();
    if (gFail) {
        std::fprintf(stderr, "FAIL: wifi_roam_host_test (%d)\n", gFail);
        return 1;
    }
    std::printf("PASS: wifi_roam_host_test (legacy lock + 8e42b0e6 rank + hold-gated refresh)\n");
    return 0;
}
