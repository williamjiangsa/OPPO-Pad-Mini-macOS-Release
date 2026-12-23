// SPDX-License-Identifier: BSD-2-Clause-Patent
// Zero-kernel-dependency protocol & policy core for OPD2515 B5 Deep Sleep (CL5/SS3) & DDR/LLCC scaling.
// Shared directly between Opd2515Lpm.cpp (kernel) and tests/lpm_host_test.cpp (Gate C).
// Verified against capture/live.dts, qcom_lpm.ko, and capture/groundtruth/thermal_power/cmd_db.txt.
#ifndef OPD2515_LPM_PROTO_H
#define OPD2515_LPM_PROTO_H

#include <stdbool.h>
#include <stdint.h>

namespace opd2515_lpm {

// ---------------------------------------------------------------------------
// 1. Hardware read-only sleep-stats addresses (capture/live.dts)
// ---------------------------------------------------------------------------
constexpr uint64_t kRpmhStatsPhys      = 0x0c3f0000ULL; // qcom,rpmh-stats-v4 (size 0x400)
constexpr uint32_t kRpmhStatsSize      = 0x400u;
constexpr uint64_t kCpussSleepPhys     = 0x18870000ULL; // qcom,cpuss-sleep-stats-v6 (size 0x4000)
constexpr uint32_t kCpussSleepSize     = 0x4000u;
constexpr uint64_t kSysPmVxPhys        = 0x0c320000ULL; // qcom,sys-pm-violators (size 0x400)
constexpr uint32_t kSysPmVxSize        = 0x400u;
constexpr uint32_t kQtimerHz           = 19200000u;     // 19.2 MHz always-on arch timer

// ---------------------------------------------------------------------------
// 2. PSCI CPU_SUSPEND OSI state selection (matches 0014-opd2515-psci-cpu-idle.patch)
// ---------------------------------------------------------------------------
constexpr uint32_t kPsciMaxCpus        = 8u;
constexpr uint32_t kPsciStateC4        = 0x00000004u;
constexpr uint32_t kPsciStateCl5       = 0x01000054u; // cluster-pd0 / cluster-pd1 (level 1)
constexpr uint32_t kPsciStateSs3       = 0x0200b354u; // cluster-pd2 (level 2, do NOT OR with CL5!)

constexpr uint32_t kPsciModeWfi        = 0u;
constexpr uint32_t kPsciModeC4         = 1u;
constexpr uint32_t kPsciModeCl5        = 2u; // auto-idle ceiling (SS3 stays manual)
constexpr uint32_t kPsciModeSs3        = 3u;

constexpr uint32_t kResC4PerfUs        = 560u;
constexpr uint32_t kResC4PrimeUs       = 686u;
constexpr uint32_t kResCl5Us           = 9144u;  // capture/live.dts cluster-pd min-residency-us (break-even)
constexpr uint32_t kResSs3Us           = 10150u;

// Stage 7 auto-idle after 75s settle: CL5 allowed, SS3 never auto. `opd-cl5-off=1` stays C4-only.
inline uint32_t psciAutoIdleMode(bool cl5Off) {
    return cl5Off ? kPsciModeC4 : kPsciModeCl5;
}

constexpr uint32_t kCluster0Size       = 6u; // cpu@0..500 (Aff2=0)
constexpr uint32_t kCluster1Size       = 2u; // cpu@10000..10100 (Aff2=1)
constexpr uint32_t kAllCpusSize        = 8u;

static inline uint32_t popcount8(uint32_t m) {
    m &= 0xffu;
    uint32_t c = 0u;
    while (m) { m &= (m - 1u); ++c; }
    return c;
}

static inline uint64_t minPopForMask(uint32_t mask, const uint64_t nextPop[kPsciMaxCpus]) {
    uint64_t best = ~0ULL;
    for (uint32_t i = 0u; i < kPsciMaxCpus; ++i) {
        if ((mask & (1u << i)) != 0u && nextPop[i] < best) {
            best = nextPop[i];
        }
    }
    return best;
}

// Pure OSI last-man decision mirroring 0014-opd2515-psci-cpu-idle.patch.
// Caller has already verified cpu is C4-eligible and added cpu's bit into idleMask.
// Returns 1=C4, 2=CL5, 3=SS3.
static inline uint32_t selectPsciOsiState(uint32_t mode, bool osiEnabled, bool isPrime,
                                          uint32_t cl0Mask, uint32_t cl1Mask, uint32_t idleMask,
                                          const uint64_t nextPop[kPsciMaxCpus], uint64_t nowTicks,
                                          uint64_t resCl5Ticks, uint64_t resSs3Ticks) {
    if (!osiEnabled || mode < 2u) return 1u;
    const uint32_t allMask = (cl0Mask | cl1Mask) & 0xffu;
    if (mode >= 3u && popcount8(allMask) == kAllCpusSize && (idleMask & allMask) == allMask) {
        const uint64_t mp = minPopForMask(allMask, nextPop);
        if (mp > nowTicks && (mp - nowTicks) >= resSs3Ticks) {
            return 3u;
        }
    }
    const uint32_t clMask = isPrime ? (cl1Mask & 0xffu) : (cl0Mask & 0xffu);
    const uint32_t clNeed = isPrime ? kCluster1Size : kCluster0Size;
    if (popcount8(clMask) == clNeed && (idleMask & clMask) == clMask) {
        const uint64_t mp = minPopForMask(clMask, nextPop);
        if (mp > nowTicks && (mp - nowTicks) >= resCl5Ticks) {
            return 2u;
        }
    }
    return 1u;
}

// ---------------------------------------------------------------------------
// 3. DDR / LLCC paired safety floors (live.dts ddr-freq-table / llcc-freq-table)
// ---------------------------------------------------------------------------
constexpr uint32_t kDdrMinLitKbps      = 4512000u;  // LLCC min OPP 282 MHz @ buswidth=16
constexpr uint32_t kDdrMinSleepMcKbps  = 2188800u;  // DDR min OPP 547.2 MHz @ buswidth=4 (Android idle)
constexpr uint32_t kDdrMinSleepShKbps  = 4512000u;  // LLCC min OPP 282 MHz @ buswidth=16
constexpr uint32_t kDdrRestoreKbps     = 16500000u; // safe active high floor (AB=IB)
constexpr uint32_t kDdrMaxKbps         = 20832031u; // matches iceland max

struct DdrVotePair {
    uint32_t mcKbps;
    uint32_t shKbps;
};

// Clamp a requested sleep floor (when display is dark & in DSI ULPS).
// mcKbps == 0 means disabled (returns {0, 0}).
static inline DdrVotePair clampDdrSleepPair(uint32_t reqMcKbps) {
    if (reqMcKbps == 0u) return { 0u, 0u };
    uint32_t mc = reqMcKbps;
    if (mc < kDdrMinSleepMcKbps) mc = kDdrMinSleepMcKbps;
    if (mc > kDdrMaxKbps)        mc = kDdrMaxKbps;
    uint32_t sh = (mc < kDdrMinSleepShKbps) ? kDdrMinSleepShKbps : mc;
    return { mc, sh };
}

static inline bool isLitDdrVoteAllowed(uint32_t reqKbps, uint32_t swapAcceptedCount) {
    return swapAcceptedCount > 0u && reqKbps >= kDdrMinLitKbps && reqKbps <= kDdrMaxKbps;
}

// ---------------------------------------------------------------------------
// 4. rpmh-stats-v4 4CC helper (qcom_stats.c: stat_type is 4 printable ASCII chars)
// ---------------------------------------------------------------------------
static inline bool isPrintable4cc(uint32_t v) {
    if (v == 0u || v == 0xffffffffu) return false;
    for (uint32_t i = 0u; i < 4u; ++i) {
        const uint8_t c = static_cast<uint8_t>((v >> (i * 8u)) & 0xffu);
        if (c < 0x20u || c > 0x7eu) return false;
    }
    return true;
}

static inline uint64_t qtimerTicksToMs(uint64_t ticks) {
    return ticks / 19200ULL;
}

// ---------------------------------------------------------------------------
// 5. SMEM subsystem sleep_stats (Linux qcom_stats.c / OPPO subsystem_sleep_stats.c)
//
// Item IDs are per-subsystem (NOT a single packed array). Layout is the Qualcomm
// 32-byte packed record (LE):
//   u32 version (or 4cc stat_type on MMIO rpmh-stats), u32 count,
//   u64 last_entered_at, u64 last_exited_at, u64 accumulated   (arch-timer ticks)
//
// Lookup table is SM8xxx-generic from mainline qcom_stats.c + OPPO SM8550 vendor
// names. SM8845P canoe occupancy is unverified until a live `lpm sleepstats`;
// missing items print as present=0 (not fatal).
// ---------------------------------------------------------------------------
constexpr uint64_t kSmemPhys               = 0x81d00000ULL; // live.dts qcom,smem (2 MiB)
constexpr uint32_t kSmemSize               = 0x200000u;
constexpr uint32_t kSmemSleepStatsBytes    = 32u;
constexpr uint16_t kSmemSleepItemModem     = 605u;  // also WPSS in pid 13 partition
constexpr uint16_t kSmemSleepItemAdsp      = 606u;
constexpr uint16_t kSmemSleepItemCdsp      = 607u;  // also SOCCP in pid 19
constexpr uint16_t kSmemSleepItemSlpi      = 608u;
constexpr uint16_t kSmemSleepItemGpu       = 609u;
constexpr uint16_t kSmemSleepItemDisplay   = 610u;
constexpr uint16_t kSmemSleepItemIsland    = 613u;
constexpr uint16_t kSmemSleepItemApss      = 631u;
constexpr uint16_t kSmemSleepPidGlobal     = 0xfffeu; // QCOM_SMEM_HOST_GLOBAL

struct SmemSleepStats {
    uint32_t version;        // version_id, or 4cc stat_type
    uint32_t count;
    uint64_t lastEnteredAt;  // CNTVCT / qtimer ticks
    uint64_t lastExitedAt;
    uint64_t accumulated;
};

struct SmemSleepStatsDelta {
    int32_t  countDelta;
    uint64_t accumDelta;     // ticks (unsigned wrap-safe when curr >= prev)
    uint8_t  advanced;       // 1 if count/accum/last_entered moved
    uint8_t  inSleep;        // 1 if curr.lastEnteredAt > curr.lastExitedAt
};

struct SmemSleepStatsSlot {
    const char *name;
    uint16_t    item;
    uint16_t    pid;
    uint8_t     global;      // 1 = prefer GLOBAL/GLOBAL partition
};

static constexpr SmemSleepStatsSlot kSmemSleepStatsSlots[] = {
    { "apss",        kSmemSleepItemApss,    kSmemSleepPidGlobal, 1u },
    { "modem",       kSmemSleepItemModem,   1u,                  0u },
    { "adsp",        kSmemSleepItemAdsp,    2u,                  0u },
    { "cdsp",        kSmemSleepItemCdsp,    5u,                  0u },
    { "wpss",        kSmemSleepItemModem,   13u,                 0u },
    { "soccp",       kSmemSleepItemCdsp,    19u,                 0u },
    { "gpu",         kSmemSleepItemGpu,     0u,                  0u },
    { "display",     kSmemSleepItemDisplay, 0u,                  0u },
    { "slpi",        kSmemSleepItemSlpi,    3u,                  0u },
    { "adsp_island", kSmemSleepItemIsland,  2u,                  0u },
};
constexpr uint32_t kSmemSleepStatsSlotCount =
    static_cast<uint32_t>(sizeof(kSmemSleepStatsSlots) / sizeof(kSmemSleepStatsSlots[0]));
constexpr uint32_t kSmemSleepStatsApssIndex = 0u;

static inline uint32_t smemRdLe32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

static inline uint64_t smemRdLe64(const uint8_t *p) {
    return static_cast<uint64_t>(smemRdLe32(p)) |
           (static_cast<uint64_t>(smemRdLe32(p + 4)) << 32);
}

static inline void smemWrLe32(uint8_t *p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16);
    p[3] = static_cast<uint8_t>(v >> 24);
}

