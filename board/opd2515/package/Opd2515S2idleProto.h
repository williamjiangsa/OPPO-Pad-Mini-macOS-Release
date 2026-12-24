// SPDX-License-Identifier: BSD-2-Clause-Patent
// Zero-kernel-dependency gate / parse / wake-map for PWR-03 s2idle wiring.
//
// Shared by Opd2515Suspend.cpp / Opd2515PlatformSleep.cpp and (later)
// tests/s2idle_host_test.cpp. Do not pull IOKit or osfmk here.
#ifndef OPD2515_S2IDLE_PROTO_H
#define OPD2515_S2IDLE_PROTO_H

#include "Opd2515PlatformSleepProto.h"
#include "Opd2515SuspendProto.h"

#include <stdint.h>
#include <string.h>

namespace opd2515_s2i {

using opd2515_psleep::kPsciStateSs3;
using opd2515_psleep::kPsciStateSs3Foreign;
using opd2515_psleep::kWakeDeadman;
using opd2515_psleep::kWakeCancel;
using opd2515_psleep::kWakeAbort;
using opd2515_psleep::kWakePowerKey;
using opd2515_psleep::kPollMsMin;
using opd2515_psleep::kPollMsMax;

// Hot-Toggle: core stays off until `s6 sleep on`.
constexpr uint8_t kS2idleDefaultOn = 0u;

// s2idle.c argument window (patch 0048). Local poll is 100..200, inside this.
constexpr uint32_t kS2iPollMsAbsMin = 20u;
constexpr uint32_t kS2iPollMsAbsMax = 300000u;

constexpr int kS2iWakeLimit  = 0;
constexpr int kS2iWakeIrq    = -1;
constexpr int kS2iErrPark    = -2;
constexpr int kS2iErrFreeze  = -3;
constexpr int kS2iErrBusy    = -4;
constexpr int kS2iErrArg     = -5;

enum S6SleepTok : uint8_t {
    kS6SleepStatus = 0u,
    kS6SleepOn     = 1u,
    kS6SleepOff    = 2u,
    kS6SleepBad    = 3u,
};

// `s6 sleep` leftover after the verb: "" / status / on|1 / off|0.
inline uint8_t
parseS6SleepArg(const char *p)
{
    if (!p) return kS6SleepStatus;
    while (*p == ' ') ++p;
    if (*p == '\0' || strcmp(p, "status") == 0) return kS6SleepStatus;
    if (strcmp(p, "on") == 0 || strcmp(p, "1") == 0) return kS6SleepOn;
    if (strcmp(p, "off") == 0 || strcmp(p, "0") == 0) return kS6SleepOff;
    return kS6SleepBad;
}

// Two-gate fake-sleep: opd-sleep-en alone must NOT set platform_live.
// Core on is the only thing that flips live. Sequencer skip uses live + n.
inline uint8_t
s2iPlatformLive(uint8_t coreOn)
{
    return coreOn ? 1u : 0u;
}

inline uint8_t
s2iShouldSkipPlatform(uint8_t nDrivers, uint8_t coreOn)
{
    return opd2515_suspend::seqComputeSkipPlatform(nDrivers, s2iPlatformLive(coreOn));
}

inline uint32_t
s2iClampPollMs(uint32_t ms)
{
    if (ms < kS2iPollMsAbsMin) return kS2iPollMsAbsMin;
    if (ms > kS2iPollMsAbsMax) return kS2iPollMsAbsMax;
    return ms;
}

// Remaining freeze budget after the settle loop. s2idle_enter rejects max_ms==0.
inline uint32_t
s2iRemainingMaxMs(uint32_t maxSleepSec, uint32_t elapsedMs, uint32_t pollMs)
{
    const uint32_t cap = maxSleepSec * 1000u;
    uint32_t left = (elapsedMs >= cap) ? 0u : (cap - elapsedMs);
    if (left < pollMs) left = pollMs;
    if (left == 0u) left = pollMs ? pollMs : kPollMsMin;
    return left;
}

// Map opd2515_s2idle_enter rc onto PlatformSleep wake codes.
inline uint8_t
mapS2idleRcToWake(int rc)
{
    if (rc > 0) {
        return static_cast<uint8_t>(rc);
    }
    if (rc == kS2iWakeLimit) return kWakeDeadman;
    if (rc == kS2iWakeIrq)   return kWakeCancel; // GIC SPI: resume, do not brick
    return kWakeAbort;
}

inline int
s2iSequencerRcFromWake(uint8_t wake)
{
    using opd2515_psleep::psleepWakeIsUserSource;
    return (psleepWakeIsUserSource(wake) || wake == kWakeDeadman) ? 0 : -1;
}

static_assert(kS2idleDefaultOn == 0u, "Hot-Toggle: s2idle core default OFF");
static_assert(kPsciStateSs3 == 0x0200b354u, "OPD2515 SS3 from live.dts");
static_assert(kPsciStateSs3Foreign == 0x0200c354u, "onepluspad SS3 must never be used");
static_assert(kPsciStateSs3 != kPsciStateSs3Foreign, "do not copy SM8750 SS3 id");
static_assert(kPollMsMin >= kS2iPollMsAbsMin && kPollMsMax <= kS2iPollMsAbsMax,
              "local poll window must be legal for s2idle_enter");
static_assert(kWakePowerKey == 1u && kWakeDeadman == 4u && kWakeAbort == 6u,
              "wake codes must stay aligned with PlatformSleepProto");

} // namespace opd2515_s2i

#endif // OPD2515_S2IDLE_PROTO_H
