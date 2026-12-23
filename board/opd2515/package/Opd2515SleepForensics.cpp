// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO Pad Mini (OPD2515 / SM8845P): Phase B PMIC SDAM cross-reset sleep forensics.
//
// Keeps the last milestone a session reached in PMK8550 sdam@7100 (PPID 0x071, APID 583,
// EE=0) so a hard reset, watchdog bite or black-screen hang during a sleep experiment can
// be diagnosed on the next boot instead of being an unreadable brick.
//
// Hard safety rules enforced here:
//   - The ONLY PMIC peripheral ever written is sdam@7100, through the already-proven
//     whitelisted channel in Opd2515Rtc.cpp (opd2515_sdam71_write_u32_fx, offsets
//     0xac/0xb0/0xb4 only, serialized by rtcLock() against the RTC cell at 0xbc and the
//     Boot Guard cell at 0xb8). pon_hlos@1300 is never touched - a mis-write there
//     reconfigures hard-reset behaviour and is only recoverable via EDL.
//   - Fail-closed span claim: the 12-byte span is read in full BEFORE any write. It is
//     claimed only if it is all-zero (virgin) or already decodes as our own record. Any
//     other content is classified kSpanForeign, the module stays disarmed, and nothing
//     is ever written. Same rule Boot Guard uses for its own cell.
//   - No periodic writer. Every SPMI write is driven by a discrete milestone call, and a
//     call whose encoded cell value is unchanged issues no transaction at all.
//
// Console: `pm forensics` (decode last session) / `pm forensics clear` (zero the span).
// Registered as its own usbcon hook, so it does not require editing the `pm` command
// table in Opd2515ThermalPower.cpp (that parser returns 0 for unknown `pm ...` lines and
// the usbcon dispatcher then falls through to the next hook).

#include "Opd2515SleepForensics.h"
#include "Opd2515SleepForensicsProto.h"

#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <string.h>

extern "C" {
void sm8845_usbcon_register_cmd(int (*fn)(const char *line));
void sm8845_usbcon_printf(const char *fmt, ...) __printflike(1, 2);
int  opd2515_sdam71_read_u32(uint8_t off, uint32_t *outVal, uint8_t *outSizeByte, uint8_t *outWrOk);
int  opd2515_sdam71_write_u32_fx(uint8_t off, uint32_t newVal, uint32_t *outReadback);
void opd2515_rtc_register_forensics_hook(void (*fn)(uint32_t));
void opd2515_forensics_mark(uint32_t stage_code);
}

using namespace opd2515_forensics;

namespace {

// Upper bound on SPMI write transactions per boot. Marks come from discrete events, so
// this is purely a backstop against a future caller putting mark() in a loop.
constexpr uint32_t kMaxWritesPerSession = 4096u;

struct FxState {
    volatile uint32_t lock;      // non-recursive spin lock, same pattern as rtcLock()
    bool              armed;     // claimed the span and the write channel works
    bool              triedArm;  // one-shot arm attempt done
    uint8_t           spanClass; // FxSpanClass observed at arm time
    uint8_t           bootCount; // this session's counter
    uint8_t           reason;    // current session reason (mirrored into the state cell)
    uint8_t           stage;     // current session stage
    uint8_t           reg48;     // Android restart@48 as read at arm time (read-only)
    int               reg48Rc;
    uint8_t           memSize;   // SDAM MEM_SIZE readback (expect 0x04)
    uint8_t           wrOk;      // arbiter says EE=0 owns the write channel

    uint32_t rawPrevHeader;      // the span exactly as the previous session left it
    uint32_t rawPrevState;
    uint32_t rawPrevCounters;
    FxRecord prev;

    uint32_t lastHeaderWord;     // last value actually pushed to SDAM (write throttle)
    uint32_t lastStateWord;
    uint32_t lastCountersWord;

