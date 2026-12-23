// SPDX-License-Identifier: BSD-2-Clause-Patent
// UFS s2idle quiesce / Hibern8 state machine (zero kernel dependency).
// Shared by Opd2515UfsBlockStorage.cpp and tests/ufs_suspend_host_test.cpp.
//
// Priority invariant (Opd2515PowerContract.h):
//   kOpdPrioStorage    = 50  ← this driver
//   kOpdPrioInterconnect = 80  ← RPMh MC0/SH0 DDR votes
//   kOpdPrioPlatform   = 100
// Sequencer offs LOW priority first, ons in reverse:
//   OFF:  UFS (50)  →  interconnect/DDR (80)  →  platform (100)
//   ON:   platform  →  DDR votes restored     →  UFS Hibern8 exit (50)
// That is the HARDWARE_REFERENCE.md:16 deadlock breaker: no UFS DMA while
// DDR < 16.5 GB/s. ufsPreReadDdrBoost() is a bright-path patch and must not
// run during off() — the kernel run_cmd_slot gate (patch 0045) parks ALL
// submitters (IOKit overlay + RootWindows/VFS sm8845_ufs_read_blocks) so
// the boost hook is never entered while gated. Waiters are NOT inflight.
#ifndef OPD2515_UFS_PROTO_H
#define OPD2515_UFS_PROTO_H

#include <stdint.h>
#include <string.h>

