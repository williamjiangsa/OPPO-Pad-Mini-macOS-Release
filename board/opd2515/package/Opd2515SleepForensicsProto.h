// SPDX-License-Identifier: BSD-2-Clause-Patent
// Zero-kernel-dependency cross-reset sleep-forensics record protocol for
// OPPO Pad Mini (OPD2515 / SM8845P).
//
// Shared directly between the kernel driver (Opd2515SleepForensics.cpp) and the
// Gate C Mac host unit test (tests/sleep_forensics_host_test.cpp).
//
// ---------------------------------------------------------------------------
// PMK8550 sdam@7100 (PPID 0x071, APID 583, EE=0) offset occupancy
// ---------------------------------------------------------------------------
// Window: reg 0x44 (MEM_SIZE) reads 0x04 on OPD2515 => 4 * 32 = 128 bytes of SDAM
// memory. Every consumer in this tree is listed below; nothing else in the repo
// touches PPID 0x071.
//
//   0x44        1 B   MEM_SIZE control register (READ-ONLY here; never written)
//                     -> Opd2515BootGuardProto.h:kSdamBgMemSizeReg, Opd2515Rtc.cpp,
//                        bsd/dev/sm8845_usbcon.c:SDAM_REG_MEM_SIZE
//   0x48        1 B   RESTART_REASON, bits [7:1] (mask 0xfe, bit 0 preserved)
//                     -> Android live.dts `restart@48`; written by
//                        bsd/dev/sm8845_usbcon.c:sdam71_chn_wr8() only
//                        (reboot gbl 0x3d / reboot android 0x3e). READ-ONLY here.
//   0x49..0xab  --    NOT documented in this tree. Android/XBL/PBS cells are
//                     expected down here (restart@48 lives in this region), so
//                     this driver NEVER touches it.
//   0xac..0xb7 12 B   >>> THIS MODULE <<< three 4-byte LE cells, see below.
//                     Not individually documented in live.dts either, which is
//                     why the span is only claimed after a runtime check:
//                     all-zero, or already a valid record of ours. Anything else
//                     is classified kSpanForeign and is NEVER overwritten.
//   0xb8..0xbb  4 B   Boot Guard cell -> Opd2515BootGuardProto.h:kSdamBgOffCell
//   0xbc..0xbf  4 B   RTC wall-clock offset cell -> Opd2515AuxProto.h:kSdamRtcOffCell
//   0xc0+       --    OUTSIDE the 128-byte window (0x40 + 128 = 0xc0). Never touched.
//
// ---------------------------------------------------------------------------
// Record layout - three independent 4-byte little-endian cells
// ---------------------------------------------------------------------------
// Each cell is written with exactly ONE SPMI EXT_WRITEL (bc=3) transaction, so every
// public API call costs at most one bus transaction and a torn/aborted write can only
// damage one cell while the other two still decode. Every cell carries its own 4-bit
// check nibble in bits [31:28] over the 28-bit payload.
//
//   HEADER   @ 0xac   [ 7: 0] magic0 = 0x53 'S'
//                     [15: 8] magic1 = 0x46 'F'
//                     [19:16] version
//                     [27:20] bootCount (1..255, monotonic; 0 == "no record")
//                     [31:28] check4
//   STATE    @ 0xb0   [ 7: 0] stage      last milestone reached
//                     [13: 8] reason     last wake / reset reason (0..63)
//                     [27:14] elapsedSec seconds since boot at that milestone (sat 16383)
//                     [31:28] check4
//   COUNTERS @ 0xb4   [13: 0] pollCount  wake-source poll count (sat 16383)
//                     [27:14] markCount  mark() bus transactions this session (sat 16383)
//                     [31:28] check4
//
// check4 = (~(n0 ^ n1 ^ n2 ^ n3 ^ n4 ^ n5 ^ n6)) & 0xf over the seven payload nibbles.
// The inversion is deliberate: it makes a blank cell (0x00000000) and an all-ones /
// failed-read cell (0xffffffff) BOTH decode as invalid, so "empty" is never mistaken
// for "stage 0 reached". Detects every single-bit error in the 32-bit cell; it does NOT
// detect two bit flips at the same bit position of different nibbles (pinned by test).
#ifndef OPD2515_SLEEP_FORENSICS_PROTO_H
#define OPD2515_SLEEP_FORENSICS_PROTO_H