    uint32_t pollCount;
    uint32_t markCount;          // mark()/wake() calls accepted this session
    uint32_t writes;             // SPMI write transactions issued this session
    uint32_t throttled;          // calls that needed no transaction
    uint32_t writeErrs;
    int      lastWriteRc;
    uint64_t bootAbs;            // mach_absolute_time() at arm
};

FxState gFx = {};

void fxLock() {
    while (__atomic_exchange_n(&gFx.lock, 1u, __ATOMIC_ACQUIRE) != 0u) {
        __asm__ volatile("yield" ::: "memory");
    }
}

void fxUnlock() {
    __atomic_store_n(&gFx.lock, 0u, __ATOMIC_RELEASE);
}

uint32_t elapsedSecLocked() {
    if (gFx.bootAbs == 0ULL) return 0u;
    const uint64_t now = mach_absolute_time();
    if (now <= gFx.bootAbs) return 0u;
    uint64_t ns = 0ULL;
    absolutetime_to_nanoseconds(now - gFx.bootAbs, &ns);
    const uint64_t s = ns / NSEC_PER_SEC;
    return (s > kFxElapsedMax) ? kFxElapsedMax : static_cast<uint32_t>(s);
}

// Single whitelisted SDAM write with the "nothing changed -> no transaction" throttle.
// Returns true when the cell now holds `word` (either freshly written or already equal).
bool writeCellLocked(uint8_t off, uint32_t word, uint32_t *lastWord) {
    if (!gFx.armed) return false;
    if (!fxNeedsWrite(*lastWord, word)) {
        gFx.throttled++;
        return true;
    }
    if (gFx.writes >= kMaxWritesPerSession) {
        gFx.throttled++;
        return false;
    }
    uint32_t rb = 0u;
    const int rc = opd2515_sdam71_write_u32_fx(off, word, &rb);
    gFx.writes++;
    gFx.lastWriteRc = rc;
    if (rc != 0) {
        gFx.writeErrs++;
        // Force a re-write next time rather than trusting a value we failed to land.
        *lastWord = 0xffffffffu;
        return false;
    }
    *lastWord = word;
    return true;
}

// Probe + fail-closed claim + previous-session snapshot. Idempotent; always reads the
// whole span before the first write so the evidence is captured, never destroyed.
void armLocked() {
    if (gFx.triedArm) return;
    gFx.triedArm = true;
    gFx.bootAbs = mach_absolute_time();

    uint32_t h = 0u, s = 0u, c = 0u;
    uint8_t sz = 0u, wrOk = 0u;
    const int rcH = opd2515_sdam71_read_u32(kFxHeaderOff, &h, &sz, &wrOk);
    const int rcS = opd2515_sdam71_read_u32(kFxStateOff, &s, nullptr, nullptr);
    const int rcC = opd2515_sdam71_read_u32(kFxCountersOff, &c, nullptr, nullptr);
    gFx.memSize = sz;
    gFx.wrOk = wrOk;

    // Android restart@48 is read-only here; it carries the cross-reset reboot reason the
    // bootloader honoured, which is exactly the other half of the postmortem.
    uint32_t r48 = 0u;
    gFx.reg48Rc = opd2515_sdam71_read_u32(kSdamRestartReason, &r48, nullptr, nullptr);
    gFx.reg48 = (gFx.reg48Rc == 0) ? static_cast<uint8_t>(r48 & 0xffu) : 0u;

    if (rcH != 0 || rcS != 0 || rcC != 0) {
        gFx.spanClass = kSpanForeign; // cannot read -> never write
        IOLog("OPD2515-FX: SDAM read failed (%d/%d/%d), forensics disarmed\n", rcH, rcS, rcC);
        return;
    }

    gFx.rawPrevHeader = h;
    gFx.rawPrevState = s;
    gFx.rawPrevCounters = c;
    gFx.prev = fxDecode(h, s, c);
    gFx.spanClass = static_cast<uint8_t>(fxClassifySpan(h, s, c));

    if (gFx.spanClass == kSpanForeign) {
        IOLog("OPD2515-FX: sdam@7100 0x%02x..0x%02x holds foreign data "
              "(0x%08x/0x%08x/0x%08x) - DISARMED, nothing will be written\n",
              kFxSpanFirst, kFxSpanLast, h, s, c);
        return;
    }
    if (sz != kSdamExpectedSize || wrOk == 0u) {
        gFx.spanClass = kSpanForeign;
        IOLog("OPD2515-FX: SDAM not writable (mem_size=0x%02x wrOk=%u), forensics read-only\n",
              sz, wrOk);
        return;
    }

    gFx.bootCount = fxNextBootCount(gFx.prev.headerValid ? gFx.prev.bootCount : 0u);
    gFx.armed = true;
    gFx.stage = kStageArmed;
    gFx.reason = kReasonColdBoot;
    gFx.lastHeaderWord = 0u;
    gFx.lastStateWord = 0u;
    gFx.lastCountersWord = 0u;

    // Header first: it is what makes the span "ours" for the next boot.
    (void)writeCellLocked(kFxHeaderOff, fxEncodeHeader(kFxVersion, gFx.bootCount),
                          &gFx.lastHeaderWord);
    (void)writeCellLocked(kFxStateOff, fxEncodeState(kStageArmed, kReasonColdBoot, 0u),
                          &gFx.lastStateWord);
    (void)writeCellLocked(kFxCountersOff, fxEncodeCounters(0u, 0u), &gFx.lastCountersWord);

    // Let Opd2515Rtc.cpp report kStageRtcReady from now on. Registered only after a
    // successful claim, so the clock path never triggers the probe itself.
    opd2515_rtc_register_forensics_hook(opd2515_forensics_mark);

    IOLog("OPD2515-FX: armed, boot=%u span=%s prev(stage=%s reason=%s elapsed=%us "
          "polls=%u marks=%u boot=%u) restart48=0x%02x\n",
          gFx.bootCount, fxSpanClassName(gFx.spanClass),
          gFx.prev.stateValid ? fxStageName(gFx.prev.stage) : "invalid",
          gFx.prev.stateValid ? fxReasonName(gFx.prev.reason) : "invalid",
          gFx.prev.elapsedSec, gFx.prev.pollCount, gFx.prev.markCount, gFx.prev.bootCount,
          gFx.reg48);
}

// `stage` / `reason` < 0 means "keep whatever this session already has". Resolved AFTER
// armLocked() so a wake() that happens to be the very first call does not clobber the
// stage the arm step just published.
void markLocked(int stage, int reason) {
    armLocked();
    if (!gFx.armed) return;
    if (stage >= 0) gFx.stage = static_cast<uint8_t>(stage & 0xff);
    if (reason >= 0) gFx.reason = static_cast<uint8_t>(reason & kFxReasonMax);
    gFx.markCount++;
    (void)writeCellLocked(kFxStateOff,
                          fxEncodeState(gFx.stage, gFx.reason, elapsedSecLocked()),
                          &gFx.lastStateWord);
}

void dumpLocked() {
    armLocked();
    const FxRecord &p = gFx.prev;
    sm8845_usbcon_printf(
        "\r\n[forensics] === PMK8550 sdam@7100 cross-reset record ===\r\n"
        "[forensics] span=0x%02x..0x%02x class=%s armed=%u mem_size=0x%02x wr_ok=%u\r\n"
        "[forensics] raw: hdr=0x%08x state=0x%08x ctrs=0x%08x\r\n",
        kFxSpanFirst, kFxSpanLast, fxSpanClassName(gFx.spanClass), gFx.armed ? 1u : 0u,
        gFx.memSize, gFx.wrOk,
        gFx.rawPrevHeader, gFx.rawPrevState, gFx.rawPrevCounters);

    if (!p.headerValid && gFx.spanClass == kSpanVirgin) {
        sm8845_usbcon_printf("[forensics] previous session: none (virgin SDAM span)\r\n");
    } else if (!p.headerValid) {
        sm8845_usbcon_printf("[forensics] previous session: header invalid "
                             "(foreign span or first boot after a failed write)\r\n");
    } else {
        sm8845_usbcon_printf(
            "[forensics] previous session: boot#%u v%u | last stage=0x%02x(%s) "
            "reason=0x%02x(%s) elapsed=%us\r\n"
            "[forensics]                   polls=%u marks=%u (state=%s counters=%s)\r\n",
            p.bootCount, p.version,
            p.stage, fxStageName(p.stage), p.reason, fxReasonName(p.reason), p.elapsedSec,
            p.pollCount, p.markCount,
            p.stateValid ? "ok" : "CORRUPT", p.countersValid ? "ok" : "CORRUPT");
    }

    sm8845_usbcon_printf(
        "[forensics] restart@48=0x%02x(rc=%d) -> reason bits [7:1]=0x%02x\r\n"
        "[forensics] this session: boot#%u stage=0x%02x(%s) reason=0x%02x(%s) elapsed=%us "
        "polls=%u marks=%u writes=%u throttled=%u errs=%u lastRc=%d\r\n",
        gFx.reg48, gFx.reg48Rc, fxRestartReasonBits(gFx.reg48),
        gFx.bootCount, gFx.stage, fxStageName(gFx.stage), gFx.reason, fxReasonName(gFx.reason),
        elapsedSecLocked(), gFx.pollCount, gFx.markCount,
        gFx.writes, gFx.throttled, gFx.writeErrs, gFx.lastWriteRc);
}

void clearLocked() {
    armLocked();
    if (!gFx.armed) {
        sm8845_usbcon_printf("\r\n[forensics] not armed (span=%s) - refusing to write\r\n",
                             fxSpanClassName(gFx.spanClass));
        return;
    }
    int rc = 0;
    uint32_t rb = 0u;
    rc |= opd2515_sdam71_write_u32_fx(kFxCountersOff, 0u, &rb);
    rc |= opd2515_sdam71_write_u32_fx(kFxStateOff, 0u, &rb);
    rc |= opd2515_sdam71_write_u32_fx(kFxHeaderOff, 0u, &rb);
    gFx.writes += 3u;
    // The span is blank again: it will read back as kSpanVirgin on the next boot, and
    // this session must re-publish its header before any further mark lands.
    gFx.lastHeaderWord = 0xffffffffu;
    gFx.lastStateWord = 0xffffffffu;
    gFx.lastCountersWord = 0xffffffffu;
    gFx.markCount = 0u;
    gFx.pollCount = 0u;
    sm8845_usbcon_printf("\r\n[forensics] span 0x%02x..0x%02x cleared (rc=%d); "
                         "re-arming header on next mark\r\n",
                         kFxSpanFirst, kFxSpanLast, rc);
    if (rc == 0) {
        (void)writeCellLocked(kFxHeaderOff, fxEncodeHeader(kFxVersion, gFx.bootCount),
                              &gFx.lastHeaderWord);
    }
}

int forensicsUsbconCmd(const char *line) {
    if (!line) return 0;
    const char *arg = line;
    if (strncmp(arg, "pm ", 3) == 0) {
        arg += 3;
    }
    while (*arg == ' ') ++arg;
    if (strncmp(arg, "forensics", 9) != 0 || (arg[9] != '\0' && arg[9] != ' ')) {
        return 0; // not ours - let the other usbcon hooks see the line
    }
    const char *sub = arg + 9;
    while (*sub == ' ') ++sub;

    if (*sub == '\0' || strcmp(sub, "status") == 0) {
        fxLock();
        dumpLocked();
        fxUnlock();
        return 1;
    }
    if (strcmp(sub, "clear") == 0) {
        fxLock();
        clearLocked();
        fxUnlock();
        return 1;
    }
    if (strcmp(sub, "help") == 0) {
        sm8845_usbcon_printf(
            "\r\n[forensics] PMK8550 sdam@7100 cross-reset sleep forensics:\r\n"
            "  pm forensics        - decode the previous session's record + this session\r\n"
            "  pm forensics clear  - zero the 0x%02x..0x%02x span and re-arm\r\n"
            "  pm forensics mark <n> - record milestone code n (debug)\r\n"
            "  (sdam@7100 only; pon_hlos@1300 is never touched)\r\n",
            kFxSpanFirst, kFxSpanLast);
        return 1;
    }
    if (strncmp(sub, "mark ", 5) == 0) {
        uint32_t v = 0u;
        bool ok = false;
        for (const char *d = sub + 5; *d != '\0'; ++d) {
            if (*d == ' ') break;
            unsigned digit;
            if (*d >= '0' && *d <= '9') digit = static_cast<unsigned>(*d - '0');
            else if (*d >= 'a' && *d <= 'f') digit = static_cast<unsigned>(*d - 'a') + 10u;
            else if (*d >= 'A' && *d <= 'F') digit = static_cast<unsigned>(*d - 'A') + 10u;
            else { ok = false; break; }
            v = v * 16u + digit;
            ok = true;
            if (v > 0xffu) { v = 0xffu; break; }
        }
        if (!ok) {
            sm8845_usbcon_printf("\r\n[forensics] usage: pm forensics mark <hex 00..ff>\r\n");
            return 1;
        }
        fxLock();
        markLocked(static_cast<int>(v), -1);
        const uint32_t w = gFx.writes, t = gFx.throttled;
        fxUnlock();
        sm8845_usbcon_printf("\r\n[forensics] mark 0x%02x(%s) -> writes=%u throttled=%u\r\n",
                             static_cast<uint8_t>(v), fxStageName(static_cast<uint8_t>(v)), w, t);
        return 1;
    }
    sm8845_usbcon_printf("\r\n[forensics] unknown subcommand; try 'pm forensics help'\r\n");
    return 1;
}

void fxInitThread(void *, wait_result_t) {
    // Arm as early as this thread can run so a hang during the rest of bring-up is still
    // attributable, then record that the driver stack came all the way up.
    fxLock();
    armLocked();
    fxUnlock();
    IOSleep(4000);
    fxLock();
    markLocked(kStageBootComplete, -1);
    fxUnlock();
    thread_terminate(current_thread());
}

// Register the console hook from a static constructor so `pm forensics` works even if
// nothing ever calls opd2515_forensics_init(). This only stores a function pointer into
// the usbcon hook array - no MMIO, no allocation, no thread.
struct Opd2515ForensicsBootstrap {
    Opd2515ForensicsBootstrap() {
        sm8845_usbcon_register_cmd(forensicsUsbconCmd);
    }
};

__attribute__((used))
static Opd2515ForensicsBootstrap gFxBootstrap;

} // namespace

