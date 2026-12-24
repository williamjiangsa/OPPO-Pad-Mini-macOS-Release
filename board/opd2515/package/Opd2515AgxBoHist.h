// SPDX-License-Identifier: BSD-2-Clause-Patent
// GPU-01 / V6: BO size histogram buckets (zero kernel deps).
// Shared by Opd2515AgxAccelerator.cpp and board/opd2515/agx_bo_hist_host_test.cpp.
//
// Edges follow Turnip darwin_size_class() in the 1-2 MiB binade
// (1.00 / 1.25 / 1.50 / 1.75 / 2.00 MiB, turnip-darwin-kmd.patch:813-822)
// so "almost every BO in the 1.5 MiB class" is distinct from "half at 1.0 and
// half at 2.0" — the 1.53-1.54 MiB/BO mean of issue #85 cannot.
// Comparison chain only: no table, no rodata symbol.
#ifndef OPD2515_AGX_BO_HIST_H
#define OPD2515_AGX_BO_HIST_H

#include <stdint.h>

namespace opd2515_agx_hist {

enum { kAgxHistBuckets = 9 };

constexpr uint64_t kAgxHist64K  = 64ull << 10;
constexpr uint64_t kAgxHist256K = 256ull << 10;
constexpr uint64_t kAgxHist1M   = 1024ull << 10;  // 1.00 MiB class
constexpr uint64_t kAgxHist125M = 1280ull << 10;  // 1.25 MiB
constexpr uint64_t kAgxHist150M = 1536ull << 10;  // 1.50 MiB
constexpr uint64_t kAgxHist175M = 1792ull << 10;  // 1.75 MiB
constexpr uint64_t kAgxHist2M   = 2048ull << 10;  // 2.00 MiB
constexpr uint64_t kAgxHist16M  = 16ull << 20;

// Inclusive upper bound → bucket. 0=64K .. 8=plus.
static inline unsigned
agx_hist_bucket(uint64_t bytes)
{
    if (bytes <= kAgxHist64K) return 0u;
    if (bytes <= kAgxHist256K) return 1u;
    if (bytes <= kAgxHist1M) return 2u;
    if (bytes <= kAgxHist125M) return 3u;
    if (bytes <= kAgxHist150M) return 4u;
    if (bytes <= kAgxHist175M) return 5u;
    if (bytes <= kAgxHist2M) return 6u;
    if (bytes <= kAgxHist16M) return 7u;
    return 8u;
}

static inline void
agx_hist_add(uint64_t bytes, uint32_t *hist, uint64_t *histBytes)
{
    const unsigned b = agx_hist_bucket(bytes);
    hist[b] += 1u;
    histBytes[b] += bytes;
}

} // namespace opd2515_agx_hist

#endif // OPD2515_AGX_BO_HIST_H
