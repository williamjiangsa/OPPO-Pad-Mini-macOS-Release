// SPDX-License-Identifier: BSD-2-Clause-Patent
// Real-source Mac host unit tests for OPD2515 B5 Deep Sleep & DDR/LLCC policy (Opd2515LpmProto.h).
#include <cstdio>
#include <cstdlib>
#include "Opd2515LpmProto.h"

using namespace opd2515_lpm;

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        std::exit(1); \
    } \
} while (0)

static void testPsciOsiSelection() {
    uint64_t pops[8];
    const uint64_t now = 1000000ULL;
    const uint64_t resCl5 = 9144ULL;
    const uint64_t resSs3 = 10150ULL;
    for (int i = 0; i < 8; ++i) pops[i] = now + 20000ULL;

    // OSI disabled or mode < 2 -> always C4 (1).
    CHECK(selectPsciOsiState(3u, false, true, 0x3fu, 0xc0u, 0xffu, pops, now, resCl5, resSs3) == 1u);
    CHECK(selectPsciOsiState(1u, true,  true, 0x3fu, 0xc0u, 0xffu, pops, now, resCl5, resSs3) == 1u);

    // Partial cluster0 idle -> C4 (not last man!).
    CHECK(selectPsciOsiState(2u, true, false, 0x3fu, 0xc0u, 0x1fu, pops, now, resCl5, resSs3) == 1u);
    // All 6 Perf CPUs idle -> CL5 (2).
    CHECK(selectPsciOsiState(2u, true, false, 0x3fu, 0xc0u, 0x3fu, pops, now, resCl5, resSs3) == 2u);
    // One Perf CPU waking in 5000 us (< 9144 us) -> C4 (1).
    pops[2] = now + 5000ULL;
    CHECK(selectPsciOsiState(2u, true, false, 0x3fu, 0xc0u, 0x3fu, pops, now, resCl5, resSs3) == 1u);
    pops[2] = now + 20000ULL;

    // Cluster1 (Prime, cpu6..7) only -> CL5 when both idle, even if cluster0 awake.
    CHECK(selectPsciOsiState(2u, true, true, 0x3fu, 0xc0u, 0x40u, pops, now, resCl5, resSs3) == 1u);
    CHECK(selectPsciOsiState(2u, true, true, 0x3fu, 0xc0u, 0xc0u, pops, now, resCl5, resSs3) == 2u);

    // Incomplete cluster mask seen (e.g. only 1 prime CPU seen during boot) -> refuse CL5.
    CHECK(selectPsciOsiState(2u, true, true, 0x3fu, 0x40u, 0x40u, pops, now, resCl5, resSs3) == 1u);

    // SS3 requires mode >= 3, all 8 CPUs idle, and min_pop >= 10150 us.
    CHECK(selectPsciOsiState(3u, true, true, 0x3fu, 0xc0u, 0xc0u, pops, now, resCl5, resSs3) == 2u);
    CHECK(selectPsciOsiState(3u, true, true, 0x3fu, 0xc0u, 0xffu, pops, now, resCl5, resSs3) == 3u);
    // One Perf CPU waking in 9500 us (>= CL5, < SS3) -> drops to CL5 (2).
    pops[0] = now + 9500ULL;
    CHECK(selectPsciOsiState(3u, true, true, 0x3fu, 0xc0u, 0xffu, pops, now, resCl5, resSs3) == 2u);
}

static void testDdrFloorsAnd4cc() {
    auto d0 = clampDdrSleepPair(0u);
    CHECK(d0.mcKbps == 0u && d0.shKbps == 0u);
    auto d1 = clampDdrSleepPair(1000000u); // clamped to 2188800 MC0, 4512000 SH0
    CHECK(d1.mcKbps == kDdrMinSleepMcKbps && d1.shKbps == kDdrMinSleepShKbps);
    auto d2 = clampDdrSleepPair(8171875u);
    CHECK(d2.mcKbps == 8171875u && d2.shKbps == 8171875u);

    CHECK(!isLitDdrVoteAllowed(4800000u, 0u)); // refused before SwapEnd
    CHECK(!isLitDdrVoteAllowed(2500000u, 5u)); // refused below min LLCC OPP
    CHECK(isLitDdrVoteAllowed(4512000u, 1u));
    CHECK(isLitDdrVoteAllowed(16500000u, 1u));
    CHECK(!isLitDdrVoteAllowed(99999999u, 1u));

    // 'apss' = 0x73737061 LE
    CHECK(isPrintable4cc(0x73737061u));
    CHECK(isPrintable4cc(0x20726464u)); // 'ddr '
    CHECK(!isPrintable4cc(0u));
    CHECK(!isPrintable4cc(0xffffffffu));
    CHECK(!isPrintable4cc(0x00737061u));
    CHECK(qtimerTicksToMs(19200000ULL) == 1000ULL);
}

