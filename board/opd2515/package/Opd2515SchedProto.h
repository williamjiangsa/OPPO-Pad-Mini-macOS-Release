// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// Opd2515SchedProto.h - host-verifiable model of the OPD2515 (SM8845P / Alor)
// XNU sched_edge AMP core-cluster placement policy.
//
// Single source of truth for the decision table implemented in-kernel by
//   board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch
//     - sched_edge_clutch_bucket_group_preferred_pset()  -> preferredPsetId()
//     - sched_edge_cpu_init_completed() edge matrix       -> edgeFor()
// and switched at runtime by
//   board/opd2515/patches/xnu/0043-opd2515-sched-bg-no-prime-sysctl.patch
//     - sysctl kern.opd2515_sched_bg_no_prime             -> AmpPolicy::bgNoPrime
//
// Consumers:
//   - tests/sched_amp_host_test.cpp (Gate C Mac host ASan+UBSan real-source tests)
//
// Topology (capture/live.dts): 6x Perf cpu0..5 @ 3.32 GHz form the E-cluster
// (pset 0, also sched_boot_pset); 2x Prime cpu6..7 @ 3.80 GHz form the P-cluster
// (pset 1). HAS_CLUSTER stays undefined; there is no M-cluster on SM8845P.
#pragma once

#include <cstdint>

