// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Hardware context exported by Opd2515Stage6.cpp after WCN7750 enters MISSION mode.
struct Opd2515WifiHwInfo {
    uint64_t barPhys;
    uint32_t barSize;
    uint8_t *dmaVa;
    uint64_t dmaIova;
    uint32_t dmaSize;
    bool     inMission;
};

enum Opd2515StaState {
    OPD_STA_OFF      = 0,
    OPD_STA_IDLE     = 1,
    OPD_STA_SCANNING = 2,
    OPD_STA_AUTH     = 3,
    OPD_STA_ASSOC    = 4,
    OPD_STA_KEYS     = 5,
    OPD_STA_UP       = 6,
};

enum Opd2515WifiResult {
    OPD_WIFI_RES_OK      = 0,
    OPD_WIFI_RES_FAIL    = 1,
    OPD_WIFI_RES_TIMEOUT = 2,
    OPD_WIFI_RES_BAD_KEY = 3,
};

struct Opd2515WifiBss {
    uint8_t  bssid[6];
    uint8_t  ssid[32];
    uint8_t  ssidLen;
    uint8_t  channel;
    uint16_t freqMhz;
    int16_t  rssiDbm;
    uint16_t beaconInt;
    uint16_t caps;
    uint8_t  secFlags; // bit0:priv, bit1:WPA1, bit2:WPA2/RSN, bit3:SAE/WPA3
    uint8_t  pad0;
    uint16_t ieLen;
    uint64_t lastSeenMs;
    uint8_t  ie[1024];
};

struct Opd2515WifiStatus {
    uint32_t state;
    uint8_t  bssid[6];
    uint8_t  ssid[32];
    uint8_t  ssidLen;
    uint16_t freqMhz;
    int16_t  rssiDbm;
    uint32_t txRate100k;
    uint64_t txPackets;
    uint64_t rxPackets;
    bool     inMission;
    bool     dpReady;
    bool     eapolDone;
    uint8_t  akmSuite;   // 0=Open, 2=WPA2-PSK, 6=WPA2-SHA256, 8=WPA3-SAE
    uint8_t  pmfActive;  // 1 if 802.11w PMF active
    uint8_t  phyMode;    // 0=legacy, 1=11n, 2=11ac, 3=11ax(HE)
    uint8_t  bwMhz;      // 20, 40, 80, 160
};

struct Opd2515WifiNetCallbacks {
    void (*onScanDone)(bool cacheUpdated);
    void (*onConnectDone)(int result);
    void (*onLinkLost)(int reason);
    void (*onRxEth)(const uint8_t *frame, uint32_t len);
    void (*onFlushRx)(void);
};

// Implemented in Opd2515Stage6.cpp:
bool opd2515_wifi_get_hw(struct Opd2515WifiHwInfo *out);
bool opd2515_wifi_ensure_mission(void);
void opd2515_wifi_invalidate_mission(void);
void opd2515_stage6_get_wifi_diag(void *outDiag);
void opd2515_wifi_dump_smmu_status(const char *tag);

// Implemented in Opd2515Ethernet.cpp:
bool  opd2515_ethernet_get_mac(uint8_t out[6]);
bool  opd2515_ethernet_wifi_attach(int (*output)(void *mbuf),
                                   int (*request)(unsigned long, void *),
                                   int (*kernelRequest)(unsigned long, void *, void *, uint32_t));
void  opd2515_ethernet_wifi_link(bool up);
void  opd2515_ethernet_wifi_speed(uint64_t bps);
void *opd2515_ethernet_ifnet(void);
void  opd2515_ethernet_publish_ready(void);

// Implemented in Opd2515WifiNet.cpp:
void opd2515_wifi_net_attach(void);
bool opd2515_wifi_net_is_attached(void);
void opd2515_wifi_net_dump_stats(void);
void opd2515_wifi_net_on_client_opened(void);
void opd2515_wifi_net_note_manual_join(void);
void opd2515_wifi_net_on_manual_leave(void);

// Implemented in Opd2515Wifi.cpp:
void opd2515_wifi_autostart(void);
void opd2515_wifi_set_callbacks(const struct Opd2515WifiNetCallbacks *cb);
void opd2515_wifi_get_status(struct Opd2515WifiStatus *out);
void opd2515_wifi_get_mac(uint8_t out[6]);
bool opd2515_wifi_get_country(char out[3]);
int  opd2515_wifi_bss_count(void);
bool opd2515_wifi_bss_get(int idx, struct Opd2515WifiBss *out);
int  opd2515_wifi_req_scan(const uint8_t *ssid, uint8_t ssidLen, const uint32_t *freqs, uint32_t numFreqs);
int  opd2515_wifi_req_scan_multi(const uint8_t (*ssids)[32], const uint8_t *ssidLens, uint32_t numSsids,
                                 bool wildcard, const uint32_t *freqs, uint32_t numFreqs);
