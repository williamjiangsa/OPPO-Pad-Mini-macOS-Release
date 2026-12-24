// SPDX-License-Identifier: BSD-2-Clause-Patent
// Zero-kernel GPU hang/recovery state machine for OPD2515 (Adreno 829 / SM8845P).
//
// Adapted from onepluspad A830Recovery.h (MIT) *control flow only*.
// Register offsets used here are this tree's Opd2515Gen8Regs.h / GpuProbe
// (A829). SM8750/A830 board constants are not copied. GX-side GBIF halt
// *value* is TODO(E1): local coreDown only does client+arb (kGbifClientHalt/
// kGbifArbHalt from Opd2515GpuProbe.cpp).
//
// Shared by Opd2515AgxAccelerator.cpp and board/opd2515/agx_recovery_host_test.cpp.
#ifndef OPD2515_AGX_RECOVERY_PROTO_H
#define OPD2515_AGX_RECOVERY_PROTO_H

#include "Opd2515Gen8Regs.h"

#include <stdint.h>
#include <string.h>

namespace opd2515_agx_rec {

using opd2515_gen8::RBBM_INT_0_MASK;
using opd2515_gen8::RBBM_INT_0_STATUS;
using opd2515_gen8::GBIF_HALT;
using opd2515_gen8::GBIF_HALT_ACK;
using opd2515_gen8::RBBM_GBIF_HALT;

// Hot-Toggle: recovery path and inject sysctls are inert until enabled.
constexpr uint8_t kRecoveryDefaultOn = 0u;

// Linux msm (A830Recovery.h:97-101): 250 ms probe, 500 ms no-progress hang.
constexpr uint32_t kWdPeriodMs = 250u;
constexpr uint32_t kWdLimitMs  = 500u;
constexpr uint32_t kWdProgressRetries = 3u;

// Local GBIF halt bits (Opd2515GpuProbe.cpp coreDown). Not SM8750 copies.
constexpr uint32_t kGbifClientHalt = 1u << 0;
constexpr uint32_t kGbifArbHalt    = 1u << 1;
constexpr uint32_t kGbifTimeoutUs  = 100000u;

enum Gate : uint8_t {
    kGateOpen       = 0u,
    kGateRecovering = 1u,
    kGateLost       = 2u,
};

enum Cause : uint8_t {
    kCauseNone     = 0u,
    kCauseHang     = 1u,  // RBBM hang / injected CP hang
    kCauseCpHw     = 2u,
    kCauseWatchdog = 3u,
    kCauseGmu      = 4u,  // driver-owned; no client blame
    kCauseSmmu     = 5u,  // page fault: punish one connection, no global reset
};

enum Step : uint8_t {
    kStepGate       = 0u,  // 1. close submissions / new connections
    kStepIrqMask    = 1u,  // 2. RBBM_INT_0_MASK = 0
    kStepSnapshot   = 2u,  // 3. capture status
    kStepGbifHalt   = 3u,  // 4. GBIF halt (local bits)
    kStepGmuOff     = 4u,  // 5. GMU/SQE off (existing coreDown)
    kStepFwReload   = 5u,  // 6. firmware reload — TODO(E1) Zap resident
    kStepHwInit     = 6u,  // 7. hw_init + empty ring
    kStepResume     = 7u,  // 8. resume (ZAP stays; no SCMI RX)
    kStepFenceWake  = 8u,  // 9. wake fence waiters
    kStepIrqRestore = 9u,  // 10. restore IRQs
    kStepGateOpen   = 10u, // 11. open gate
    kStepCount      = 11u,
};

enum Inject : uint8_t {
    kInjectNone     = 0u,
    kInjectWatchdog = 1u,
    kInjectHang     = 2u,
};

constexpr uint32_t kMaxJobs = 16u;
constexpr uint32_t kPlanUnavailable = 0xffffffffu;

inline bool
causeBlamesClient(uint8_t cause)
{
    return cause == kCauseHang || cause == kCauseCpHw || cause == kCauseWatchdog;
}

inline bool
causeIsHangClass(uint8_t cause)
{
    return causeBlamesClient(cause) || cause == kCauseGmu;
}

inline bool
causeIsSmmuOnly(uint8_t cause)
{
    return cause == kCauseSmmu;
}

inline uint8_t
parseFaultTestWrite(int value)
{
    if (value == 1) return kInjectWatchdog;
    if (value == 2) return kInjectHang;
    return kInjectNone;
}

inline uint8_t
injectToCause(uint8_t inj)
{
    if (inj == kInjectWatchdog) return kCauseWatchdog;
    if (inj == kInjectHang)     return kCauseHang;
    return kCauseNone;
}

// fault_hold: pid must be a real userspace pid (>1). 0/1 refused (like oneplus).
inline bool
faultHoldPidOk(int pid)
{
    return pid > 1;
}

inline bool
isRenderServerName(const char *name)
{
    return name != nullptr && strcmp(name, "WindowServer") == 0;
}

struct Job {
    uint32_t fence;
    uint32_t conn;     // connection id (space_ or index)
    int      pid;
    uint8_t  inflight;
    uint8_t  render;   // WindowServer
};

struct Plan {
    uint8_t  global;         // 1 = hang-class full recover; 0 = SMMU one-conn
    uint32_t culpritConn;
    uint32_t culpritFence;
    uint32_t restart;
    uint32_t failed;
    uint32_t replayN;
    uint32_t replayFence[kMaxJobs];
    uint32_t replayConn[kMaxJobs];
};

// SMMU page fault: only the FAR owner is failed. Innocent jobs stay inflight.
inline void
planSmmu(Plan &p, uint32_t ownerConn)
{
    p = {};
    p.global = 0u;
    p.culpritConn = ownerConn;
    p.failed = 1u;
}

// Hang-class: retire fence<=completed; blame the first inflight after that
// (client causes only); replay the rest. WindowServer jobs are never the
// culprit if another inflight job exists.
inline uint32_t
planHang(Plan &p, const Job *jobs, uint32_t n, uint32_t completed, uint8_t cause)
{
    p = {};
    p.global = 1u;
    if (jobs == nullptr) return kPlanUnavailable;
    uint32_t firstAfter = 0xffffffffu;
    uint32_t firstAfterConn = 0u;
    uint32_t firstAfterRender = 0u;
    uint32_t altFence = 0xffffffffu;
    uint32_t altConn = 0u;

    for (uint32_t i = 0u; i < n && i < kMaxJobs; ++i) {
        if (!jobs[i].inflight) continue;
        if (jobs[i].fence <= completed) continue;
        if (jobs[i].fence < firstAfter) {
            altFence = firstAfter;
            altConn = firstAfterConn;
            firstAfter = jobs[i].fence;
            firstAfterConn = jobs[i].conn;
            firstAfterRender = jobs[i].render;
        } else if (jobs[i].fence < altFence) {
            altFence = jobs[i].fence;
            altConn = jobs[i].conn;
        }
    }

    uint32_t skipFence = 0u;
    uint32_t skipConn = 0u;
    if (causeBlamesClient(cause) && firstAfter != 0xffffffffu) {
        if (firstAfterRender && altFence != 0xffffffffu) {
            skipFence = altFence;
            skipConn = altConn;
        } else {
            skipFence = firstAfter;
            skipConn = firstAfterConn;
        }
        p.culpritFence = skipFence;
        p.culpritConn = skipConn;
        p.restart = skipFence;
        p.failed = 1u;
    } else {
        p.restart = completed;
    }

    for (uint32_t i = 0u; i < n && i < kMaxJobs; ++i) {
        if (!jobs[i].inflight) continue;
        if (jobs[i].fence <= completed) continue;
        if (p.failed && jobs[i].fence == skipFence && jobs[i].conn == skipConn) continue;
        p.replayFence[p.replayN] = jobs[i].fence;
        p.replayConn[p.replayN] = jobs[i].conn;
        p.replayN++;
    }
    return p.failed;
}

inline bool
jobKeptMapped(uint8_t recoveryOn, uint8_t idle)
{
    // Red line: never release in-use resources. Hang + recovery keeps maps.
    // Hang + recovery off keeps the historical leak (wired, slots cleared).
    if (idle) return false;
    return recoveryOn != 0u;
}

inline bool
mayReleaseBo(uint8_t recoveryOn, uint8_t idle, uint8_t inUse)
{
    (void)recoveryOn;
    if (inUse && !idle) return false;
    return idle != 0u;
}

struct Wd {
    uint32_t fence;
    uint32_t rptr;
    uint32_t retries;
    uint64_t lastProgressNs;
    uint8_t  armed;
};

inline bool
wdTick(Wd &wd, uint64_t nowNs, uint32_t retired, uint32_t submitted,
       uint32_t rptr, uint8_t workInFlight)
{
    if (!workInFlight || retired == submitted) {
        wd.armed = 0u;
        return false;
    }
    if (!wd.armed || retired != wd.fence) {
        wd.armed = 1u;
        wd.fence = retired;
        wd.rptr = rptr;
        wd.retries = 0u;
        wd.lastProgressNs = nowNs;
        return false;
    }
    if (rptr != wd.rptr && wd.retries < kWdProgressRetries) {
        wd.rptr = rptr;
        wd.lastProgressNs = nowNs;
        wd.retries++;
        return false;
    }
    wd.rptr = rptr;
    if (nowNs - wd.lastProgressNs < (uint64_t)kWdLimitMs * 1000000ull) return false;
    wd.armed = 0u;
    wd.retries = 0u;
    return true;
}

struct Machine {
    uint8_t  enabled;   // sysctl gpu_recovery
    uint8_t  gate;
    uint8_t  step;
    uint8_t  lost;
    uint8_t  lastCause;
    uint32_t reports;
    uint32_t recoveries;
    uint32_t failures;
    uint32_t smmuPunish;
    uint32_t tests;
    uint32_t holds;
    int      holdPid;
    Wd       wd;
};

inline void
machineInit(Machine &m)
{
    m = {};
    m.enabled = kRecoveryDefaultOn;
    m.gate = kGateOpen;
}

// Advance one of the 11 hang-class steps. Hardware ops are hooks; missing
// hook on a required step fails the machine (permanent lost) except E1
// firmware reload which is skipped when zapResident.
struct HwOps {
    int (*irqMask)(void *);
    int (*snapshot)(void *);
    int (*gbifHalt)(void *);
    int (*gmuOff)(void *);
    int (*fwReload)(void *);
    int (*hwInit)(void *);
    int (*resume)(void *);
    int (*fenceWake)(void *);
    int (*irqRestore)(void *);
    uint8_t zapResident;
    void *ctx;
};

inline int
runHook(int (*fn)(void *), void *ctx, uint8_t optional)
{
    if (fn == nullptr) return optional ? 0 : -1;
    return fn(ctx);
}

inline int
stepHang(Machine &m, const HwOps &ops)
{
    if (!m.enabled) return -2; // Hot-Toggle: refuse to run
    if (m.lost) return -1;
    int rc = 0;
    switch (m.step) {
    case kStepGate:
        m.gate = kGateRecovering;
        break;
    case kStepIrqMask:
        rc = runHook(ops.irqMask, ops.ctx, 0);
        break;
    case kStepSnapshot:
        rc = runHook(ops.snapshot, ops.ctx, 1);
        break;
    case kStepGbifHalt:
        rc = runHook(ops.gbifHalt, ops.ctx, 0);
        break;
    case kStepGmuOff:
        rc = runHook(ops.gmuOff, ops.ctx, 0);
        break;
    case kStepFwReload:
        rc = ops.zapResident ? 0 : runHook(ops.fwReload, ops.ctx, 1);
        break;
    case kStepHwInit:
        rc = runHook(ops.hwInit, ops.ctx, 0);
        break;
    case kStepResume:
        rc = runHook(ops.resume, ops.ctx, 1);
        break;
    case kStepFenceWake:
        rc = runHook(ops.fenceWake, ops.ctx, 1);
        break;
    case kStepIrqRestore:
        rc = runHook(ops.irqRestore, ops.ctx, 0);
        break;
    case kStepGateOpen:
        m.gate = kGateOpen;
        m.recoveries++;
        m.step = 0;
        return 1; // done
    default:
        return -1;
    }
    if (rc != 0) {
        m.lost = 1u;
        m.gate = kGateLost;
        m.failures++;
        return -1;
    }
    m.step++;
    return 0;
}

inline int
recoverHang(Machine &m, const HwOps &ops, uint8_t cause)
{
    if (!m.enabled) return -2;
    if (causeIsSmmuOnly(cause)) {
        m.smmuPunish++;
        m.reports++;
        m.lastCause = cause;
        return 0; // no global walk
    }
    m.reports++;
    m.lastCause = cause;
    m.step = kStepGate;
    m.lost = 0u;
    for (uint32_t i = 0u; i < 16u; ++i) {
        const int s = stepHang(m, ops);
        if (s < 0) return s;
        if (s > 0) return 0;
    }
    m.lost = 1u;
    m.gate = kGateLost;
    m.failures++;
    return -1;
}

static_assert(kRecoveryDefaultOn == 0u, "Hot-Toggle: recovery default OFF");
static_assert(kStepCount == 11u, "11-step recover");
static_assert(kWdPeriodMs == 250u && kWdLimitMs == 500u, "Linux msm hangcheck");
static_assert(RBBM_INT_0_MASK == 0x00062u, "local A829 dword offset");
static_assert(GBIF_HALT == 0x03c45u && GBIF_HALT_ACK == 0x03c46u, "local A829 GBIF");
static_assert(kGbifClientHalt == 1u && kGbifArbHalt == 2u, "local coreDown bits");

} // namespace opd2515_agx_rec

#endif