namespace opd2515_sched {

// Mirrors XNU osfmk/kern/sched.h `sched_bucket_t`. The numeric order matters:
// every policy predicate below is expressed as a >= / <= comparison on it.
enum SchedBucket : uint32_t {
    kBucketFixpri = 0u,  // TH_BUCKET_FIXPRI      - RT / TH_MODE_FIXED
    kBucketFg     = 1u,  // TH_BUCKET_SHARE_FG    - QOS_CLASS_USER_INTERACTIVE
    kBucketIn     = 2u,  // TH_BUCKET_SHARE_IN    - QOS_CLASS_USER_INITIATED
    kBucketDf     = 3u,  // TH_BUCKET_SHARE_DF    - QOS_CLASS_DEFAULT / unspecified
    kBucketUt     = 4u,  // TH_BUCKET_SHARE_UT    - QOS_CLASS_UTILITY
    kBucketBg     = 5u,  // TH_BUCKET_SHARE_BG    - QOS_CLASS_BACKGROUND / DARWIN_BG
    kBucketMax    = 6u,  // TH_BUCKET_SCHED_MAX
};

// Mirrors XNU `pset_cluster_type_t` for the two clusters that exist here.
enum PsetType : uint32_t {
    kPsetE = 0u,  // PSET_AMP_E - 6x Perf cpu0..5 (efficiency cluster for this board)
    kPsetP = 1u,  // PSET_AMP_P - 2x Prime cpu6..7
};

// thread_group_get_id() well-known ids.
inline constexpr uint64_t kTgSystem     = 0u;  // kernel_task / tg_system
inline constexpr uint64_t kTgBackground = 1u;  // tg_background

inline constexpr uint32_t kPsetIdE       = 0u;  // == sched_boot_pset->pset_id
inline constexpr uint32_t kPsetIdP       = 1u;
inline constexpr uint32_t kPsetIdInvalid = 0xffffffffu;  // PSET_ID_INVALID

// Live policy state. Defaults match a stock boot with no boot-args overriding
// anything, observed after sched_edge_cpu_init_completed() has published the
// Edge matrix (ampReady / bgReady).
struct AmpPolicy {
    uint32_t ampMode   = 1u;          // boot-arg opd2515_amp_mode
    uint32_t bgNoPrime = 1u;          // boot-arg opd2515_bg_no_prime / sysctl
    bool     ampReady  = true;        // opd2515_amp_ready
    bool     bgReady   = true;        // opd2515_bg_ready
    uint32_t pPsetId   = kPsetIdP;    // opd2515_p_pset_id
};

// "Low QoS" == the classes that requirement T4.4 forbids on Prime: QoS utility,
// QoS background/DARWIN_BG (by bucket), plus anything in tg_background whatever
// its bucket (a background thread group that owns a FIXPRI thread included).
inline bool
isLowQos(uint32_t bucket, uint64_t tgId)
{
    return bucket >= kBucketUt || tgId == kTgBackground;
}

// Model of sched_edge_clutch_bucket_group_preferred_pset().
// `stockPsetId` is the value XNU would have returned from scbg_preferred_pset;
// without Apple CLPC that is always sched_boot_pset, but it is a parameter here
// so the pre-`ready` boot window can be asserted explicitly.
//
// Postcondition: the result is always a valid pset id. The policy can only ever
// steer a thread towards E, never refuse to place it, so no runnable thread can
// be dropped or stranded without a run queue.
inline uint32_t
preferredPsetId(const AmpPolicy &p, uint32_t bucket, uint64_t tgId,
                uint32_t stockPsetId = kPsetIdE)
{
    const bool bgLive  = (p.bgNoPrime != 0u) && p.bgReady;
    const bool ampLive = (p.ampMode != 0u) && p.ampReady;

    if (bgLive || ampLive) {
        // Policy A - background/utility never prefers Prime. Evaluated first and
        // independently of ampMode so the AMP rollback (opd2515_amp_mode=0) cannot
        // silently re-open Prime to background work.
        if (bgLive && isLowQos(bucket, tgId)) {
            return kPsetIdE;
        }
        // Policy B - AMP stratification (shipped in 0033).
        if (ampLive) {
            if (bucket >= kBucketDf || tgId == kTgBackground ||
                (bucket == kBucketFixpri && tgId == kTgSystem)) {
                return kPsetIdE;
            }
            return (p.pPsetId != kPsetIdInvalid) ? p.pPsetId : kPsetIdE;
        }
    }
    return stockPsetId;
}

// Model of XNU `sched_clutch_edge`. `migrationAllowed` gates spill/rebalance from
// src to dst, `stealAllowed` gates an idle dst CPU pulling a thread off src.
struct Edge {
    uint16_t weight;            // load delta required before migrating (0 = unconditional)
    bool     migrationAllowed;
    bool     stealAllowed;
};

inline constexpr uint16_t kWeightedSpillWeight = 64u;  // stock load-gated threshold
inline constexpr Edge kNoSpill{0u, false, false};
inline constexpr Edge kWeightedSpill{kWeightedSpillWeight, true, true};
inline constexpr Edge kFreeSpill{0u, true, true};

// Model of the per-(src, dst, bucket) Edge matrix built in
// sched_edge_cpu_init_completed().
inline Edge
edgeFor(const AmpPolicy &p, PsetType src, PsetType dst, uint32_t bucket)
{
    // Stock edge_config_defaults[][] for an AMP E/P pair.
    Edge e = kFreeSpill;                       // X -> X
    if (src == kPsetP && dst == kPsetE) {
        e = kWeightedSpill;                    // P -> E
    } else if (src == kPsetE && dst == kPsetP) {
        e = kNoSpill;                          // E -> P
    }

    // opd2515_amp_mode=0: symmetric free spill across all 8 cores.
    if (p.ampMode == 0u && src != dst) {
        e = kFreeSpill;
    }
    // opd2515_amp_mode!=0: let FIXPRI..DF scale out onto Prime under load.
    if (p.ampMode != 0u && src == kPsetE && dst == kPsetP && bucket <= kBucketDf) {
        e = kWeightedSpill;
    }

    // Policy A hard gate, applied last so it survives the ampMode=0 rollback.
    if (p.bgNoPrime != 0u && bucket >= kBucketUt) {
        if (src == kPsetE && dst == kPsetP) {
            e = kNoSpill;     // no migration and no steal of UT/BG onto Prime
        } else if (src == kPsetP && dst == kPsetE) {
            e = kFreeSpill;   // anti-stranding: always allow UT/BG back down to E
        }
    }
    return e;
}

// True iff a thread of (bucket, tgId) can end up executing on the Prime cluster:
// either because it prefers Prime, or because the E->P edge for its bucket still
// permits a spill/steal onto Prime.
inline bool
mayReachPrime(const AmpPolicy &p, uint32_t bucket, uint64_t tgId,
              uint32_t stockPsetId = kPsetIdE)
{
    if (preferredPsetId(p, bucket, tgId, stockPsetId) == kPsetIdP) {
        return true;
    }
    return edgeFor(p, kPsetE, kPsetP, bucket).migrationAllowed;
}

// True iff a thread already resident on Prime (e.g. enqueued at FG/IN QoS and then
// demoted to UT/BG) is unconditionally allowed back down to the E cluster.
inline bool
canLeavePrimeFreely(const AmpPolicy &p, uint32_t bucket)
{
    const Edge e = edgeFor(p, kPsetP, kPsetE, bucket);
    return e.migrationAllowed && e.stealAllowed && e.weight == 0u;
}

} // namespace opd2515_sched