static void testSmemSleepStatsCodec() {
    CHECK(kSmemSleepStatsBytes == 32u);
    CHECK(kSmemSleepStatsSlotCount >= 6u);
    CHECK(kSmemSleepStatsApssIndex == 0u);
    CHECK(kSmemSleepStatsSlots[0].item == kSmemSleepItemApss);
    CHECK(kSmemSleepStatsSlots[0].global == 1u);
    CHECK(kSmemSleepItemModem == 605u);
    CHECK(kSmemSleepItemApss == 631u);
    CHECK(kSmemSleepStatsSlots[1].item == 605u && kSmemSleepStatsSlots[1].pid == 1u);
    CHECK(kSmemSleepStatsSlots[4].item == 605u && kSmemSleepStatsSlots[4].pid == 13u); // wpss
    CHECK(kSmemPhys == 0x81d00000ULL && kSmemSize == 0x200000u);

    uint8_t raw[32];
    SmemSleepStats src = {};
    src.version = 1u;
    src.count = 12u;
    src.lastEnteredAt = 19200000ULL * 5ULL;   // 5 s
    src.lastExitedAt  = 19200000ULL * 8ULL;   // 8 s
    src.accumulated   = 19200000ULL * 3ULL;   // 3 s
    smemSleepStatsEncode(raw, src);

    SmemSleepStats dst = {};
    CHECK(!smemSleepStatsDecode(raw, 31u, &dst));
    CHECK(!smemSleepStatsDecode(nullptr, 32u, &dst));
    CHECK(smemSleepStatsDecode(raw, 32u, &dst));
    CHECK(dst.version == 1u && dst.count == 12u);
    CHECK(dst.lastEnteredAt == src.lastEnteredAt);
    CHECK(dst.lastExitedAt == src.lastExitedAt);
    CHECK(dst.accumulated == src.accumulated);
    CHECK(!smemSleepStatsInSleep(dst));
    CHECK(smemSleepStatsLastDurTicks(dst) == 19200000ULL * 3ULL);
    CHECK(qtimerTicksToMs(smemSleepStatsLastDurTicks(dst)) == 3000ULL);
    CHECK(smemSleepStatsAccumAdjusted(dst, 19200000ULL * 100ULL) == src.accumulated);

    // Currently asleep: last_entered > last_exited; Linux adds (now - entered) to accum.
    src.lastEnteredAt = 19200000ULL * 10ULL;
    src.lastExitedAt  = 19200000ULL * 8ULL;
    smemSleepStatsEncode(raw, src);
    CHECK(smemSleepStatsDecode(raw, 32u, &dst));
    CHECK(smemSleepStatsInSleep(dst));
    CHECK(smemSleepStatsLastDurTicks(dst) == 0ULL);
    const uint64_t now = 19200000ULL * 12ULL;
    CHECK(smemSleepStatsAccumAdjusted(dst, now) == src.accumulated + 19200000ULL * 2ULL);
    CHECK(qtimerTicksToMs(smemSleepStatsAccumAdjusted(dst, now) - src.accumulated) == 2000ULL);

    // 4cc stat_type (MMIO-style) still decodes at the same offsets.
    src.version = 0x64736f61u; // 'aosd' LE
    smemSleepStatsEncode(raw, src);
    CHECK(smemSleepStatsDecode(raw, 32u, &dst));
    CHECK(dst.version == 0x64736f61u);
    CHECK(isPrintable4cc(dst.version));

    SmemSleepStats prev = dst;
    SmemSleepStatsDelta d0 = smemSleepStatsDiff(prev, dst);
    CHECK(d0.advanced == 0u && d0.countDelta == 0 && d0.accumDelta == 0ULL);
    dst.count = prev.count + 2u;
    dst.accumulated = prev.accumulated + 19200ULL * 45ULL;
    dst.lastEnteredAt = prev.lastEnteredAt + 1ULL;
    SmemSleepStatsDelta d1 = smemSleepStatsDiff(prev, dst);
    CHECK(d1.advanced == 1u && d1.countDelta == 2 && qtimerTicksToMs(d1.accumDelta) == 45ULL);

    CHECK(smemSleepStatsSlotName(0u)[0] == 'a');
    CHECK(smemSleepStatsSlotName(99u)[0] == 's');
}

int main() {
    testPsciOsiSelection();
    testDdrFloorsAnd4cc();
    testSmemSleepStatsCodec();
    std::printf("lpm_host_test: ALL PASS (3/3 suites)\n");
    return 0;
}
