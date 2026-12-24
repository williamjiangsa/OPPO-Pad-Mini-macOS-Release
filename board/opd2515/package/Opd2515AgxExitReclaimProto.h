// SPDX-License-Identifier: BSD-2-Clause-Patent
// Zero-kernel GPU-03 exit reclaim policy (T7.1 own/leak).
// Shared by Opd2515AgxAccelerator.cpp and board/opd2515/agx_exit_reclaim_host_test.cpp.
//
// Correctness fix: default ON. Escape: kern.opd2515.gpu_exit_reclaim=0 (legacy leak).
// Reuses GPU-06 mayReleaseBo / jobKeptMapped — never free in-use BOs.
#ifndef OPD2515_AGX_EXIT_RECLAIM_PROTO_H
#define OPD2515_AGX_EXIT_RECLAIM_PROTO_H

#include "Opd2515AgxRecoveryProto.h"

#include <stdint.h>

namespace opd2515_agx_exit {

using opd2515_agx_rec::mayReleaseBo;
using opd2515_agx_rec::jobKeptMapped;

// Not a power feature: reclaim on process death is always the right default.
constexpr uint8_t kExitReclaimDefaultOn = 1u;

enum ExitAction : uint8_t {
    kExitReleaseIdle  = 0u, // fence done: unmap + free now; leak unchanged; own → 0
    kExitDeferPending = 1u, // fence live: transfer to kernel list; leak unchanged
    kExitLeakLegacy   = 2u, // reclaim OFF: historical wired leak (T7.1 leak+=)
    kExitKeepMapped   = 3u, // GPU-06 hang keep-mapped on a still-live connection
};

inline uint8_t
parseExitReclaimWrite(int value)
{
    if (value == 0) return 0u;
    if (value == 1) return 1u;
    return 0xffu; // EINVAL
}

// closing: clientClose/free (must dispose the UC). !closing: stop() / GPU down.
inline uint8_t
exitAction(uint8_t reclaimOn, uint8_t recoveryOn, uint8_t idle, uint8_t closing)
{
    if (idle) return kExitReleaseIdle;
    if (!closing) {
        return jobKeptMapped(recoveryOn, idle) ? kExitKeepMapped : kExitLeakLegacy;
    }
    if (reclaimOn) return kExitDeferPending;
    return kExitLeakLegacy;
}

inline uint8_t
mayReleaseNow(uint8_t act)
{
    return (act == kExitReleaseIdle) ? 1u : 0u;
}

// T7.1 snapshot: live own, lifetime leak, kernel-owned deferred (not yet leak).
struct T71Snap {
    uint64_t own;
    uint64_t leak;
    uint64_t deferred;
    uint32_t leakBos;
    uint32_t defBos;
};

inline void
applyExit(T71Snap &s, uint8_t act, uint64_t bytes, uint32_t bos)
{
    if (act == kExitReleaseIdle) {
        s.own = 0;
        return;
    }
    if (act == kExitDeferPending) {
        s.own = 0;
        s.deferred += bytes;
        s.defBos += bos;
        return;
    }
    if (act == kExitLeakLegacy) {
        s.own = 0;
        s.leak += bytes;
        s.leakBos += bos;
        return;
    }
    // KeepMapped: own stays on the live connection; leak unchanged.
}

inline void
applyDeferDone(T71Snap &s, uint64_t bytes, uint32_t bos)
{
    if (s.deferred >= bytes) s.deferred -= bytes;
    else s.deferred = 0;
    if (s.defBos >= bos) s.defBos -= bos;
    else s.defBos = 0;
    s.own = 0;
}

inline uint8_t
t71ExitClean(const T71Snap &s)
{
    return (s.own == 0 && s.leak == 0 && s.deferred == 0 && s.leakBos == 0 && s.defBos == 0) ? 1u : 0u;
}

static_assert(kExitReclaimDefaultOn == 1u, "exit reclaim is a correctness default");

} // namespace opd2515_agx_exit

#endif
