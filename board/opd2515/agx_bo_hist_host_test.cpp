// SPDX-License-Identifier: BSD-2-Clause-Patent
// GPU-01 / V6 BO size histogram (board/, not tests/).
// Bucket edges vs Turnip darwin_size_class() (GPU-01-RCA.md §6.1 / §6.2).
// Compile (also Gate C):
//   clang++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined \
//     -I board/opd2515/package -o /tmp/agx_bo_hist_host_test \
//     board/opd2515/agx_bo_hist_host_test.cpp
#include "Opd2515AgxBoHist.h"

#include <cstdio>

using namespace opd2515_agx_hist;

static int gFail;

static void expect(bool ok, const char *msg)
{
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        gFail++;
    }
}

// Independent authority: GPU-01-RCA.md §6.1 quotes turnip-darwin-kmd.patch:813-822.
// Not copied from agx_hist_bucket — used as expected vectors.
static uint64_t darwin_size_class(uint64_t size)
{
    size = (size + 4095ull) & ~4095ull;
    if (size <= 16384ull) return size;
    const uint64_t step = (1ull << (63 - __builtin_clzll(size - 1ull))) / 4ull;
    return ((size + step - 1ull) / step) * step;
}

static void testInclusiveEdges()
{
    expect(kAgxHistBuckets == 9, "9 buckets");
    expect(agx_hist_bucket(0) == 0u, "0 → 64K");
    expect(agx_hist_bucket(kAgxHist64K) == 0u, "64K inclusive");
    expect(agx_hist_bucket(kAgxHist64K + 1u) == 1u, "64K+1 → 256K");
    expect(agx_hist_bucket(kAgxHist256K) == 1u, "256K inclusive");
    expect(agx_hist_bucket(kAgxHist256K + 1u) == 2u, "256K+1 → 1M");
    expect(agx_hist_bucket(kAgxHist1M) == 2u, "1.00 MiB → 1M");
    expect(agx_hist_bucket(kAgxHist1M + 1u) == 3u, "1M+1 → 1.25M");
    expect(agx_hist_bucket(kAgxHist125M) == 3u, "1.25 MiB");
    expect(agx_hist_bucket(kAgxHist125M + 1u) == 4u, "1.25M+1 → 1.5M");
    expect(agx_hist_bucket(kAgxHist150M) == 4u, "1.50 MiB");
    expect(agx_hist_bucket(kAgxHist150M + 1u) == 5u, "1.5M+1 → 1.75M");
    expect(agx_hist_bucket(kAgxHist175M) == 5u, "1.75 MiB");
    expect(agx_hist_bucket(kAgxHist175M + 1u) == 6u, "1.75M+1 → 2M");
    expect(agx_hist_bucket(kAgxHist2M) == 6u, "2.00 MiB");
    expect(agx_hist_bucket(kAgxHist2M + 1u) == 7u, "2M+1 → 16M");
    expect(agx_hist_bucket(kAgxHist16M) == 7u, "16 MiB inclusive");
    expect(agx_hist_bucket(kAgxHist16M + 1u) == 8u, ">16 MiB");
}

static void testTurnipBinadeDistinct()
{
    const uint64_t c100 = darwin_size_class(1024ull << 10);
    const uint64_t c125 = darwin_size_class((1024ull << 10) + 4096ull);
    const uint64_t c150 = darwin_size_class((1280ull << 10) + 4096ull);
    const uint64_t c175 = darwin_size_class((1536ull << 10) + 4096ull);
    const uint64_t c200 = darwin_size_class((1792ull << 10) + 4096ull);
    expect(c100 == kAgxHist1M && c125 == kAgxHist125M && c150 == kAgxHist150M &&
               c175 == kAgxHist175M && c200 == kAgxHist2M,
           "Turnip classes 1.00/1.25/1.50/1.75/2.00 MiB");
    const unsigned b100 = agx_hist_bucket(c100);
    const unsigned b125 = agx_hist_bucket(c125);
    const unsigned b150 = agx_hist_bucket(c150);
    const unsigned b175 = agx_hist_bucket(c175);
    const unsigned b200 = agx_hist_bucket(c200);
    expect(b125 == 3u && b150 == 4u && b175 == 5u && b200 == 6u,
           "1–2 MiB binade → 4 distinct buckets 1.25/1.50/1.75/2.00");
    expect(b100 == 2u, "1.00 MiB class sits in the 1M bucket");
    expect(b125 != b150 && b150 != b175 && b175 != b200 && b125 != b200,
           "no collapse of the 1–2 MiB grid (OnePlus 5-bin would)");
}

static void testMeanAmbiguity()
{
    // #85 mean ~1.53 MiB/BO: H-A all 1.5-class vs H-B half 1.0 + half 2.0.
    uint32_t histA[kAgxHistBuckets] = {};
    uint64_t bytesA[kAgxHistBuckets] = {};
    uint32_t histB[kAgxHistBuckets] = {};
    uint64_t bytesB[kAgxHistBuckets] = {};
    const uint32_t n = 206u;
    for (uint32_t i = 0; i < n; i++) {
        agx_hist_add(kAgxHist150M, histA, bytesA);
    }
    for (uint32_t i = 0; i < n / 2u; i++) {
        agx_hist_add(kAgxHist1M, histB, bytesB);
        agx_hist_add(kAgxHist2M, histB, bytesB);
    }
    expect(histA[4] == n && histA[2] == 0 && histA[6] == 0, "H-A mass in 1.5M");
    expect(histB[2] == n / 2u && histB[6] == n / 2u && histB[4] == 0, "H-B 1.0/2.0 split");
    const uint64_t meanA = bytesA[4] / n;
    const uint64_t meanB = (bytesB[2] + bytesB[6]) / n;
    expect(meanA == kAgxHist150M, "H-A mean 1.50 MiB");
    expect(meanB == ((kAgxHist1M + kAgxHist2M) / 2u), "H-B mean 1.50 MiB");
    expect(meanA == meanB, "means collide; histogram does not");
}

int main()
{
    testInclusiveEdges();
    testTurnipBinadeDistinct();
    testMeanAmbiguity();
    if (gFail) {
        std::fprintf(stderr, "FAIL: agx_bo_hist_host_test (%d)\n", gFail);
        return 1;
    }
    std::printf("PASS: agx_bo_hist_host_test (edges + 1.25/1.50/1.75/2.00 distinct + H-A vs H-B)\n");
    return 0;
}
