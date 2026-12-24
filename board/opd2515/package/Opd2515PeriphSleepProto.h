// SPDX-License-Identifier: BSD-2-Clause-Patent
// Zero-kernel PWR-05 peripheral s2idle policy (Wi-Fi / BT / audio).
// Shared by Opd2515Suspend.cpp and tests/tfa9866_host_test.cpp.
//
// Absorbs PWR-01 #81 "外设 quiesce" *shape* only: Hot-Toggle, no WoW, no RBM,
// no LISTEN_INTERVAL, no ADSP island, no USB PHY, no SCMI RX.
// T1 pace constants are reused (kPaceIdleLongMs=1000), not rewritten.
#ifndef OPD2515_PERIPH_SLEEP_PROTO_H
#define OPD2515_PERIPH_SLEEP_PROTO_H

#include <stdint.h>

namespace opd2515_periph_sleep {

// Same ceiling as opd2515_wifi_pace::kPaceIdleLongMs. Do not change T1 tables.
constexpr uint32_t kWifiQuiesceMs = 1000u;
constexpr uint32_t kBtRxPauseMs   = 100u;
constexpr uint32_t kAudioInFlightCap = 4u; // Opd2515Rproc.cpp kAudioInFlight

constexpr uint8_t kDefaultOn = 0u; // gated by s6 sleep / platform_live

enum AudioOffKind : uint8_t {
    kAudioNop       = 0u, // fake-sleep / switch off
    kAudioPausePump = 1u, // hold DMA pump; NEVER GRAPH_STOP (L-19 / #103)
};

inline uint8_t
periphArmed(uint8_t s6SleepOn, uint8_t platformLive)
{
    return (s6SleepOn != 0u && platformLive != 0u) ? 1u : 0u;
}

inline uint8_t
audioOffKind(uint8_t armed, uint8_t /*spkActive*/, uint8_t /*graphRunning*/)
{
    // L-19: never rproc audio stop / GRAPH_STOP. Pause the pump only.
    return armed ? kAudioPausePump : kAudioNop;
}

inline uint8_t
shouldResetInFlight(uint8_t didFreeze, uint32_t inFlight, uint32_t cap)
{
    if (!didFreeze) return 0u;
    if (cap == 0u) return 0u;
    return (inFlight >= cap) ? 1u : 0u;
}

inline uint8_t
shouldTfaResume(uint8_t didFreeze, uint8_t armed)
{
    return (didFreeze && armed) ? 1u : 0u;
}

inline uint8_t
wifiShouldHoldScan(uint8_t armed)
{
    return armed;
}

inline uint32_t
wifiHoldSleepMs(uint8_t armed)
{
    return armed ? kWifiQuiesceMs : 0u;
}

// Reconnect only if we were associated going in and are not UP coming out.
inline uint8_t
wifiShouldReconnect(uint8_t didFreeze, uint8_t wasUp, uint8_t stillUp, uint8_t haveSsid)
{
    if (!didFreeze || !wasUp || stillUp || !haveSsid) return 0u;
    return 1u;
}

inline uint8_t
btShouldPauseRx(uint8_t armed)
{
    return armed;
}

static_assert(kDefaultOn == 0u, "Hot-Toggle: periph sleep default OFF");
static_assert(kWifiQuiesceMs == 1000u, "reuse T1 kPaceIdleLongMs");
static_assert(kAudioInFlightCap == 4u, "#103 inFlight cap");

} // namespace opd2515_periph_sleep

#endif
