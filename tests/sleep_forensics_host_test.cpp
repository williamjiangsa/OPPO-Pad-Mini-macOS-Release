// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// Real-source Mac host C++17 unit test (ASan+UBSan) for the OPD2515 PMIC SDAM
// cross-reset sleep-forensics record (phase B observability, onepluspad #28 equivalent).
//
// Directly #includes production header board/opd2515/package/Opd2515SleepForensicsProto.h,
// the same encode/decode/claim logic the Opd2515SleepForensics.cpp driver runs.

#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "../board/opd2515/package/Opd2515SleepForensicsProto.h"

using namespace opd2515_forensics;

namespace {

// --- 1. The SDAM span must not collide with any other consumer in the tree --------
void testSpanDoesNotCollide() {
    // Boot Guard owns 0xb8..0xbb, the RTC cell owns 0xbc..0xbf, restart@48 owns 0x48,
    // MEM_SIZE is the control register 0x44. None of them may fall inside our span.
    for (uint8_t claimed : {uint8_t{0x44u}, uint8_t{0x48u},
                            uint8_t{0xb8u}, uint8_t{0xb9u}, uint8_t{0xbau}, uint8_t{0xbbu},
                            uint8_t{0xbcu}, uint8_t{0xbdu}, uint8_t{0xbeu}, uint8_t{0xbfu}}) {
        assert(claimed < kFxSpanFirst || claimed > kFxSpanLast);
    }
    // The span is 12 contiguous bytes of three aligned 4-byte cells.
    assert(kFxSpanLast - kFxSpanFirst + 1u == 12u);
    assert(kFxHeaderOff % 4u == 0u && kFxStateOff % 4u == 0u && kFxCountersOff % 4u == 0u);
    assert(kFxStateOff == kFxHeaderOff + 4u);
    assert(kFxCountersOff == kFxStateOff + 4u);
    // ...and it stays inside the 128-byte SDAM window [0x40, 0xc0).
    assert(kFxSpanFirst >= 0x40u && kFxSpanLast < 0x40u + (kSdamExpectedSize * 32u));
}

// --- 2. Round-trip encode/decode -------------------------------------------------
void testRoundTrip() {
    for (uint32_t boot : {1u, 2u, 7u, 128u, 254u, 255u}) {
        const uint32_t h = fxEncodeHeader(kFxVersion, static_cast<uint8_t>(boot));
        assert(fxCellValid(h));
        assert(fxHeaderIsOurs(h));
        for (uint32_t stage : {0u, 1u, 0x10u, 0x51u, 0xffu}) {
            for (uint32_t reason : {0u, 1u, 8u, 63u}) {
                for (uint32_t elapsed : {0u, 1u, 59u, 3600u, 16382u, 16383u}) {
                    const uint32_t s = fxEncodeState(static_cast<uint8_t>(stage),
                                                     static_cast<uint8_t>(reason), elapsed);
                    const uint32_t c = fxEncodeCounters(elapsed % 977u, stage);
                    assert(fxCellValid(s) && fxCellValid(c));
                    const FxRecord r = fxDecode(h, s, c);
                    assert(r.headerValid && r.version == kFxVersion && r.bootCount == boot);
                    assert(r.stateValid && r.stage == stage && r.reason == reason);
                    assert(r.elapsedSec == elapsed);
                    assert(r.countersValid);
                    assert(r.pollCount == elapsed % 977u);
                    assert(r.markCount == stage);
                }
            }
        }
    }
}

// --- 3. Saturation and field clamping --------------------------------------------
void testSaturation() {
    // elapsedSec saturates instead of wrapping into the check nibble.
    for (uint32_t over : {16384u, 16385u, 100000u, 0xffffffffu}) {
        const uint32_t s = fxEncodeState(kStageSs3Enter, kReasonRtcAlarm, over);
        const FxRecord r = fxDecode(fxEncodeHeader(kFxVersion, 1u), s, 0u);
        assert(r.stateValid && r.elapsedSec == kFxElapsedMax);
        assert(r.stage == kStageSs3Enter && r.reason == kReasonRtcAlarm);
    }
    // Both counters saturate independently.
    const uint32_t c = fxEncodeCounters(0xffffffffu, 20000u);
    const FxRecord rc = fxDecode(0u, 0u, c);
    assert(rc.countersValid && rc.pollCount == kFxCounterMax && rc.markCount == kFxCounterMax);
    // A reason above 6 bits is masked, never allowed to corrupt elapsedSec.
    const uint32_t s2 = fxEncodeState(0x12u, 0xffu, 100u);
    const FxRecord r2 = fxDecode(0u, s2, 0u);
    assert(r2.stateValid && r2.reason == kFxReasonMax && r2.elapsedSec == 100u && r2.stage == 0x12u);
}

// --- 4. Corruption detection ------------------------------------------------------
void testChecksumRejects() {
    // A blank cell and a failed-read cell must BOTH be invalid, so "empty" can never
    // be read back as "stage 0 / reason none / 0 s".
    assert(!fxCellValid(0x00000000u));
    assert(!fxCellValid(0xffffffffu));
    assert(!fxHeaderIsOurs(0x00000000u));
    assert(!fxHeaderIsOurs(0xffffffffu));

    // Every single-bit flip in any of the 32 bits is detected (single-nibble error).
    for (uint32_t payload : {0x0000000u, 0x1234567u, 0x0abcdefu, 0xfffffffu, 0x0000001u}) {
        const uint32_t cell = fxSeal(payload);
        assert(fxCellValid(cell));
        for (unsigned bit = 0; bit < 32u; ++bit) {
            assert(!fxCellValid(cell ^ (1u << bit)));
        }
    }

    // Documented limitation, pinned so nobody assumes a stronger guarantee: two flips
    // at the same bit position of two different nibbles cancel in the XOR fold.
    const uint32_t good = fxSeal(0x1234567u);
    assert(fxCellValid(good ^ (1u << 0) ^ (1u << 4)));

    // A header with the right check but the wrong magic / version / zero bootCount is
    // still rejected.
    assert(!fxHeaderIsOurs(fxSeal(0x0000000u | 0x11u | (0x22u << 8) | (1u << 16) | (1u << 20))));
    const uint32_t badVer = fxSeal(static_cast<uint32_t>(kFxMagic0) |
                                   (static_cast<uint32_t>(kFxMagic1) << 8) |
                                   (0xfu << 16) | (1u << 20));
    assert(fxCellValid(badVer) && !fxHeaderIsOurs(badVer));
    const uint32_t zeroBoot = fxEncodeHeader(kFxVersion, 0u);
    assert(fxCellValid(zeroBoot) && !fxHeaderIsOurs(zeroBoot));
}

// --- 5. Fail-closed span claim ----------------------------------------------------
void testSpanClaim() {
    const uint32_t h = fxEncodeHeader(kFxVersion, 3u);
    const uint32_t s = fxEncodeState(kStageScreenOffEnter, kReasonNone, 42u);
    const uint32_t c = fxEncodeCounters(5u, 9u);

    // Virgin SDAM.
    assert(fxClassifySpan(0u, 0u, 0u) == kSpanVirgin);
    assert(fxSpanClaimable(0u, 0u, 0u));

    // Our own previous session, including a torn one where only the header survived.
    assert(fxClassifySpan(h, s, c) == kSpanOurs);
    assert(fxClassifySpan(h, 0u, 0u) == kSpanOurs);
    assert(fxClassifySpan(h, 0xdeadbeefu, 0xfeedfaceu) == kSpanOurs);
    assert(fxSpanClaimable(h, 0xdeadbeefu, 0xfeedfaceu));

    // Anything else is foreign and must never be written.
    for (auto trio : {std::initializer_list<uint32_t>{0xffffffffu, 0xffffffffu, 0xffffffffu},
                      {0u, 1u, 0u},                 // blank header but data below it
                      {0u, 0u, 0x80000000u},
                      {0x47010000u, 0u, 0u},        // looks like a Boot Guard cell
                      {0xdeadbeefu, 0u, 0u}}) {
        const uint32_t *v = trio.begin();
        assert(fxClassifySpan(v[0], v[1], v[2]) == kSpanForeign);
        assert(!fxSpanClaimable(v[0], v[1], v[2]));
    }
}

// --- 6. Monotonic boot counter ----------------------------------------------------
void testBootCounter() {
    assert(fxNextBootCount(0u) == 1u);   // virgin span -> first session is 1
    assert(fxNextBootCount(1u) == 2u);
    assert(fxNextBootCount(254u) == 255u);
    assert(fxNextBootCount(255u) == 1u); // wraps, never back to 0
    uint8_t b = 0u;
    for (unsigned i = 0; i < 1000u; ++i) {
        b = fxNextBootCount(b);
        assert(b != 0u);
        assert(fxHeaderIsOurs(fxEncodeHeader(kFxVersion, b)));
    }
}

// --- 7. Write throttling: no bus transaction when nothing changed ------------------
void testWriteThrottle() {
    // Marking the same milestone repeatedly inside one second must be a no-op.
    const uint32_t first = fxEncodeState(kStageScreenOffEnter, kReasonNone, 100u);
    assert(fxNeedsWrite(0u, first));
    assert(!fxNeedsWrite(first, fxEncodeState(kStageScreenOffEnter, kReasonNone, 100u)));
    // A new second, a new stage, or a new reason each force exactly one write.
    assert(fxNeedsWrite(first, fxEncodeState(kStageScreenOffEnter, kReasonNone, 101u)));
    assert(fxNeedsWrite(first, fxEncodeState(kStageScreenOffExit, kReasonNone, 100u)));
    assert(fxNeedsWrite(first, fxEncodeState(kStageScreenOffEnter, kReasonPowerKey, 100u)));
    // Past the elapsed saturation point repeated marks of one stage stop writing at all.
    const uint32_t sat = fxEncodeState(kStageSs3Enter, kReasonNone, kFxElapsedMax);
    assert(!fxNeedsWrite(sat, fxEncodeState(kStageSs3Enter, kReasonNone, kFxElapsedMax + 5000u)));
    // Counters throttle the same way.
    const uint32_t c = fxEncodeCounters(7u, 3u);
    assert(!fxNeedsWrite(c, fxEncodeCounters(7u, 3u)));
    assert(fxNeedsWrite(c, fxEncodeCounters(8u, 3u)));
}

// --- 8. restart@48 decode ----------------------------------------------------------
void testRestartReasonDecode() {
    // HARDWARE_REFERENCE.md: 0x7a => reason 0x3d (GBL fastboot), 0x7c => 0x3e (Android),
    // 0x04 => 0x02 (ABL fastboot). Bit 0 is the bootloader's and must be ignored.
    assert(fxRestartReasonBits(0x7au) == 0x3du);
    assert(fxRestartReasonBits(0x7cu) == 0x3eu);
    assert(fxRestartReasonBits(0x04u) == 0x02u);
    assert(fxRestartReasonBits(0x7bu) == 0x3du); // bit 0 set -> same reason
    assert(fxRestartReasonBits(0x00u) == 0x00u);
    assert(fxRestartReasonBits(0xffu) == 0x7fu);
}

// --- 9. Name tables never read out of range ------------------------------------------
void testNameTables() {
    for (unsigned v = 0; v < 256u; ++v) {
        const char *sn = fxStageName(static_cast<uint8_t>(v));
        const char *rn = fxReasonName(static_cast<uint8_t>(v));
        assert(sn != nullptr && rn != nullptr);
        assert(std::strlen(sn) > 0 && std::strlen(rn) > 0);
    }
    assert(std::strcmp(fxStageName(kStageSs3Enter), "ss3-enter") == 0);
    assert(std::strcmp(fxReasonName(kReasonWatchdog), "watchdog") == 0);
    assert(std::strcmp(fxStageName(0x99u), "unknown") == 0);
    assert(std::strcmp(fxSpanClassName(kSpanForeign), "FOREIGN(not-armed)") == 0);
}

// --- 10. End-to-end: a session that hard-resets mid-sleep is still readable ----------
void testCrossResetScenario() {
    // Session N: armed, reached SS3 entry at t=612 s with 37 wake-source polls, then the
    // watchdog bit the device. Only the three raw cells survive into session N+1.
    uint32_t cellH = fxEncodeHeader(kFxVersion, 12u);
    uint32_t cellS = fxEncodeState(kStageSs3Enter, kReasonNone, 612u);
    uint32_t cellC = fxEncodeCounters(37u, 5u);

    // ...reset. Session N+1 reads the span before touching anything.
    assert(fxClassifySpan(cellH, cellS, cellC) == kSpanOurs);
    const FxRecord prev = fxDecode(cellH, cellS, cellC);
    assert(prev.headerValid && prev.bootCount == 12u);
    assert(prev.stateValid && prev.stage == kStageSs3Enter && prev.elapsedSec == 612u);
    assert(prev.countersValid && prev.pollCount == 37u && prev.markCount == 5u);
    // The decoded picture: last milestone was ss3-enter with no matching ss3-exit, i.e.
    // the device never came back out of system retention.
    assert(std::strcmp(fxStageName(prev.stage), "ss3-enter") == 0);

    // Session N+1 then rewrites only the header, bumping the boot counter.
    cellH = fxEncodeHeader(kFxVersion, fxNextBootCount(prev.bootCount));
    assert(fxDecode(cellH, cellS, cellC).bootCount == 13u);
    // The old state/counter cells stay readable until the first mark of this session.
    assert(fxDecode(cellH, cellS, cellC).stage == kStageSs3Enter);

    // Torn write: the SS3 entry write was interrupted halfway, leaving a bad cell.
    const uint32_t torn = cellS ^ 0x00000010u;
    const FxRecord t = fxDecode(cellH, torn, cellC);
    assert(t.headerValid && !t.stateValid && t.countersValid);
    assert(t.stage == kStageNone && t.elapsedSec == 0u); // never fabricated from garbage
}

} // namespace

int main() {
    testSpanDoesNotCollide();
    testRoundTrip();
    testSaturation();
    testChecksumRejects();
    testSpanClaim();
    testBootCounter();
    testWriteThrottle();
    testRestartReasonDecode();
    testNameTables();
    testCrossResetScenario();
    std::printf("  PASS: sleep_forensics_host_test (SDAM 0xac..0xb7 3-cell record: round-trip, "
                "saturation, all-32 single-bit-flip detection, fail-closed foreign-span refusal, "
                "monotonic boot counter, write throttle, restart@48 decode, torn-write recovery "
                "ASan+UBSan 100%% OK)\n");
    return 0;
}
