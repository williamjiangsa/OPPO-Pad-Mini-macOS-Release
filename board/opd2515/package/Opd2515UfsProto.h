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

constexpr uint32_t kRegCap      = 0x00u; // CAP; bit 23 = AUTOH8 (JESD223E 5.2.6)
constexpr uint32_t kRegAhit     = 0x18u; // REG_AUTO_HIBERNATE_IDLE_TIMER
constexpr uint32_t kRegIs       = 0x20u;
constexpr uint32_t kRegHcs      = 0x30u;
constexpr uint32_t kRegUtrlDbr  = 0x58u; // REG_UTRLDBR
constexpr uint32_t kRegUicCmd   = 0x90u;
constexpr uint32_t kRegUcmdArg1 = 0x94u;
constexpr uint32_t kRegUcmdArg2 = 0x98u;
constexpr uint32_t kRegUcmdArg3 = 0x9cu;
constexpr uint32_t kRegHclkDiv  = 0xfcu; // Qualcomm vendor HCLKDIV (offset from PR #89; read-only check)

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

constexpr uint32_t ahitEncodeMs(uint32_t ms) {
    if (ms == 0u) return 0u;
    if (ms > kAhitTimerMask) ms = kAhitTimerMask;
    return (kAhitScale1ms << kAhitScaleShift) | ms;
}

constexpr uint32_t ahitDecodeMs(uint32_t ahit) {
    if (((ahit >> kAhitScaleShift) & 7u) != kAhitScale1ms) return 0u;
    return ahit & kAhitTimerMask;
}

// PWR-02: connected-idle Auto-Hibern8. 10 ms / 0x0c0a is the community E3 timer
// (PR #89); it is NOT applied at boot. s2idle writes AHIT=0 then software UIC
// (the former 1 ms pulse is removed — complementary rails, never both armed).
constexpr uint32_t kAh8IdleMs             = 10u;
constexpr uint32_t kAh8IdleAhit           = (kAhitScale1ms << kAhitScaleShift) | kAh8IdleMs; // 0x0c0a
constexpr uint32_t kCapAutoh8             = 1u << 23;
constexpr uint32_t kJedecCapOpd2515       = 0xd5c7031fu; // 0007 silicon dump ufshc@1d84000
constexpr uint32_t kAh8DbrBeforeTimeoutMs = 500u;  // keep in sync with 0047 UFS_AH8_DBR_BEFORE_US
constexpr uint32_t kAh8DbrAfterTimeoutMs  = 10u;   // keep in sync with 0047 UFS_AH8_DBR_AFTER_US
constexpr uint32_t kAh8ProgWaiterCapMs    = 2000u; // run_cmd_slot anti-deadlock; keep in sync with 0047

enum Ah8Reject : uint8_t {
    kAh8Ok       = 0,
    kAh8BadPtr   = 1,
    kAh8BusFault = 2, // CAP or HCLKDIV reads 0xFFFFFFFF
    kAh8NoAutoh8 = 3, // CAP.AUTOH8 clear (enable only)
    kAh8MsRange  = 4, // > 1023
    kAh8Unclocked= 5, // HCLKDIV[15:0]==0 while enabling
};

// JEDEC JESD223E 5.2.6 + PR #89 ufsAh8ValidateAndEncode. Disable (ms=0) is
// allowed without AUTOH8 so s2idle can always force AHIT=0. Enable requires
// AUTOH8, a live HCLKDIV, and a timer in 1..1023. Does not saturate.
constexpr uint8_t ufsAh8ValidateAndEncode(uint32_t cap, uint32_t hclkdiv,
                                          uint32_t reqMs, uint32_t *outReg) {
    if (outReg == nullptr) return kAh8BadPtr;
    if (cap == 0xffffffffu || hclkdiv == 0xffffffffu) return kAh8BusFault;
    if (reqMs > kAhitTimerMask) return kAh8MsRange;
    if (reqMs > 0u && (cap & kCapAutoh8) == 0u) return kAh8NoAutoh8;
    if (reqMs > 0u && (hclkdiv & 0xffffu) == 0u) return kAh8Unclocked;
    *outReg = ahitEncodeMs(reqMs);
    return kAh8Ok;
}

