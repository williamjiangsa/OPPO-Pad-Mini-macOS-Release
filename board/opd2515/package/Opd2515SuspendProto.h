// SPDX-License-Identifier: BSD-2-Clause-Patent
// Zero-kernel-dependency s2idle sequencer for OPD2515 (Phase C skeleton).
// Shared by Opd2515Suspend.cpp (kernel) and tests/suspend_host_test.cpp (Gate C).
//
// State machine (public states required by the Phase C brief):
//
//   Awake ──begin──► Preparing ──all prepare+off + platform──► Suspended
//                                          │                        │
//                          prepare fail / wake / dry-run            │
//                                          ▼                        │
//                                    Cancelling                      │
//                                          │     skipPlatform=1      │
//                                          │     (n==0 or stub)      │
//                                          │            ▼            ▼
//                                          └────────► Awake ◄── Resuming
//
// skipPlatform: after the last off(), jump to Resuming without enterPlatformSleep
// (fake-sleep full rollback). Used when no drivers are registered or the
// platform hook is still the SS3 stub — so enabling opd-sleep-en cannot hang.
//
// Off order: priority ASC, then registration index ASC (leaves first).
// On / cancel order: reverse of off order among drivers that completed prepare.
#ifndef OPD2515_SUSPEND_PROTO_H
#define OPD2515_SUSPEND_PROTO_H

#include "Opd2515PowerContract.h"

#include <stdint.h>
#include <string.h>