bool opd2515_wifi_scan_covers(const uint32_t *freqs, uint32_t count, uint64_t now);
void opd2515_wifi_forget_scan_coverage(void);
void opd2515_wifi_req_abort_scan(void);
int  opd2515_wifi_req_connect(const uint8_t *ssid, uint8_t ssidLen, const uint8_t *bssid,
                              const char *pass, uint32_t passLen);
int  opd2515_wifi_req_connect_ex(const uint8_t *ssid, uint8_t ssidLen, const uint8_t *bssid,
                                 const char *pass, uint32_t passLen, bool isRawPmk);
bool opd2515_wifi_has_pending_connect(void);
uint32_t opd2515_wifi_get_queued_join_gen(void);
uint32_t opd2515_wifi_get_done_join_gen(void);
void opd2515_wifi_req_disconnect(void);
bool opd2515_wifi_teardown_pending(void);
// macOS Wi-Fi power switch mirror (airportd APPLE80211_IOC_POWER). The service loop only
// backs off while the radio is off or the STA is down; setting it also wakes the loop.
void opd2515_wifi_set_radio_off(bool off);
bool opd2515_wifi_get_radio_off(void);
// Cut a pending idle backoff short so queued work is serviced with no added latency.
void opd2515_wifi_wake_service_loop(void);
int  opd2515_wifi_tx_eth(const uint8_t *frame, uint32_t len);
void opd2515_wifi_run_cmd(const char *subcmd);
void opd2515_wifi_reset_state(void);
bool opd2515_wifi_claim_recovery(void);
void opd2515_wifi_release_recovery(void);
void opd2515_wifi_format_diag(char *buf, uint32_t bufCap);

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
// ---------------------------------------------------------------------------
// WCN7750 service-loop idle pacing (T1).
//
// Zero kernel dependency on purpose: the production loop in Opd2515Wifi.cpp and the host
// suite in tests/wifi_host_test.cpp compile this exact code (AGENTS.md "real shared-source
// host unit test").
//
// Problem it fixes: the loop's sleep floor was a hard-coded 8 ms, so with the STA down - or
// with Wi-Fi switched off in macOS, which the driver could not even observe - it still woke
// ~125 times a second forever, each tick running wmiDrainEvents(16) plus two REO ring polls.
//
// Invariants that must survive the backoff (L-07 WCN7750 multi-VDEV "pause during scan +
// zero-silent resume"): the scan window, an active AWDL/AirDrop session and the
// OPD_STA_AUTH..OPD_STA_UP handshake window all keep the original 1 ms cadence, and so does
// any iteration with host-queued work pending. Everything the loop times out on
// (scanDeadlineMs, stateDeadlineMs, nextRecovery, the AWDL worker ticks) is already keyed
// off absolute wifiNowMs() values, so a longer tick delays detection but never changes a
// deadline.
namespace opd2515_wifi_pace {

enum : uint32_t {
    kPaceHotMs        = 1u,    // scan / AWDL / handshake / queued work: never back off
    kPaceUpMidMs      = 4u,    // associated, 100..999 ms since last en0 frame
    kPaceUpSlowMs     = 8u,    // associated, idle >= 1 s
    kPaceLegacyIdleMs = 8u,    // escape hatch: pre-T1 behaviour
    kPaceIdleShortMs  = 200u,
    kPaceIdleMidMs    = 500u,
    kPaceIdleLongMs   = 1000u, // hard ceiling: bounds fault-detection latency
};

// How long the loop must sit continuously in the idle condition before each deeper step.
enum : uint64_t {
    kIdleRampMidMs  = 2000u,
    kIdleRampLongMs = 10000u,
};

// Cadence for asking the firmware for a fresh report of the associated BSS.
enum : uint64_t { kRssiRefreshIntervalMs = 5000u };

// One counter slot per decision branch: every tick is attributed, so a silent regression in
// the pacing cannot hide (AGENTS.md zero-silence).
enum PaceReason : uint32_t {
    kPaceScanActive = 0u,
    kPaceAwdlActive,
    kPaceJoining,
    kPacePendingWork,
    kPaceConnected,
    kPaceIdleBackoff,
    kPaceBackoffDisabled,
    kPaceReasonCount,
};

struct PaceInputs {
    bool     scanActive;      // gWifi.scanActive
    bool     awdlEnabled;     // gWifi.awdlEnabled
    bool     joining;         // OPD_STA_AUTH <= staState < OPD_STA_UP
    bool     connected;       // staState == OPD_STA_UP
    bool     radioOff;        // macOS turned Wi-Fi off (airportd SET POWER 0)
    bool     pendingWork;     // any pend* request queued by another thread
    bool     backoffEnabled;  // runtime escape hatch (`s6 wifi pace off`)
    uint64_t linkIdleMs;      // ms since the last en0 frame, associated only
    uint64_t quietMs;         // ms spent continuously in the idle condition
};

struct PaceDecision {
    uint32_t sleepMs;
    uint32_t reason;        // PaceReason
    bool     interruptible; // true: wait on the wake event so a producer can cut it short
};

// The associated ramp, unchanged from the pre-T1 loop.
inline uint32_t paceConnectedMs(uint64_t linkIdleMs)
{
    return (linkIdleMs < 100u)  ? kPaceHotMs
         : (linkIdleMs < 1000u) ? kPaceUpMidMs
                                : kPaceUpSlowMs;
}

inline PaceDecision paceServiceLoop(const PaceInputs &in)
{
    // Escape hatch first, so `s6 wifi pace off` is an exact rollback to the pre-T1 cadence -
    // radioOff and pendingWork, both introduced by T1, are ignored in this mode. Every tick
    // lands on one reason slot so the rollback itself stays observable.
    if (!in.backoffEnabled) {
        const uint32_t ms = (in.scanActive || in.awdlEnabled || in.joining) ? kPaceHotMs
                          : in.connected ? paceConnectedMs(in.linkIdleMs)
                                         : kPaceLegacyIdleMs;
        return PaceDecision{ ms, kPaceBackoffDisabled, false };
    }

    if (in.scanActive)  return PaceDecision{ kPaceHotMs, kPaceScanActive,  false };
    if (in.awdlEnabled) return PaceDecision{ kPaceHotMs, kPaceAwdlActive,  false };
    if (in.joining)     return PaceDecision{ kPaceHotMs, kPaceJoining,     false };
    if (in.pendingWork) return PaceDecision{ kPaceHotMs, kPacePendingWork, false };

    if (in.connected && !in.radioOff) {
        return PaceDecision{ paceConnectedMs(in.linkIdleMs), kPaceConnected, false };
    }

    // Radio off or STA down with nothing queued: the ~125 Hz burner.
    const uint32_t ms = (in.quietMs < kIdleRampMidMs)  ? kPaceIdleShortMs
                      : (in.quietMs < kIdleRampLongMs) ? kPaceIdleMidMs
                                                       : kPaceIdleLongMs;
    return PaceDecision{ ms, kPaceIdleBackoff, true };
}

// True when the decision above is the long idle backoff, i.e. the loop is about to stop
// being a constant wakeup source. Kept separate so both the driver and the tests classify
// a tick the same way.
inline bool paceIsIdleBackoff(const PaceDecision &d)
{
    return d.reason == kPaceIdleBackoff;
}

// Why the associated-BSS report is (or is not) requested this tick. Each value maps to its
// own counter in the driver.
enum RssiRefreshVerdict : uint32_t {
    kRssiSkipNotAssociated = 0u,
    kRssiSkipRateLimited,     // a request already went out < kRssiRefreshIntervalMs ago
    kRssiSkipBeaconsFresh,    // the firmware is still forwarding the AP's beacons
    kRssiRequest,
    kRssiVerdictCount,
};

// `lastReqMs` / `lastRssiMs` are 0 when the event has never happened. Only a connected STA
// whose beacon-derived RSSI has gone stale triggers a request, so a link that still sees
// its AP's beacons costs zero extra firmware traffic.
inline uint32_t paceRssiRefreshVerdict(bool connected, uint64_t nowMs,
                                       uint64_t lastReqMs, uint64_t lastRssiMs)
{
    if (!connected) return kRssiSkipNotAssociated;
    if (lastReqMs != 0u && nowMs >= lastReqMs && (nowMs - lastReqMs) < kRssiRefreshIntervalMs) {
        return kRssiSkipRateLimited;
    }
    if (lastRssiMs != 0u && nowMs >= lastRssiMs && (nowMs - lastRssiMs) < kRssiRefreshIntervalMs) {
        return kRssiSkipBeaconsFresh;
    }
    return kRssiRequest;
}

} // namespace opd2515_wifi_pace
#endif // __cplusplus