constexpr bool ufsAh8WouldAccept(uint32_t cap, uint32_t hclkdiv, uint32_t reqMs) {
    uint32_t ignored = 0u;
    return ufsAh8ValidateAndEncode(cap, hclkdiv, reqMs, &ignored) == kAh8Ok;
}

static_assert(kAh8IdleAhit == 0x0c0au, "PR #89 E3 timer 10 ms -> AHIT 0x0c0a");
static_assert(ahitEncodeMs(10u) == 0x0c0au, "scale=1ms | timer=10");
static_assert(ahitEncodeMs(1u) == 0x0c01u, "legacy 1 ms encoding still valid as a number");
static_assert(ufsAh8WouldAccept(kJedecCapOpd2515, 1u, 10u), "OPD2515 CAP.AUTOH8 + clocked HCLKDIV accepts 10 ms");
static_assert(ufsAh8WouldAccept(kJedecCapOpd2515, 1u, 0u), "disable always accepted when MMIO is live");
static_assert(!ufsAh8WouldAccept(kJedecCapOpd2515, 0u, 10u), "unclocked HCLKDIV rejects enable");
static_assert(!ufsAh8WouldAccept(0xffffffffu, 1u, 10u), "all-ones CAP is a bus fault");
static_assert(!ufsAh8WouldAccept(kJedecCapOpd2515, 1u, 1024u), "timer > 10 bits is rejected, not saturated");
static_assert(!ufsAh8WouldAccept(0u, 1u, 10u), "no AUTOH8 rejects enable");
static_assert(ufsAh8WouldAccept(0u, 1u, 0u), "disable does not require AUTOH8");

// Modeled DBR wait (host tests / Gate C). Production wait is in 0047.
struct Ah8Prog {
    uint8_t  busy;       // 1 = run_cmd_slot must wait
    uint32_t waitMs;
    uint8_t  fail;       // 1 = before-timeout, AHIT must NOT be written
    uint8_t  afterWarn;  // 1 = DBR still set after write; AHIT left as-is
    uint32_t ahitWritten;
};

inline void ah8ProgInit(Ah8Prog &p) {
    memset(&p, 0, sizeof(p));
}

// 1 = idle, ready to write AHIT; 0 = still waiting; -1 = timeout (do not write).
inline int ah8WaitBeforeTick(Ah8Prog &p, uint32_t inflight, uint32_t dbr, uint32_t ucrdy, uint32_t dtMs) {
    p.busy = 1u;
    p.waitMs += dtMs;
    if (inflight == 0u && dbr == 0u && ucrdy != 0u) {
        p.waitMs = 0u;
        return 1;
    }
    if (p.waitMs >= kAh8DbrBeforeTimeoutMs) {
        p.fail = 1u;
        p.busy = 0u;
        return -1;
    }
    return 0;
}

inline void ah8MarkWritten(Ah8Prog &p, uint32_t ahit) {
    p.ahitWritten = ahit;
    p.waitMs = 0u;
}

// 1 = DBR clear after write; 0 = still waiting; 2 = timeout warning (AHIT already written).
inline int ah8WaitAfterTick(Ah8Prog &p, uint32_t dbr, uint32_t dtMs) {
    p.waitMs += dtMs;
    if (dbr == 0u) {
        p.busy = 0u;
        p.waitMs = 0u;
        return 1;
    }
    if (p.waitMs >= kAh8DbrAfterTimeoutMs) {
        p.afterWarn = 1u;
        p.busy = 0u;
        return 2;
    }
    return 0;
}

// s2idle vs connected-idle: never arm both. hold=1 forces AHIT=0 for software UIC.
struct Ah8Want {
    uint32_t wantMs;     // 0 = OFF (default)
    uint8_t  s2idleHold; // 1 while ufsPowerOff has forced AHIT=0
};

inline uint32_t ah8MsForHw(const Ah8Want &w) {
    if (w.s2idleHold) return 0u;
    return w.wantMs;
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