namespace opd2515_suspend {

constexpr uint32_t kMaxDrivers         = 16u;
constexpr uint32_t kFailLog            = 4u;
constexpr uint32_t kDefaultTimeoutMs   = 200u;
constexpr uint32_t kNameCap            = 16u;

enum SuspendState : uint8_t {
    kAwake       = 0,
    kPreparing   = 1,
    kSuspended   = 2,
    kResuming    = 3,
    kCancelling  = 4,
};

inline const char *seqStateName(uint8_t st) {
    switch (st) {
        case kAwake:      return "awake";
        case kPreparing:  return "preparing";
        case kSuspended:  return "suspended";
        case kResuming:   return "resuming";
        case kCancelling: return "cancelling";
        default:          return "?";
    }
}

inline const char *seqEndName(uint8_t reason) {
    switch (reason) {
        case 0: return "slept";
        case 1: return "cancel";
        case 2: return "fail";
        case 3: return "fake";
        default: return "?";
    }
}

// Fake-sleep guard: no registered drivers, or s2idle core still off
// (`s6 sleep on` is what sets platformLive; opd-sleep-en alone does not).
inline uint8_t seqComputeSkipPlatform(uint8_t n, uint8_t platformLive) {
    return (n == 0u || platformLive == 0u) ? 1u : 0u;
}

struct Sequencer {
    uint8_t  state;
    uint8_t  dryRun;
    uint8_t  cancelReq;
    uint8_t  n;
    uint8_t  order[kMaxDrivers];
    uint8_t  prepared;   // # of successful prepare() in off-order
    uint8_t  offed;      // # of successful off() in off-order
    uint8_t  resumed;    // # of on() issued during resume/cancel
    uint8_t  skipPlatform; // 1 = after last off(), Resuming without platform sleep
    uint8_t  endReason;  // 0=slept+resumed, 1=cancelled, 2=failed, 3=fake-sleep rollback
    uint32_t stepTimeoutMs;
    uint32_t failCount;
    Opd2515PowerDriver slot[kMaxDrivers];
    Opd2515SuspendFail lastFail;
    Opd2515SuspendFail failLog[kFailLog];
    uint8_t  failLogN;
    uint64_t (*nowMs)(void *clock);
    void     *clock;
    int      (*enterPlatformSleep)(void *plat);
    void     *plat;
};

inline void seqClearFail(Opd2515SuspendFail &f) {
    f.name[0] = '\0';
    f.phase = kOpdSusPhaseNone;
    f.code  = kOpdSusFailNone;
    f.elapsedMs = 0u;
}

inline void seqCopyName(char dst[kNameCap], const char *src) {
    uint32_t i = 0u;
    if (src) {
        for (; i + 1u < kNameCap && src[i] != '\0'; ++i) dst[i] = src[i];
    }
    dst[i] = '\0';
}

inline uint64_t seqNow(const Sequencer &s) {
    return s.nowMs ? s.nowMs(s.clock) : 0ULL;
}

inline void seqRecordFail(Sequencer &s, const char *name, uint8_t phase, uint8_t code,
                          uint32_t elapsedMs) {
    seqCopyName(s.lastFail.name, name);
    s.lastFail.phase = phase;
    s.lastFail.code  = code;
    s.lastFail.elapsedMs = elapsedMs;
    if (code != kOpdSusFailNone && code != kOpdSusFailCancel) {
        s.failCount++;
    }
    if (s.failLogN < kFailLog) {
        s.failLog[s.failLogN] = s.lastFail;
        s.failLogN++;
    }
}

inline void seqSortOffOrder(Sequencer &s) {
    for (uint8_t i = 0u; i < s.n; ++i) s.order[i] = i;
    for (uint8_t i = 1u; i < s.n; ++i) {
        const uint8_t key = s.order[i];
        uint8_t j = i;
        while (j > 0u) {
            const uint8_t prev = s.order[j - 1u];
            const uint8_t pPrio = s.slot[prev].priority;
            const uint8_t kPrio = s.slot[key].priority;
            if (pPrio < kPrio) break;
            if (pPrio == kPrio && prev < key) break;
            s.order[j] = prev;
            --j;
        }
        s.order[j] = key;
    }
}

inline void seqInit(Sequencer &s, uint64_t (*nowMs)(void *), void *clock, uint32_t timeoutMs) {
    memset(&s, 0, sizeof(s));
    s.state = kAwake;
    s.stepTimeoutMs = timeoutMs ? timeoutMs : kDefaultTimeoutMs;
    s.nowMs = nowMs;
    s.clock = clock;
    seqClearFail(s.lastFail);
}

inline int seqRegister(Sequencer &s, const Opd2515PowerDriver &d) {
    if (s.state != kAwake) return -static_cast<int>(kOpdSusFailBusy);
    if (!d.name || !d.prepare || !d.off || !d.on) return -1;
    if (s.n >= kMaxDrivers) return -1;
    for (uint8_t i = 0u; i < s.n; ++i) {
        if (s.slot[i].name && strcmp(s.slot[i].name, d.name) == 0) return -1;
    }
    s.slot[s.n] = d;
    s.n++;
    seqSortOffOrder(s);
    return 0;
}

inline Opd2515PowerDriver &seqOffSlot(Sequencer &s, uint8_t offIdx) {
    return s.slot[s.order[offIdx]];
}

inline const Opd2515PowerDriver &seqOffSlotC(const Sequencer &s, uint8_t offIdx) {
    return s.slot[s.order[offIdx]];
}

inline void seqRequestCancel(Sequencer &s) {
    s.cancelReq = 1u;
}

inline bool seqShouldAbortBefore(const Sequencer &s, uint8_t /*offIdx*/) {
    // Ops are synchronous: cancel is observed between drivers. canCancel is
    // listed for a future async off() and does not keep going after a wake.
    return s.cancelReq != 0u;
}

struct SeqCall {
    int      opRc;
    uint32_t elapsedMs;
    uint8_t  timedOut;
};

inline SeqCall seqCall(Sequencer &s, int (*fn)(void *), void *ctx) {
    SeqCall c = {};
    const uint64_t t0 = seqNow(s);
    c.opRc = fn ? fn(ctx) : -1;
    const uint64_t t1 = seqNow(s);
    c.elapsedMs = (t1 >= t0) ? static_cast<uint32_t>(t1 - t0) : 0u;
    c.timedOut = (c.elapsedMs > s.stepTimeoutMs) ? 1u : 0u;
    return c;
}

inline int seqFinishCall(Sequencer &s, const Opd2515PowerDriver &d, const SeqCall &c,
                         uint8_t phase, uint8_t failCode) {
    if (c.timedOut) {
        seqRecordFail(s, d.name, phase, kOpdSusFailTimeout, c.elapsedMs);
        return -static_cast<int>(kOpdSusFailTimeout);
    }
    if (c.opRc < 0) {
        seqRecordFail(s, d.name, phase, failCode, c.elapsedMs);
        return c.opRc;
    }
    return 0;
}

inline void seqEnterCancelling(Sequencer &s, uint8_t reason /* 1=cancel 2=fail */) {
    s.state = kCancelling;
    s.resumed = 0u;
    s.endReason = reason;
}

// One driver-sized step. Returns 0 if a step ran or the machine is idle;
// negative if this step recorded a failure (machine still transitions toward Awake).
inline int seqStep(Sequencer &s) {
    switch (s.state) {
        case kAwake:
            return 0;

        case kPreparing: {
            if (s.prepared < s.n) {
                if (seqShouldAbortBefore(s, s.prepared)) {
                    seqEnterCancelling(s, 1u);
                    return 0;
                }
                Opd2515PowerDriver &d = seqOffSlot(s, s.prepared);
                const SeqCall c = seqCall(s, d.prepare, d.ctx);
                if (c.opRc == 0) s.prepared++;
                const int rc = seqFinishCall(s, d, c, kOpdSusPhasePrepare, kOpdSusFailPrepare);
                if (rc == 0) return 0;
                seqEnterCancelling(s, 2u);
                return rc;
            }
            if (s.dryRun) {
                seqEnterCancelling(s, 1u);
                return 0;
            }
            if (s.offed < s.n) {
                if (seqShouldAbortBefore(s, s.offed)) {
                    seqEnterCancelling(s, 1u);
                    return 0;
                }
                Opd2515PowerDriver &d = seqOffSlot(s, s.offed);
                const SeqCall c = seqCall(s, d.off, d.ctx);
                if (c.opRc == 0) s.offed++;
                const int rc = seqFinishCall(s, d, c, kOpdSusPhaseOff, kOpdSusFailOff);
                if (rc == 0) return 0;
                seqEnterCancelling(s, 2u);
                return rc;
            }
            if (s.skipPlatform) {
                // Fake sleep: prepare+off ran; skip the stub platform hook and
                // roll back through on() immediately so this path cannot hang.
                s.state = kResuming;
                s.resumed = 0u;
                s.endReason = 3u;
                return 0;
            }
            s.state = kSuspended;
            return 0;
        }

        case kSuspended: {
            int rc = 0;
            if (s.enterPlatformSleep) {
                const uint64_t t0 = seqNow(s);
                rc = s.enterPlatformSleep(s.plat);
                const uint64_t t1 = seqNow(s);
                const uint32_t elapsed = (t1 >= t0) ? static_cast<uint32_t>(t1 - t0) : 0u;
                if (elapsed > s.stepTimeoutMs) {
                    seqRecordFail(s, "platform", kOpdSusPhasePlatform, kOpdSusFailTimeout, elapsed);
                    rc = -1;
                } else if (rc < 0) {
                    seqRecordFail(s, "platform", kOpdSusPhasePlatform, kOpdSusFailOff, elapsed);
                }
            }
            s.state = kResuming;
            s.resumed = 0u;
            s.endReason = (rc < 0) ? 2u : 0u;
            return (rc < 0) ? rc : 0;
        }

        case kResuming: {
            if (s.resumed >= s.prepared) {
                s.state = kAwake;
                return 0;
            }
            const uint8_t idx = static_cast<uint8_t>(s.prepared - 1u - s.resumed);
            Opd2515PowerDriver &d = seqOffSlot(s, idx);
            const SeqCall c = seqCall(s, d.on, d.ctx);
            const int rc = seqFinishCall(s, d, c, kOpdSusPhaseOn, kOpdSusFailOn);
            s.resumed++; // always count: never stick half-off
            if (s.resumed >= s.prepared) s.state = kAwake;
            return rc;
        }

        case kCancelling: {
            if (s.resumed >= s.prepared) {
                s.state = kAwake;
                return 0;
            }
            const uint8_t idx = static_cast<uint8_t>(s.prepared - 1u - s.resumed);
            Opd2515PowerDriver &d = seqOffSlot(s, idx);
            const SeqCall c = seqCall(s, d.on, d.ctx);
            const int rc = seqFinishCall(s, d, c, kOpdSusPhaseOn, kOpdSusFailOn);
            s.resumed++;
            if (s.resumed >= s.prepared) s.state = kAwake;
            return rc;
        }

        default:
            s.state = kAwake;
            return -1;
    }
}

inline int seqBegin(Sequencer &s, bool dryRun) {
    if (s.state != kAwake) return -static_cast<int>(kOpdSusFailBusy);
    seqClearFail(s.lastFail);
    s.dryRun    = dryRun ? 1u : 0u;
    s.cancelReq = 0u;
    s.prepared  = 0u;
    s.offed     = 0u;
    s.resumed   = 0u;
    s.endReason = 0u;
    seqSortOffOrder(s);
    s.state = kPreparing;
    return 0;
}

// Pump until Awake. 0 = ended Awake without a hard fail (full resume or expected cancel).
// Negative = ended Awake after a recorded failure (prepare/off/timeout). Always Awake on return.
inline int seqRun(Sequencer &s, bool dryRun) {
    const int b = seqBegin(s, dryRun);
    if (b < 0) return b;
    int last = 0;
    uint32_t guard = 0u;
    const uint32_t guardMax = (s.n + 2u) * 4u + 8u;
    while (s.state != kAwake && guard < guardMax) {
        last = seqStep(s);
        ++guard;
    }
    if (s.state != kAwake) {
        seqRecordFail(s, "sequencer", kOpdSusPhaseNone, kOpdSusFailBusy, 0u);
        s.state = kAwake;
        return -1;
    }
    if (s.endReason == 2u) return last < 0 ? last : -1;
    return 0;
}

} // namespace opd2515_suspend

#endif // OPD2515_SUSPEND_PROTO_H
