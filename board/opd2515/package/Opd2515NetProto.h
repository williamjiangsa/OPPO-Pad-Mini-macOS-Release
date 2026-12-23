// SPDX-License-Identifier: BSD-2-Clause-Patent
// USB-net / USB-console / AWDL s2idle park state machine (zero kernel dependency).
// Shared by Opd2515UsbNet.cpp, Opd2515WifiAwdl.cpp, Opd2515Suspend.cpp (console
// thunk) and tests/net_suspend_host_test.cpp.
//
// Priority: kOpdPrioNet=40 sits between Display(20) and Storage(50):
//   OFF: leaf → display → audio → net/console/awdl → UFS → interconnect → platform
//   ON:  reverse. Periodic USB/AWDL wakeups must die before UFS quiesce.
#ifndef OPD2515_NET_PROTO_H
#define OPD2515_NET_PROTO_H

#include <stdint.h>
#include <string.h>

namespace opd2515_net_sus {

constexpr uint32_t kDrainTimeoutMs = 200u;
constexpr uint32_t kConBrightMs    = 4u;
constexpr uint32_t kConDebugMs     = 250u;  // opd-con-sleep=1
constexpr uint32_t kConPauseSliceMs = 1000u; // paused: 1 s event wait (auto-reconnect still ticks)

enum State : uint8_t {
    kRunning  = 0,
    kDraining = 1,
    kGated    = 2,
    kResuming = 3,
};

enum Kind : uint8_t {
    kUsbNet = 0,
    kUsbCon = 1,
    kAwdl   = 2,
};

struct Machine {
    uint8_t  kind;
    uint8_t  state;
    uint8_t  gated;          // 1 = park poll thread on event (not busy-wait)
    uint32_t inflightTx;
    uint32_t inflightRx;
    uint32_t drainMs;
    uint32_t drainTimeoutMs;
    uint8_t  fail;
    uint8_t  conKeepPoll;    // 1 = opd-con-sleep=1 (keep 250 ms in s2idle)
    uint32_t conPollMs;      // 4 bright / 250 debug / 0 pause
    uint8_t  awdlSleeping;   // mirror of sheng_awdl_ioctl_state.sleeping
    uint8_t  awdlDidQuiesce; // 1 after a real handle_sleep this cycle
};

inline void init(Machine &m, uint8_t kind) {
    memset(&m, 0, sizeof(m));
    m.kind = kind;
    m.state = kRunning;
    m.drainTimeoutMs = kDrainTimeoutMs;
    m.conPollMs = kConBrightMs;
}

inline int prepare(const Machine &m) {
    if (m.state != kRunning) return -1;
    if (m.inflightTx != 0u || m.inflightRx != 0u) return -1;
    return 0;
}

// 1 = start drain, 0 = already gated (idempotent, including AWDL after IOPM).
inline int beginOff(Machine &m) {
    if (m.state == kGated && m.gated) return 0;
    if (m.kind == kAwdl && m.awdlSleeping) {
        m.gated = 1u;
        m.state = kGated;
        return 0; // IOPM WillSleep already ran sheng_awdl_handle_sleep
    }
    if (m.state != kRunning) return -1;
    m.gated   = 1u;
    m.drainMs = 0u;
    m.fail    = 0u;
    m.state   = kDraining;
    if (m.kind == kUsbCon) {
        m.conPollMs = m.conKeepPoll ? kConDebugMs : 0u;
    }
    return 1;
}

// 1 = drained, 0 = waiting, -1 = timeout (fail; on() must ungate).
inline int drainTick(Machine &m, uint32_t inflightNow, uint32_t dtMs) {
    if (m.state == kGated) return 1;
    if (m.state != kDraining) return -1;
    m.inflightTx = inflightNow; // packed: tests pass tx|rx as inflightNow
    m.drainMs += dtMs;
    if (inflightNow == 0u) return 1;
    if (m.drainMs >= m.drainTimeoutMs) {
        m.fail = 1u;
        return -1;
    }
    return 0;
}

inline int markGated(Machine &m) {
    if (m.state == kGated) return 0;
    if (m.state != kDraining || m.fail) return -1;
    m.state = kGated;
    if (m.kind == kAwdl) {
        m.awdlSleeping = 1u;
        m.awdlDidQuiesce = 1u;
    }
    return 1;
}

// 1 = caller must restore, 0 = already running (idempotent on / cancel-without-off).
inline int beginOn(Machine &m) {
    if (m.state == kRunning && m.gated == 0u) return 0;
    m.state = kResuming;
    return 1;
}

inline void finishOn(Machine &m) {
    m.gated          = 0u;
    m.fail           = 0u;
    m.drainMs        = 0u;
    m.inflightTx     = 0u;
    m.inflightRx     = 0u;
    m.conPollMs      = kConBrightMs;
    m.awdlSleeping   = 0u;
    m.awdlDidQuiesce = 0u;
    m.state          = kRunning;
}

inline uint32_t conSleepSliceMs(const Machine &m) {
    if (!m.gated) return kConBrightMs;
    if (m.conKeepPoll) return kConDebugMs;
    return kConPauseSliceMs;
}

} // namespace opd2515_net_sus

#endif // OPD2515_NET_PROTO_H