extern "C" void opd2515_forensics_init(void) {
    static bool sInit = false;
    if (sInit) return;
    sInit = true;
    sm8845_usbcon_register_cmd(forensicsUsbconCmd); // idempotent in usbcon
    thread_t th = nullptr;
    if (kernel_thread_start(fxInitThread, nullptr, &th) == KERN_SUCCESS) {
        thread_deallocate(th);
    }
}

extern "C" void opd2515_forensics_mark(uint32_t stage_code) {
    fxLock();
    markLocked(static_cast<int>(stage_code & 0xffu), -1);
    fxUnlock();
}

extern "C" void opd2515_forensics_wake(uint32_t reason) {
    fxLock();
    markLocked(-1, static_cast<int>(reason & kFxReasonMax));
    fxUnlock();
}

extern "C" void opd2515_forensics_set_poll_count(uint32_t polls) {
    fxLock();
    armLocked();
    if (gFx.armed) {
        gFx.pollCount = polls;
        (void)writeCellLocked(kFxCountersOff, fxEncodeCounters(polls, gFx.markCount),
                              &gFx.lastCountersWord);
    }
    fxUnlock();
}

extern "C" int opd2515_forensics_is_armed(void) {
    return __atomic_load_n(&gFx.armed, __ATOMIC_ACQUIRE) ? 1 : 0;
}
