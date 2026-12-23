// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// Real-source Mac host C++17 unit test (ASan+UBSan) for the OPD2515 AMP
// core-cluster placement policy (Wave 4B T4.4 "no background work on Prime").
//
// Directly #includes production header board/opd2515/package/Opd2515SchedProto.h,
// which models the in-kernel policy implemented by XNU patches 0033 + 0043.

#include <cassert>
#include <cstdio>
#include <initializer_list>

#include "../board/opd2515/package/Opd2515SchedProto.h"

using namespace opd2515_sched;

namespace {

// Every (bucket, thread-group) pair the policy has to classify.
constexpr uint32_t kBuckets[] = {kBucketFixpri, kBucketFg, kBucketIn, kBucketDf, kBucketUt, kBucketBg};
// 0 = tg_system (kernel_task), 1 = tg_background, 7 = an ordinary user thread group.
constexpr uint64_t kTgIds[] = {kTgSystem, kTgBackground, 7u};

void testBucketOrderMatchesXnu() {
    // The whole policy is expressed as >= / <= on these, so a reordering here
    // (e.g. an XNU rebase moving TH_BUCKET_SHARE_DF) must break the build/test.
    static_assert(kBucketFixpri < kBucketFg, "FIXPRI must sort below FG");
    static_assert(kBucketFg < kBucketIn, "FG must sort below IN");
    static_assert(kBucketIn < kBucketDf, "IN must sort below DF");
    static_assert(kBucketDf < kBucketUt, "DF must sort below UT");
    static_assert(kBucketUt < kBucketBg, "UT must sort below BG");
    static_assert(kBucketBg < kBucketMax, "BG must be the last real bucket");
    assert(isLowQos(kBucketUt, 7u) && isLowQos(kBucketBg, 7u));
    assert(!isLowQos(kBucketFg, 7u) && !isLowQos(kBucketIn, 7u) && !isLowQos(kBucketDf, 7u));
    // tg_background is low-QoS at every bucket, including FIXPRI.
    for (uint32_t b : kBuckets) {
        assert(isLowQos(b, kTgBackground));
    }
}

// Core requirement: QoS background/utility must never execute on Prime while the
// policy is enabled - regardless of what opd2515_amp_mode is doing.
void testBackgroundNeverReachesPrime() {
    for (uint32_t ampMode = 0u; ampMode <= 1u; ++ampMode) {
        AmpPolicy p;
        p.ampMode = ampMode;
        p.bgNoPrime = 1u;
        for (uint64_t tg : kTgIds) {
            for (uint32_t b : {kBucketUt, kBucketBg}) {
                assert(preferredPsetId(p, b, tg) == kPsetIdE);
                assert(!mayReachPrime(p, b, tg));
                assert(!edgeFor(p, kPsetE, kPsetP, b).migrationAllowed);
                assert(!edgeFor(p, kPsetE, kPsetP, b).stealAllowed);
            }
            // tg_background is pinned to E at *every* bucket, FIXPRI included.
            for (uint32_t b : kBuckets) {
                assert(preferredPsetId(p, b, kTgBackground) == kPsetIdE);
            }
        }
        // Even if the stock scbg_preferred_pset somehow named Prime (CLPC/thread
        // group recommendation), Policy A still wins for UT/BG.
        assert(preferredPsetId(p, kBucketBg, 7u, kPsetIdP) == kPsetIdE);
        assert(preferredPsetId(p, kBucketUt, 7u, kPsetIdP) == kPsetIdE);
    }
}

// Foreground QoS must be untouched by the background policy.
void testForegroundUnaffected() {
    AmpPolicy base;                      // ampMode=1, bgNoPrime=1
    AmpPolicy noBg = base;
    noBg.bgNoPrime = 0u;                 // policy disabled
    for (uint32_t b : {kBucketFixpri, kBucketFg, kBucketIn, kBucketDf}) {
        for (uint64_t tg : {kTgSystem, uint64_t{7u}}) {
            assert(preferredPsetId(base, b, tg) == preferredPsetId(noBg, b, tg));
            assert(mayReachPrime(base, b, tg) == mayReachPrime(noBg, b, tg));
        }
    }
    // FG / IN / user FIXPRI are placed on Prime; tg_system FIXPRI and DF stay on E
    // but may still spill onto Prime under load (weighted_spill).
    assert(preferredPsetId(base, kBucketFg, 7u) == kPsetIdP);
    assert(preferredPsetId(base, kBucketIn, 7u) == kPsetIdP);
    assert(preferredPsetId(base, kBucketFixpri, 7u) == kPsetIdP);
    assert(preferredPsetId(base, kBucketFixpri, kTgSystem) == kPsetIdE);
    assert(preferredPsetId(base, kBucketDf, 7u) == kPsetIdE);
    assert(mayReachPrime(base, kBucketDf, 7u));
    assert(edgeFor(base, kPsetE, kPsetP, kBucketDf).weight == kWeightedSpillWeight);
}

// Requirement 3: the rollback switches must actually roll back.
void testRollbackSwitches() {
    // Booting with opd2515_bg_no_prime=0 AND opd2515_amp_mode=0 fully restores
    // symmetric free-spill: background work may use Prime again.
    AmpPolicy full;
    full.ampMode = 0u;
    full.bgNoPrime = 0u;
    for (uint32_t b : {kBucketUt, kBucketBg}) {
        assert(edgeFor(full, kPsetE, kPsetP, b).migrationAllowed);
        assert(mayReachPrime(full, b, 7u, kPsetIdP));
    }

    // Clearing the policy alone (sysctl kern.opd2515_sched_bg_no_prime=0) drops
    // back to the pre-policy 0033 behaviour: UT/BG still prefer E and E->P stays
    // no_spill, because opd2515_amp_mode=1 already routed DF/UT/BG to E.
    AmpPolicy sysctlOff;
    sysctlOff.bgNoPrime = 0u;
    for (uint32_t b : {kBucketUt, kBucketBg}) {
        assert(preferredPsetId(sysctlOff, b, 7u) == kPsetIdE);
        assert(!edgeFor(sysctlOff, kPsetE, kPsetP, b).migrationAllowed);
    }
    // ...but it does re-open the ampMode=0 hole, which is exactly the difference
    // the dedicated boot-arg exists to close.
    AmpPolicy ampOffBgOff;
    ampOffBgOff.ampMode = 0u;
    ampOffBgOff.bgNoPrime = 0u;
    AmpPolicy ampOffBgOn = ampOffBgOff;
    ampOffBgOn.bgNoPrime = 1u;
    assert(mayReachPrime(ampOffBgOff, kBucketBg, 7u, kPsetIdP));
    assert(!mayReachPrime(ampOffBgOn, kBucketBg, 7u, kPsetIdP));
}

// Requirement 4: no starvation, no deadlock, no lost work.
void testNoStarvationOrStranding() {
    for (uint32_t ampMode = 0u; ampMode <= 1u; ++ampMode) {
        for (uint32_t bgNoPrime = 0u; bgNoPrime <= 1u; ++bgNoPrime) {
            for (int ready = 0; ready < 4; ++ready) {
                AmpPolicy p;
                p.ampMode = ampMode;
                p.bgNoPrime = bgNoPrime;
                p.ampReady = (ready & 1) != 0;
                p.bgReady = (ready & 2) != 0;
                for (uint32_t b : kBuckets) {
                    for (uint64_t tg : kTgIds) {
                        // (a) A placement decision always names a real cluster:
                        //     background work queues on E, it is never refused.
                        const uint32_t id = preferredPsetId(p, b, tg);
                        assert(id == kPsetIdE || id == kPsetIdP);
                        assert(id != kPsetIdInvalid);
                        // (b) The E cluster always accepts work from Prime, so a
                        //     thread can never be wedged with nowhere to go.
                        assert(edgeFor(p, kPsetP, kPsetE, b).migrationAllowed);
                        // (c) Intra-cluster scheduling is never restricted.
                        assert(edgeFor(p, kPsetE, kPsetE, b).migrationAllowed);
                        assert(edgeFor(p, kPsetP, kPsetP, b).migrationAllowed);
                    }
                }
            }
        }
    }

    // Anti-stranding: a thread enqueued on Prime at FG/IN QoS and then demoted to
    // UT/BG must be able to leave Prime unconditionally (free_spill), instead of
    // waiting for the stock load-gated weighted_spill to let it go.
    AmpPolicy base;
    assert(canLeavePrimeFreely(base, kBucketUt));
    assert(canLeavePrimeFreely(base, kBucketBg));
    assert(!canLeavePrimeFreely(base, kBucketFg));   // stock weighted_spill retained
    assert(!canLeavePrimeFreely(base, kBucketIn));
    assert(!canLeavePrimeFreely(base, kBucketDf));
    // Without the policy, a demoted UT/BG thread stays pinned to 3.80 GHz Prime.
    AmpPolicy off;
    off.bgNoPrime = 0u;
    assert(!canLeavePrimeFreely(off, kBucketUt));
    assert(!canLeavePrimeFreely(off, kBucketBg));

    // Priority inversion escape hatch: a BG thread promoted by a turnstile moves
    // into a higher bucket, and the higher bucket is not restricted - so holding a
    // lock that a UI thread needs cannot wedge the system on the E cluster.
    assert(mayReachPrime(base, kBucketFg, 7u));
    assert(preferredPsetId(base, kBucketFg, 7u) == kPsetIdP);
}

// Early boot must be bit-identical to stock until the Edge matrix is published.
void testPreReadyIsStock() {
    AmpPolicy boot;
    boot.ampReady = false;
    boot.bgReady = false;
    for (uint32_t b : kBuckets) {
        for (uint64_t tg : kTgIds) {
            assert(preferredPsetId(boot, b, tg, kPsetIdE) == kPsetIdE);
            assert(preferredPsetId(boot, b, tg, kPsetIdP) == kPsetIdP);
        }
    }
    // A missing P cluster degrades to the boot pset rather than PSET_ID_INVALID.
    AmpPolicy noP;
    noP.pPsetId = kPsetIdInvalid;
    assert(preferredPsetId(noP, kBucketFg, 7u) == kPsetIdE);
}

// The governor reads opd2515_cluster_qos_mask() per cluster; bits 0/1 (BACKGROUND /
// UTILITY) appearing on the Prime pset is the on-device failure signature.
void testQosMaskContract() {
    constexpr uint32_t kQosMaskBg = 0x01u;
    constexpr uint32_t kQosMaskUt = 0x02u;
    constexpr uint32_t kQosMaskFg = 0x04u;
    static_assert((kQosMaskBg | kQosMaskUt) == 0x03u, "bg_on_prime checks mask & 0x03");
    static_assert((kQosMaskFg & 0x03u) == 0u, "FG bit must not alias the BG/UT bits");
    AmpPolicy base;
    for (uint32_t b : {kBucketUt, kBucketBg}) {
        assert(!mayReachPrime(base, b, 7u));
    }
}

} // namespace

int main() {
    testBucketOrderMatchesXnu();
    testBackgroundNeverReachesPrime();
    testForegroundUnaffected();
    testRollbackSwitches();
    testNoStarvationOrStranding();
    testPreReadyIsStock();
    testQosMaskContract();
    std::printf("  PASS: sched_amp_host_test (Wave 4B T4.4 AMP placement: bg/ut-off-prime, "
                "fg untouched, boot-arg+sysctl rollback, no-starve/no-strand ASan+UBSan 100%% OK)\n");
    return 0;
}