namespace opd2515_ufs_sus {

constexpr uint32_t kDrainTimeoutMs = 500u;
// Kernel run_cmd_slot gate (0045-opd2515-ufs-s2idle-gate.patch).
// 2 s cap: boot-CPU sleep-poll must not deadlock if it accidentally issues IO.
constexpr uint32_t kHwGateTimeoutMs = 2000u;
constexpr uint32_t kHwGatePollMs    = 50u; // assert_wait_timeout slice in sm8845_ufs.c

// UFSHCI 3.0 / 4.0 (JESD223) + in-tree sm8845_ufs.c (patch 0007).
constexpr uint64_t kUfshcPhys = 0x01d84000ULL; // ufshc@1d84000 live.dts
constexpr uint32_t kUfshcSize = 0x3000u;

constexpr uint32_t kRegAhit     = 0x18u; // REG_AUTO_HIBERNATE_IDLE_TIMER (JESD223D; NOT in sm8845_ufs.c yet)
constexpr uint32_t kRegIs       = 0x20u;
constexpr uint32_t kRegHcs      = 0x30u;
constexpr uint32_t kRegUicCmd   = 0x90u;
constexpr uint32_t kRegUcmdArg1 = 0x94u;
constexpr uint32_t kRegUcmdArg2 = 0x98u;
constexpr uint32_t kRegUcmdArg3 = 0x9cu;

constexpr uint32_t kHcsUcrdy = 1u << 3;
constexpr uint32_t kIsUpms   = 1u << 4;
constexpr uint32_t kIsUhxs   = 1u << 5; // in-tree IS_UHXS: HIBER_EXIT status (0007:358)
constexpr uint32_t kIsUhes   = 1u << 6; // in-tree IS_UHES: HIBER_ENTER status
constexpr uint32_t kIsUccs   = 1u << 10;

// Qualcomm UFSHCI opcodes used by sm8845_ufs.c (JEDEC is ENTER=0x16 EXIT=0x17).
// EXIT is the in-tree value that actually wakes UEFI-parked H8 on OPD2515.
constexpr uint32_t kUicHiberEnter = 0x17u;
constexpr uint32_t kUicHiberExit  = 0x18u; // UIC_DME_HIBER_EXIT in 0007-sm8845-ufs-readonly-probe.patch:92

// AHIT: [9:0]=value, [12:10]=scale; 011b = 1 ms (JESD223D).
constexpr uint32_t kAhitTimerMask  = 0x3FFu;
constexpr uint32_t kAhitScaleShift = 10u;
constexpr uint32_t kAhitScale1ms   = 3u;

inline uint32_t ahitEncodeMs(uint32_t ms) {
    if (ms == 0u) return 0u;
    if (ms > kAhitTimerMask) ms = kAhitTimerMask;
    return (kAhitScale1ms << kAhitScaleShift) | ms;
}

inline uint32_t ahitDecodeMs(uint32_t ahit) {
    if (((ahit >> kAhitScaleShift) & 7u) != kAhitScale1ms) return 0u;
    return ahit & kAhitTimerMask;
}

enum State : uint8_t {
    kRunning  = 0,
    kDraining = 1,
    kQuiesced = 2,
    kResuming = 3,
};

inline const char *stateName(uint8_t st) {
    switch (st) {
        case kRunning:  return "running";
        case kDraining: return "draining";
        case kQuiesced: return "quiesced";
        case kResuming: return "resuming";
        default:        return "?";
    }
}

struct Machine {
    uint8_t  state;
    uint8_t  gated;          // 1 = IOKit overlay parks (does not submit, does not error)
    uint32_t inflight;       // IOKit + HW doorbell, sampled by drain
    uint32_t parked;         // IOKit threads waiting on gated
    uint32_t drainMs;
    uint32_t drainTimeoutMs;
    uint8_t  hibern8;        // 1 = DME_HIBER_ENTER succeeded
    uint8_t  fail;
    uint8_t  hwGated;        // kernel run_cmd_slot gate (RootWindows/VFS cannot bypass)
    uint32_t hwWaiters;      // threads in ufs_wait_ungated; NOT inflight
    uint32_t hwTimeouts;     // 2 s anti-deadlock proceeds (did not drop the command)
    uint32_t hwWaitMs;       // elapsed for the modeled waiter
};

inline void init(Machine &m) {
    memset(&m, 0, sizeof(m));
    m.state = kRunning;
    m.drainTimeoutMs = kDrainTimeoutMs;
}

// prepare(): refuse unless idle in Running. Does not mutate, does not read disk.
inline int prepare(const Machine &m, uint32_t inflightNow, uint32_t parkedNow) {
    if (m.state != kRunning) return -1;
    if (inflightNow != 0u || parkedNow != 0u) return -1;
    return 0;
}

// 1 = start drain, 0 = already Quiesced (idempotent off).
inline int beginOff(Machine &m) {
    if (m.state == kQuiesced) return 0;
    if (m.state != kRunning) return -1;
    m.gated   = 1u;
    m.drainMs = 0u;
    m.fail    = 0u;
    m.state   = kDraining;
    return 1;
}

// 1 = drained (H8 may run), 0 = still waiting, -1 = timeout (fail; on() must ungate).
inline int drainTick(Machine &m, uint32_t inflightNow, uint32_t dtMs) {
    if (m.state == kQuiesced) return 1;
    if (m.state != kDraining) return -1;
    m.inflight = inflightNow;
    m.drainMs += dtMs;
    if (inflightNow == 0u) return 1;
    if (m.drainMs >= m.drainTimeoutMs) {
        m.fail = 1u;
        return -1;
    }
    return 0;
}

inline int markQuiesced(Machine &m) {
    if (m.state == kQuiesced) return 0;
    if (m.state != kDraining || m.inflight != 0u || m.fail) return -1;
    m.hibern8 = 1u;
    m.state   = kQuiesced;
    return 1;
}

// 1 = caller must Hibern8-exit if hibern8, then finishOn. 0 = off() never ran.
inline int beginOn(Machine &m) {
    if (m.state == kRunning && m.gated == 0u) return 0;
    m.state = kResuming;
    return 1;
}

inline void finishOn(Machine &m) {
    m.hibern8        = 0u;
    m.gated          = 0u;
    m.fail           = 0u;
    m.drainMs        = 0u;
    m.inflight       = 0u;
    m.hwGated        = 0u;
    m.hwWaiters      = 0u;
    m.hwWaitMs       = 0u;
    m.state          = kRunning;
}

// Kernel gate: off() sets this FIRST (before drain); on() clears it LAST.
inline void setHwGated(Machine &m, int on) {
    m.hwGated = on ? 1u : 0u;
    if (!on) m.hwWaitMs = 0u;
}

// Modeled run_cmd_slot entry. Does not bump inflight and does not drop.
// 0 = still gated (keep waiting), 1 = proceed (ungated),
// 2 = proceed after 2 s timeout (anti-deadlock; command is NOT discarded).
inline int hwGateWaitTick(Machine &m, uint32_t dtMs) {
    if (m.hwGated == 0u) return 1;
    m.hwWaitMs += dtMs;
    if (m.hwWaitMs >= kHwGateTimeoutMs) {
        m.hwTimeouts++;
        m.hwWaitMs = 0u;
        return 2;
    }
    return 0;
}

} // namespace opd2515_ufs_sus

#endif // OPD2515_UFS_PROTO_H