static inline void smemWrLe64(uint8_t *p, uint64_t v) {
    smemWrLe32(p, static_cast<uint32_t>(v));
    smemWrLe32(p + 4, static_cast<uint32_t>(v >> 32));
}

static inline bool smemSleepStatsDecode(const uint8_t *p, uint32_t n, SmemSleepStats *out) {
    if (!p || !out || n < kSmemSleepStatsBytes) return false;
    out->version       = smemRdLe32(p + 0u);
    out->count         = smemRdLe32(p + 4u);
    out->lastEnteredAt = smemRdLe64(p + 8u);
    out->lastExitedAt  = smemRdLe64(p + 16u);
    out->accumulated   = smemRdLe64(p + 24u);
    return true;
}

static inline void smemSleepStatsEncode(uint8_t *p, const SmemSleepStats &s) {
    if (!p) return;
    smemWrLe32(p + 0u, s.version);
    smemWrLe32(p + 4u, s.count);
    smemWrLe64(p + 8u, s.lastEnteredAt);
    smemWrLe64(p + 16u, s.lastExitedAt);
    smemWrLe64(p + 24u, s.accumulated);
}

static inline bool smemSleepStatsInSleep(const SmemSleepStats &s) {
    return s.lastEnteredAt > s.lastExitedAt;
}

