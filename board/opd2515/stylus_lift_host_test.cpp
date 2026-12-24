// SPDX-License-Identifier: BSD-2-Clause-Patent
// #99 stylus inRange lift hysteresis (board/, not tests/).
// Compile (also Gate C):
//   clang++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined \
//     -I board/opd2515/package -o /tmp/stylus_lift_host_test \
//     board/opd2515/stylus_lift_host_test.cpp
#include "Opd2515StylusProto.h"

#include <cstdio>

using namespace opd2515_stylus;

static int gFail;

static void expect(bool ok, const char *msg)
{
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        gFail++;
    }
}

static StylusSample inRangeAt(uint16_t x, uint16_t y)
{
    StylusSample s{};
    s.valid = true;
    s.inRange = true;
    s.tipDown = true;
    s.x = x;
    s.y = y;
    s.pressure = 4000;
    return s;
}

static void testWindowArithmetic()
{
    expect(kStylusFramePeriodUs == 8333u, "120 Hz OLED-locked period");
    expect(kStylusLiftMissFrames == 3u, "legacy 3-frame");
    expect(stylusFrameLiftWindowUs() == 24999u, "3 × 8333 µs = 24999 µs ≈ 25.0 ms");
    expect(stylusFrameLiftWindowUs(3u, 8333u) == 3u * 8333u, "explicit");
    expect(stylusFrameLiftWindowUs(3u, 4167u) == 12501u, "same 3 frames @ 240 Hz ≈ 12.5 ms");
    expect(kStylusProximityTimeoutMs == 40u, "TouchProbe type=0x05 absence");
    expect(parseStylusLiftMsWrite(0) == 0u, "legacy write");
    expect(parseStylusLiftMsWrite(40) == 40u, "40 ms");
    expect(parseStylusLiftMsWrite(201) == 0xffffffffu, "too large");
    expect(parseStylusLiftMsWrite(-1) == 0xffffffffu, "neg");
}

static void testLegacyThreeFrame()
{
    StylusFilter flt{};
    StylusSample out{};
    StylusSample s = inRangeAt(1000, 2000);
    expect(filterStylusSample(flt, s, out) && out.inRange && out.x == 1000, "enter");
    StylusSample empty{};
    expect(!filterStylusSample(flt, empty, out), "miss 1 no emit");
    expect(!filterStylusSample(flt, empty, out), "miss 2 no emit");
    expect(filterStylusSample(flt, empty, out) && !out.inRange && !out.tipDown &&
               out.x == 1000 && out.y == 2000,
           "miss 3 → lift at last (x,y)  [25.0 ms @ 120 Hz]");
    expect(!filterStylusSample(flt, empty, out), "idle after lift");

    // Two misses then recovery must not lift (stroke continues).
    expect(filterStylusSample(flt, s, out) && out.inRange, "re-enter");
    expect(!filterStylusSample(flt, empty, out), "gap miss 1");
    expect(!filterStylusSample(flt, empty, out), "gap miss 2");
    expect(filterStylusSample(flt, s, out) && out.inRange, "recovery before 3rd miss");
}

static void testTimeWindow40ms()
{
    StylusLiftCfg cfg{};
    cfg.holdMs = kStylusProximityTimeoutMs;
    cfg.missFrames = 3u;
    StylusFilter flt{};
    StylusSample out{};
    StylusSample s = inRangeAt(111, 222);
    cfg.nowMs = 1000;
    expect(filterStylusSample(flt, s, out, cfg) && out.inRange, "time enter");
    StylusSample empty{};
    cfg.nowMs = 1000;
    expect(!filterStylusSample(flt, empty, out, cfg), "t=0 miss hold");
    cfg.nowMs = 1000 + 24;
    expect(!filterStylusSample(flt, empty, out, cfg), "t=24 ms still hold (legacy would have lifted)");
    cfg.nowMs = 1000 + 39;
    expect(!filterStylusSample(flt, empty, out, cfg), "t=39 ms still hold");
    cfg.nowMs = 1000 + 40;
    expect(filterStylusSample(flt, empty, out, cfg) && !out.inRange && out.x == 111,
           "t=40 ms lift matches proximity timeout");

    // Recovery inside the window must not lift (stroke continues).
    cfg.nowMs = 2000;
    expect(filterStylusSample(flt, s, out, cfg) && out.inRange, "time re-enter");
    cfg.nowMs = 2000;
    expect(!filterStylusSample(flt, empty, out, cfg), "time gap t=0");
    cfg.nowMs = 2024;
    expect(!filterStylusSample(flt, empty, out, cfg), "time gap t=24 still hold");
    cfg.nowMs = 2025;
    expect(filterStylusSample(flt, s, out, cfg) && out.inRange, "recovery at 25 ms < 40 ms");
}

static void testIgnoreInvalid()
{
    StylusLiftCfg cfg = kStylusLiftLegacyCfg;
    cfg.ignoreInvalid = 1u;
    StylusFilter flt{};
    StylusSample out{};
    StylusSample s = inRangeAt(5, 6);
    expect(filterStylusSample(flt, s, out, cfg) && out.inRange, "enter");
    StylusSample invalid{}; // valid=false inRange=false — GT9966 decode fail / 7cd482ef Ignore
    expect(!filterStylusSample(flt, invalid, out, cfg), "ignore 1");
    expect(!filterStylusSample(flt, invalid, out, cfg), "ignore 2");
    expect(!filterStylusSample(flt, invalid, out, cfg), "ignore 3 still no lift");
    expect(filterStylusSample(flt, s, out, cfg) && out.inRange, "stroke unchanged");
}

int main()
{
    testWindowArithmetic();
    testLegacyThreeFrame();
    testTimeWindow40ms();
    testIgnoreInvalid();
    if (gFail) {
        std::fprintf(stderr, "FAIL: stylus_lift_host_test (%d)\n", gFail);
        return 1;
    }
    std::printf("PASS: stylus_lift_host_test (3×8333µs=25.0ms lock + 40ms window + ignore-invalid)\n");
    return 0;
}