#include <stdbool.h>
#include <stdint.h>

namespace opd2515_forensics {

// ---- SDAM geometry -------------------------------------------------------------
constexpr uint32_t kSdamPpid          = 0x071u;
constexpr uint8_t  kSdamMemSizeReg    = 0x44u;
constexpr uint8_t  kSdamExpectedSize  = 0x04u; // 4 * 32 = 128 bytes
constexpr uint8_t  kSdamRestartReason = 0x48u; // read-only from this module
constexpr uint8_t  kFxHeaderOff       = 0xacu;
constexpr uint8_t  kFxStateOff        = 0xb0u;
constexpr uint8_t  kFxCountersOff     = 0xb4u;
constexpr uint8_t  kFxSpanFirst       = kFxHeaderOff;
constexpr uint8_t  kFxSpanLast        = 0xb7u;
// Guard rails: the span must stay strictly below the Boot Guard cell and inside the
// 128-byte window. Both are compile-time enforced.
static_assert(kFxSpanLast < 0xb8u, "forensics span must not reach the Boot Guard cell");
static_assert(kFxSpanFirst > kSdamRestartReason, "forensics span must stay above restart@48");
static_assert(kFxCountersOff + 3u == kFxSpanLast, "span layout mismatch");

// ---- Record encoding -----------------------------------------------------------
constexpr uint8_t  kFxMagic0      = 0x53u; // 'S'
constexpr uint8_t  kFxMagic1      = 0x46u; // 'F'
constexpr uint8_t  kFxVersion     = 1u;
constexpr uint32_t kFxPayloadMask = 0x0fffffffu;
constexpr uint32_t kFxElapsedMax  = 0x3fffu; // 14 bits, 16383 s ~= 4 h 33 min
constexpr uint32_t kFxCounterMax  = 0x3fffu; // 14 bits
constexpr uint8_t  kFxReasonMax   = 0x3fu;   // 6 bits
constexpr uint8_t  kFxBootCountMax = 0xffu;

// Milestone codes. 0x00..0x0f are owned by this module; the rest are claimed by the
// subsystem that owns the call site so a decoded value is unambiguous.
enum FxStage : uint8_t {
    kStageNone            = 0x00u, // no milestone recorded
    kStageArmed           = 0x01u, // span claimed, record initialised
    kStageRtcReady        = 0x08u, // Opd2515Rtc.cpp got a stable hardware clock read
    kStageBootComplete    = 0x10u, // driver stack up, boot finished
    kStageStage7Enable    = 0x20u, // ThermalPower Stage 7 auto-enable fired   (call site TBD)
    kStageScreenOffEnter  = 0x30u, // OLED off + panel sleep requested         (call site TBD)
    kStageScreenOffExit   = 0x31u, // OLED back on                            (call site TBD)
    kStageCl5Enter        = 0x40u, // PSCI CL5 cluster retention entered      (owned by D)
    kStageCl5Exit         = 0x41u,
    kStageSs3Enter        = 0x50u, // PSCI SS3 system retention entered       (owned by D)
    kStageSs3Exit         = 0x51u,
    kStageSuspendEnter    = 0x60u, // s2idle suspend sequence entered         (phase C)
    kStageSuspendExit     = 0x61u,
    kStageResumeDone      = 0x62u,
};

enum FxReason : uint8_t {
    kReasonNone       = 0u,
    kReasonColdBoot   = 1u,
    kReasonPowerKey   = 2u,
    kReasonHallLid    = 3u,
    kReasonUsb        = 4u,
    kReasonRtcAlarm   = 5u,
    kReasonCpuTimer   = 6u,
    kReasonUnknownIrq = 7u,
    kReasonWatchdog   = 8u,
    kReasonPanic      = 9u,
    kReasonThermal    = 10u,
    kReasonUserReboot = 11u,
    kReasonKeyboard   = 12u,
    kReasonTouch      = 13u,
};

// How the 12-byte span looked when this boot first read it.
enum FxSpanClass : uint8_t {
    kSpanVirgin  = 0u, // all three cells read 0x00000000 -> safe to claim
    kSpanOurs    = 1u, // header decodes as our magic/version/check -> previous session
    kSpanForeign = 2u, // anything else -> DO NOT WRITE
};

struct FxRecord {
    bool     headerValid;
    uint8_t  version;
    uint8_t  bootCount;
    bool     stateValid;
    uint8_t  stage;
    uint8_t  reason;
    uint32_t elapsedSec;
    bool     countersValid;
    uint32_t pollCount;
    uint32_t markCount;
};

inline uint32_t
fxSaturate(uint32_t v, uint32_t cap)
{
    return (v > cap) ? cap : v;
}

// 4-bit check nibble over the 28-bit payload. See the header comment for why it is
// inverted.
inline uint8_t
fxCheck4(uint32_t payload)
{
    const uint32_t p = payload & kFxPayloadMask;
    uint32_t x = 0u;
    for (unsigned i = 0u; i < 7u; ++i) {
        x ^= (p >> (4u * i)) & 0xfu;
    }
    return static_cast<uint8_t>((~x) & 0xfu);
}

inline uint32_t
fxSeal(uint32_t payload)
{
    const uint32_t p = payload & kFxPayloadMask;
    return p | (static_cast<uint32_t>(fxCheck4(p)) << 28);
}

inline bool
fxCellValid(uint32_t cell)
{
    return fxCheck4(cell) == static_cast<uint8_t>((cell >> 28) & 0xfu);
}

inline uint32_t
fxEncodeHeader(uint8_t version, uint8_t bootCount)
{
    const uint32_t payload = static_cast<uint32_t>(kFxMagic0) |
                             (static_cast<uint32_t>(kFxMagic1) << 8) |
                             ((static_cast<uint32_t>(version) & 0xfu) << 16) |
                             (static_cast<uint32_t>(bootCount) << 20);
    return fxSeal(payload);
}

inline uint32_t
fxEncodeState(uint8_t stage, uint8_t reason, uint32_t elapsedSec)
{
    const uint32_t payload = static_cast<uint32_t>(stage) |
                             ((static_cast<uint32_t>(reason) & kFxReasonMax) << 8) |
                             (fxSaturate(elapsedSec, kFxElapsedMax) << 14);
    return fxSeal(payload);
}

inline uint32_t
fxEncodeCounters(uint32_t pollCount, uint32_t markCount)
{
    const uint32_t payload = fxSaturate(pollCount, kFxCounterMax) |
                             (fxSaturate(markCount, kFxCounterMax) << 14);
    return fxSeal(payload);
}

// True iff `cell` is a structurally sound HEADER cell of ours.
inline bool
fxHeaderIsOurs(uint32_t cell)
{
    if (!fxCellValid(cell)) {
        return false;
    }
    if ((cell & 0xffu) != kFxMagic0 || ((cell >> 8) & 0xffu) != kFxMagic1) {
        return false;
    }
    const uint8_t ver = static_cast<uint8_t>((cell >> 16) & 0xfu);
    const uint8_t boot = static_cast<uint8_t>((cell >> 20) & 0xffu);
    return ver >= 1u && ver <= kFxVersion && boot != 0u;
}

// Fail-closed span classification. Mirrors the Boot Guard rule: an unrecognised
// non-zero span is foreign and must never be overwritten.
inline FxSpanClass
fxClassifySpan(uint32_t header, uint32_t state, uint32_t counters)
{
    if (fxHeaderIsOurs(header)) {
        return kSpanOurs;
    }
    if (header == 0u && state == 0u && counters == 0u) {
        return kSpanVirgin;
    }
    return kSpanForeign;
}

inline bool
fxSpanClaimable(uint32_t header, uint32_t state, uint32_t counters)
{
    const FxSpanClass c = fxClassifySpan(header, state, counters);
    return c == kSpanVirgin || c == kSpanOurs;
}

// Decode the three raw cells. Each section is validated independently so a session
// that died mid-write still yields everything that survived.
inline FxRecord
fxDecode(uint32_t header, uint32_t state, uint32_t counters)
{
    FxRecord r{};
    r.headerValid = fxHeaderIsOurs(header);
    if (r.headerValid) {
        r.version   = static_cast<uint8_t>((header >> 16) & 0xfu);
        r.bootCount = static_cast<uint8_t>((header >> 20) & 0xffu);
    }
    r.stateValid = fxCellValid(state);
    if (r.stateValid) {
        r.stage      = static_cast<uint8_t>(state & 0xffu);
        r.reason     = static_cast<uint8_t>((state >> 8) & kFxReasonMax);
        r.elapsedSec = (state >> 14) & kFxElapsedMax;
    }
    r.countersValid = fxCellValid(counters);
    if (r.countersValid) {
        r.pollCount = counters & kFxCounterMax;
        r.markCount = (counters >> 14) & kFxCounterMax;
    }
    return r;
}

// Monotonic boot counter, skipping 0 so "no record" stays unambiguous.
inline uint8_t
fxNextBootCount(uint8_t prev)
{
    return (prev >= kFxBootCountMax) ? 1u : static_cast<uint8_t>(prev + 1u);
}

// Write throttling: the driver must skip the SPMI transaction entirely when the cell
// value is unchanged, so a caller that marks the same milestone repeatedly inside one
// second produces zero bus traffic.
inline bool
fxNeedsWrite(uint32_t lastWritten, uint32_t next)
{
    return lastWritten != next;
}

// Decode the Android restart@48 cell: bits [7:1] carry the reason, bit 0 is owned by
// the bootloader and must be preserved / ignored.
inline uint8_t
fxRestartReasonBits(uint8_t reg48)
{
    return static_cast<uint8_t>((reg48 >> 1) & 0x7fu);
}

inline const char *
fxStageName(uint8_t stage)
{
    switch (stage) {
    case kStageNone:           return "none";
    case kStageArmed:          return "armed";
    case kStageRtcReady:       return "rtc-ready";
    case kStageBootComplete:   return "boot-complete";
    case kStageStage7Enable:   return "stage7-enable";
    case kStageScreenOffEnter: return "screen-off-enter";
    case kStageScreenOffExit:  return "screen-off-exit";
    case kStageCl5Enter:       return "cl5-enter";
    case kStageCl5Exit:        return "cl5-exit";
    case kStageSs3Enter:       return "ss3-enter";
    case kStageSs3Exit:        return "ss3-exit";
    case kStageSuspendEnter:   return "suspend-enter";
    case kStageSuspendExit:    return "suspend-exit";
    case kStageResumeDone:     return "resume-done";
    default:                   return "unknown";
    }
}

inline const char *
fxReasonName(uint8_t reason)
{
    switch (reason) {
    case kReasonNone:       return "none";
    case kReasonColdBoot:   return "cold-boot";
    case kReasonPowerKey:   return "power-key";
    case kReasonHallLid:    return "hall-lid";
    case kReasonUsb:        return "usb";
    case kReasonRtcAlarm:   return "rtc-alarm";
    case kReasonCpuTimer:   return "cpu-timer";
    case kReasonUnknownIrq: return "unknown-irq";
    case kReasonWatchdog:   return "watchdog";
    case kReasonPanic:      return "panic";
    case kReasonThermal:    return "thermal";
    case kReasonUserReboot: return "user-reboot";
    case kReasonKeyboard:   return "keyboard";
    case kReasonTouch:      return "touch";
    default:                return "unknown";
    }
}

inline const char *
fxSpanClassName(uint8_t cls)
{
    switch (cls) {
    case kSpanVirgin:  return "virgin";
    case kSpanOurs:    return "ours";
    case kSpanForeign: return "FOREIGN(not-armed)";
    default:           return "unknown";
    }
}

} // namespace opd2515_forensics

#endif /* OPD2515_SLEEP_FORENSICS_PROTO_H */