// Linux qcom_print_stats: if currently asleep, add (now - last_entered) to accumulated.
static inline uint64_t smemSleepStatsAccumAdjusted(const SmemSleepStats &s, uint64_t nowTicks) {
    uint64_t acc = s.accumulated;
    if (smemSleepStatsInSleep(s) && nowTicks > s.lastEnteredAt) {
        acc += (nowTicks - s.lastEnteredAt);
    }
    return acc;
}

static inline uint64_t smemSleepStatsLastDurTicks(const SmemSleepStats &s) {
    if (s.lastExitedAt >= s.lastEnteredAt) return s.lastExitedAt - s.lastEnteredAt;
    return 0ULL; // still inside a sleep window
}

static inline SmemSleepStatsDelta smemSleepStatsDiff(const SmemSleepStats &prev,
                                                     const SmemSleepStats &curr) {
    SmemSleepStatsDelta d = {};
    d.countDelta = static_cast<int32_t>(curr.count) - static_cast<int32_t>(prev.count);
    d.accumDelta = (curr.accumulated >= prev.accumulated)
                       ? (curr.accumulated - prev.accumulated) : 0ULL;
    d.inSleep = smemSleepStatsInSleep(curr) ? 1u : 0u;
    d.advanced = (curr.count != prev.count ||
                  curr.accumulated != prev.accumulated ||
                  curr.lastEnteredAt != prev.lastEnteredAt) ? 1u : 0u;
    return d;
}

static inline const char *smemSleepStatsSlotName(uint32_t i) {
    return (i < kSmemSleepStatsSlotCount) ? kSmemSleepStatsSlots[i].name : "slot";
}

} // namespace opd2515_lpm

#endif // OPD2515_LPM_PROTO_H
