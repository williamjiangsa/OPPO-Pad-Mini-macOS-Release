// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO Pad Mini (OPD2515): Stage 5C Wave P3 Native Physical Buttons Driver (SPMI PMIC Arbiter v8.0).
//
// Hardware facts strictly verified from live capture/live.dts & Boot #48 hw keys:
//   - Controller: qcom,canoe-spmi-pmic-arb (SPMI PMIC Arbiter v8.0, VER=0x80000001, 2048 APIDs)
//       core=0x0c400000 (0x3000), chnl_map=0x0c403000 (0x8000), chnl_owner=0x0c42a000 (0x8000),
//       obsrvr=0x0c4c0000 (0x400000, v8 offset = 0x40000*ee + 0x20*apid; ee=0 for APPS).
//   - Buttons (capture/live.dts):
//       * Power Key  : PMK8550 SID 0, pon_hlos@1300 (PPID 0x013), INT_RT_STS(0x10) bit 7 (active HIGH)
//       * Volume Up  : PMK8550 SID 0, pon_hlos@1300 (PPID 0x013), INT_RT_STS(0x10) bit 6 (active HIGH)
//       * Volume Down: PM8550  SID 1, pinctrl@8800 gpio6 (PPID 0x18d), INT_RT_STS(0x10) bit 0 (active LOW)
//
// Read-Only Bus Architecture:
//   - NEVER touches SPMI write channels (`chnls@0x0c900000`), PDC, or PMIC IRQ config registers.
//   - Uses ONLY the hardware read-only SPMI Observer channel (`obsrvr@0x0c4c0000`, OP_EXT_READL).
//   - All MMIO accesses use noinline non-writeback ldr/str (Gunyah EL2 ISV=1 compliant).
//   - Delivers native macOS Volume Up (0x00E9) / Volume Down (0x00EA) / Wake / Brightness combos
//     via existing Opd2515TouchHid Consumer Control HID Report ID 4.
//
// Why the keys are still polled and not PMIC-interrupt driven (evaluated, deferred):
//   Turning Power/Vol into a real interrupt source needs four facts, and three of them are
//   not known anywhere in this tree, so there is nothing to validate an implementation against:
//     1. PMIC side - enabling delivery means writing INT_EN_SET(0x15)/INT_SET_TYPE(0x11)/
//        INT_POLARITY_{HIGH,LOW}(0x12/0x13)/INT_LATCHED_CLR(0x14) on pon_hlos@1300 over the
//        SPMI write channel. `chnls@0x0c900000` + the EE=0 ownership test are already proven
//        here by Opd2515Rtc.cpp's sdam@7100 writer, so the *bus* part is solved. The target is
//        not: pon_hlos is the power-on/hard-reset controller (PS_HOLD, KPDPWR S1/S2 reset
//        timers, RESET_TYPE). A mis-addressed byte there reconfigures reset behaviour, i.e. a
//        tablet that reboots on power-press or cannot power off - recoverable only via EDL.
//     2. Arbiter side - SPMI arb v8 accumulates peripheral IRQs in an SPMI_PIC block
//        (OWNERm_ACC_STATUS / ACC_ENABLE / IRQ_STATUS / IRQ_CLEAR). Its base is NOT one of the
//        five windows this board records (core/chnl_map/chnl_owner/obsrvr/chnls).
//     3. GIC side - the EE=0 `periph_irq` SPI number for canoe is not recorded either.
//        armcpu_spi_attach() itself is available and proven (UFS SPI 265, IPCC, VPU, XHCI),
//        but attaching a *guessed* level-triggered INTID installs a handler that cannot ack
//        the real source -> interrupt storm / hard hang.
//     4. Wake side - for the key to wake the SoC after CX collapse the SPI must additionally
//        be mapped through PDC (qcom,pdc-ranges), also unrecorded.
//   `btn irqinfo` is the zero-write probe that collects exactly facts 1 and the ownership half
//   of 2 from a live device (notably INT_PENDING_STS 0x19: if it tracks presses, XBL already
//   enabled the PMIC-side interrupt and only the arbiter/GIC/PDC plumbing remains). Until that
//   has been run on hardware, the poll loop stays, and the periodic-wake cost is cut by pacing
//   it adaptively instead (see the kPollMs* block below).
#include "Opd2515ButtonPaceProto.h"

#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include <string.h>

extern "C" {
void sm8845_usbcon_register_cmd(int (*fn)(const char *line));
void sm8845_usbcon_printf(const char *fmt, ...) __printflike(1, 2);
void opd2515_hid_consumer_set(uint16_t usage);
void opd2515_hid_key_tap(uint8_t mods, uint8_t usage);
void opd2515_kbd_send_wake(void);
void opd2515_kbd_set_keepalive(uint32_t sec);
uint32_t opd2515_kbd_get_keepalive(void);
void opd2515_dpu_step_backlight(int deltaPct);
void opd2515_dpu_set_panel_sleep(int sleep);
void opd2515_touch_set_sleep(int sleep);
void opd2515_touch_post_lock_action(void);
int  opd2515_touch_ctrl_active(void);
}

extern "C" void opd2515_sensors_set_sleep(int sleeping);
extern "C" void opd2515_penchg_set_screen_on(int on);
extern "C" void opd2515_flash_set_screen_off(int off);
extern "C" void opd2515_camera_set_screen_off(int off);
extern "C" void opd2515_dp_set_screen_off(int off);
extern "C" int  opd2515_lpm_is_sleeping(void);

namespace {

constexpr uint64_t kSpmiCorePhys   = 0x0c400000ULL;
constexpr uint64_t kSpmiMapPhys    = 0x0c403000ULL;
constexpr uint64_t kSpmiOwnerPhys  = 0x0c42a000ULL;
constexpr uint64_t kSpmiObsPhys    = 0x0c4c0000ULL;

constexpr uint32_t kPonPpid        = 0x013u; // SID 0, PMK8550 pon_hlos@1300
constexpr uint32_t kVolDownPpid    = 0x18du; // SID 1, PM8550 pinctrl@8800 gpio6
constexpr uint32_t kObsStrideV8    = 0x20u;  // EE 0 base + 0x20 * apid
constexpr uint32_t kObsCmdOff      = 0x00u;
constexpr uint32_t kObsStatusOff   = 0x08u;
constexpr uint32_t kObsRdata0Off   = 0x18u;
constexpr uint32_t kOpExtReadl     = 1u;
constexpr uint32_t kStatusDone     = 1u << 0;
constexpr uint32_t kStatusErrMask  = 0x0eu;

constexpr uint8_t  kRegType        = 0x04u;
constexpr uint8_t  kRegSubtype     = 0x05u;
constexpr uint8_t  kRegIntRtSts    = 0x10u;

// Readable half of the standard QPNP peripheral interrupt block. Only ever read via
// the Observer channel by `btn irqinfo`; 0x14/0x15/0x16 (LATCHED_CLR / EN_SET / EN_CLR)
// are write-only and are deliberately NOT touched - see the IRQ feasibility note above.
constexpr uint8_t  kRegIntSetType  = 0x11u;
constexpr uint8_t  kRegIntPolHigh  = 0x12u;
constexpr uint8_t  kRegIntPolLow   = 0x13u;
constexpr uint8_t  kRegIntLatchSts = 0x18u;
constexpr uint8_t  kRegIntPendSts  = 0x19u;
constexpr uint8_t  kRegIntMidSel   = 0x1au;
constexpr uint8_t  kRegIntPriority = 0x1bu;

constexpr uint8_t  kBitPower       = 1u << 7; // PON bit 7 (active HIGH)
constexpr uint8_t  kBitResin       = 1u << 6; // PON bit 6 (active HIGH -> VolUp on OPD2515)
constexpr uint8_t  kBitGpio        = 1u << 0; // PM8550 GPIO6 bit 0 (active LOW -> VolDown)

constexpr uint16_t kHidVolUp       = 0x00e9u;
constexpr uint16_t kHidVolDown     = 0x00eau;
constexpr uint16_t kHidPower       = 0x0030u;

// ---------------------------------------------------------------------------
// Adaptive screen-off poll pacing (periodic wake-source reduction).
//
// Screen-on behaviour is untouched. While the OLED is off the observer poll used to
// run at a fixed 30 ms (33 wakeups/s forever), which is one of the periodic wake
// sources that keeps the SoC from accumulating long idle windows. It now backs off
// to kPollMsSlowDefault once the screen has been off for cfg.slowEntryMs and nothing
// has happened for cfg.burstMs, and snaps back to the fast cadence on the first
// non-idle sample. Rollback to the old fixed 30 ms: boot-arg `btn-poll-slow=0`
// (or `=30`), or `btn poll off` on the USB console.
//
// The state machine itself lives in Opd2515ButtonPaceProto.h so it can be exercised
// on the host by tests/btn_pace_host_test.cpp.
// ---------------------------------------------------------------------------
constexpr uint32_t kPollMsScreenOn      = opd2515_btn::kLegacyScreenOnMs; // 25 ms, OLED lit
constexpr uint32_t kPollMsEdge          = opd2515_btn::kLegacyEdgeMs;     // 15 ms, debounce
constexpr uint32_t kPollMsLpm           = opd2515_btn::kLegacyLpmMs;      // 150 ms, `pm sleep`
constexpr uint32_t kPollMsScreenOffFast = opd2515_btn::kLegacyOffMs;      // 30 ms == rollback value
constexpr uint32_t kPollMsSlowDefault   = 200u;  // adaptive screen-off idle period. 200 ms (not 300)
                                                 // keeps the worst-case press->OLED-on path at
                                                 // 200 ms detect + 45 ms release-confirm = 245 ms,
                                                 // inside the <300 ms wake budget, while still
                                                 // removing ~85% of this thread's timer wakeups.
constexpr uint32_t kPollMsSlowMin       = 30u;   // <= fast means "adaptive disabled"
constexpr uint32_t kPollMsSlowMax       = 1000u;
constexpr uint32_t kSlowEntryMs         = 3000u; // stay fast for 3 s after screen-off (matches the
                                                 // opd2515_buttons_is_sleep_paced() lock-render grace)
constexpr uint32_t kBurstMs             = 1500u; // stay fast for 1.5 s after any non-idle sample

opd2515_btn::PaceConfig makePaceConfig(uint32_t slowMs) {
    opd2515_btn::PaceConfig cfg;
    cfg.screenOnMs  = kPollMsScreenOn;
    cfg.edgeMs      = kPollMsEdge;
    cfg.lpmMs       = kPollMsLpm;
    cfg.offFastMs   = kPollMsScreenOffFast;
    cfg.offSlowMs   = slowMs;
    cfg.slowEntryMs = kSlowEntryMs;
    cfg.burstMs     = kBurstMs;
    return cfg;
}

enum PwrMode : uint32_t {
    kPwrToggle = 0, // Tablet-style toggle: ON -> Lock+OLED off; OFF -> OLED on+full wake
    kPwrWake   = 1, // Wake pulse + refresh backlight
    kPwrLock   = 2, // Ctrl+Cmd+Q lock screen
    kPwrHid    = 3, // Consumer Power (0x0030)
    kPwrBl     = 4, // Cycle OLED brightness
};
volatile uint32_t gScreenOff = 0;
volatile uint64_t gScreenOffSinceAbs = 0ULL;
IOLock *gScreenLock = nullptr;
volatile uint32_t gSavedKeepalive = 45u;

// Gunyah EL2 ISV=1 compliant non-writeback 32-bit MMIO primitives.
__attribute__((noinline))
uint32_t mmioRd32(volatile uint8_t *base, uint32_t off) {
    uint32_t val = 0;
    volatile uint8_t *addr = base + off;
    __asm__ volatile("ldr %w0, [%1]\n\tdsb ld" : "=r"(val) : "r"(addr) : "memory");
    return val;
}

__attribute__((noinline))
void mmioWr32(volatile uint8_t *base, uint32_t off, uint32_t val) {
    volatile uint8_t *addr = base + off;
    __asm__ volatile("dsb st\n\tstr %w0, [%1]\n\tdsb sy" :: "r"(val), "r"(addr) : "memory");
}

IOMemoryMap *mapMmio(uint64_t phys, uint64_t size, volatile uint8_t **outVa, bool readOnly) {
    IODeviceMemory *mem = IODeviceMemory::withRange(phys, size);
    if (!mem) return nullptr;
    IOOptionBits opts = kIOMapAnywhere | kIOMapInhibitCache;
    if (readOnly) opts |= kIOMapReadOnly;
    IOMemoryMap *m = mem->map(opts);
    mem->release();
    if (!m || !m->getVirtualAddress()) {
        OSSafeReleaseNULL(m);
        return nullptr;
    }
    *outVa = reinterpret_cast<volatile uint8_t *>(m->getVirtualAddress());
    return m;
}

struct ButtonState {
    bool discovered;
    uint32_t spmiVer;
    uint32_t spmiFeat;
    uint32_t maxApids;
    uint32_t validApids;
    int32_t ponApid;
    int32_t volDownApid;
    uint32_t ponMap;
    uint32_t volDownMap;
    uint32_t ponOwner;
    uint32_t volDownOwner;

    IOMemoryMap *obsMap;
    volatile uint8_t *obsVa;

    volatile uint32_t running;
    volatile uint32_t stopReq;
    volatile uint32_t swapVol;
    volatile uint32_t dynamicVol;
    volatile uint32_t displayRot;
    volatile uint32_t pwrMode;
    volatile uint32_t logEdges;

    uint8_t lastPonSts;
    uint8_t lastGpioSts;
    uint32_t polls;
    uint32_t readErrs;
    uint32_t pressMask; // bit0=Power, bit1=VolUp, bit2=VolDown
    uint32_t pwrCount;
    uint32_t volUpCount;
    uint32_t volDownCount;

    // Adaptive screen-off pacing. slowMs <= kPollMsScreenOffFast disables it entirely.
    volatile uint32_t slowMs;
    uint32_t slowPolls;   // samples taken at the slow cadence
    uint32_t fastPolls;   // samples taken at 15/25/30 ms
    uint32_t burstEnters; // slow -> fast transitions caused by a non-idle sample
};

static ButtonState gBtn = {
    false, 0, 0, 0, 0, -1, -1, 0, 0, 0, 0,
    nullptr, nullptr, 0, 0, 0, 1, 0, kPwrToggle, 1,
    0, 0xff, 0, 0, 0, 0, 0, 0,
    kPollMsSlowDefault, 0, 0, 0
};

// Milliseconds the OLED has been off, or 0 while it is lit / before the first transition.
uint32_t screenOffElapsedMs() {
    if (__atomic_load_n(&gScreenOff, __ATOMIC_ACQUIRE) == 0u) return 0u;
    const uint64_t since = __atomic_load_n(&gScreenOffSinceAbs, __ATOMIC_ACQUIRE);
    const uint64_t now = mach_absolute_time();
    if (since == 0ULL || now <= since) return 0u;
    uint64_t ns = 0ULL;
    absolutetime_to_nanoseconds(now - since, &ns);
    const uint64_t ms = ns / NSEC_PER_MSEC;
    return (ms > 0xffffffffULL) ? 0xffffffffu : static_cast<uint32_t>(ms);
}

// Pure read-only discovery (0 MMIO writes). Safe to run automatically at boot.
void discoverButtonsReadOnly() {
    if (gBtn.discovered) return;
    gBtn.discovered = true;

    volatile uint8_t *core = nullptr, *cmap = nullptr, *own = nullptr;
    IOMemoryMap *mCore = mapMmio(kSpmiCorePhys,  0x1000, &core, true);
    IOMemoryMap *mMap  = mapMmio(kSpmiMapPhys,   0x8000, &cmap, true);
    IOMemoryMap *mOwn  = mapMmio(kSpmiOwnerPhys, 0x8000, &own,  true);
    if (!mCore || !mMap || !mOwn) {
        OSSafeReleaseNULL(mCore); OSSafeReleaseNULL(mMap); OSSafeReleaseNULL(mOwn);
        return;
    }

    gBtn.spmiVer  = mmioRd32(core, 0x0000u);
    gBtn.spmiFeat = mmioRd32(core, 0x0004u);
    const bool v8 = ((gBtn.spmiVer >> 28) & 0xfu) >= 8u;
    gBtn.maxApids = v8 ? (gBtn.spmiFeat & 0x1fffu) : (gBtn.spmiFeat & 0x7ffu);
    if (gBtn.maxApids == 0u || gBtn.maxApids > 4096u) gBtn.maxApids = 2048u;

    for (uint32_t apid = 0; apid < gBtn.maxApids; ++apid) {
        uint32_t m = mmioRd32(cmap, apid * 4u);
        if (m == 0u || m == 0xffffffffu) continue;
        gBtn.validApids++;
        uint32_t ppid = v8 ? (m & 0xfffu) : ((m >> 8) & 0xfffu);
        uint32_t o = mmioRd32(own, apid * 4u);
        uint32_t ee = o & 7u;
        bool irqOwn = v8 ? ((m >> 31) != 0u) : (((m >> 24) & 1u) != 0u);
        if (ppid == kPonPpid) {
            if (gBtn.ponApid < 0 || ee == 0u || irqOwn) {
                gBtn.ponApid = static_cast<int32_t>(apid);
                gBtn.ponMap = m;
                gBtn.ponOwner = o;
            }
        } else if (ppid == kVolDownPpid) {
            if (gBtn.volDownApid < 0 || ee == 0u || irqOwn) {
                gBtn.volDownApid = static_cast<int32_t>(apid);
                gBtn.volDownMap = m;
                gBtn.volDownOwner = o;
            }
        }
    }

    OSSafeReleaseNULL(mCore);
    OSSafeReleaseNULL(mMap);
    OSSafeReleaseNULL(mOwn);
}

bool ensureObsMapped() {
    if (gBtn.obsVa) return true;
    gBtn.obsMap = mapMmio(kSpmiObsPhys, 0x40000u, &gBtn.obsVa, false); // EE=0 window (256 KiB = 8192 APIDs)
    return gBtn.obsVa != nullptr;
}

// Read 1 byte from PMIC peripheral via SPMI v8.0 Observer (EE=0, read-only bus op).
int spmiObsRead8(int32_t apid, uint8_t regAddr, uint8_t &outVal, uint32_t *outSts = nullptr) {
    if (apid < 0 || static_cast<uint32_t>(apid) >= 4096u) return -1;
    if (!ensureObsMapped()) return -2;
    const uint32_t base = static_cast<uint32_t>(apid) * kObsStrideV8;
    const uint32_t cmd = (kOpExtReadl << 27) | (static_cast<uint32_t>(regAddr) << 4) | 0u;
    mmioWr32(gBtn.obsVa, base + kObsCmdOff, cmd);
    for (uint32_t i = 0; i < 20000u; ++i) {
        uint32_t st = mmioRd32(gBtn.obsVa, base + kObsStatusOff);
        if (st & kStatusDone) {
            if (outSts) *outSts = st;
            if (st & kStatusErrMask) return -3;
            outVal = static_cast<uint8_t>(mmioRd32(gBtn.obsVa, base + kObsRdata0Off) & 0xffu);
            return 0;
        }
    }
    return -4;
}

uint32_t readLiveMask(uint8_t &ponSts, uint8_t &gpioSts, int &rcPon, int &rcGpio) {
    ponSts = 0;
    gpioSts = 0xff;
    rcPon = (gBtn.ponApid >= 0) ? spmiObsRead8(gBtn.ponApid, kRegIntRtSts, ponSts) : -1;
    rcGpio = (gBtn.volDownApid >= 0) ? spmiObsRead8(gBtn.volDownApid, kRegIntRtSts, gpioSts) : -1;
    uint32_t mask = 0;
    if (rcPon == 0) {
        if (ponSts & kBitPower) mask |= (1u << 0);
        if (ponSts & kBitResin) mask |= (1u << 1);
    }
    if (rcGpio == 0) {
        if ((gpioSts & kBitGpio) == 0u) mask |= (1u << 2); // active LOW
    }
    if (gBtn.swapVol) {
        uint32_t u = (mask >> 1) & 1u;
        uint32_t d = (mask >> 2) & 1u;
        mask = (mask & 1u) | (d << 1) | (u << 2);
    }
    return mask;
}

extern "C" void opd2515_buttons_set_screen_off(int off, const char *reason);
extern "C" int  opd2515_buttons_is_screen_off(void);
extern "C" int  opd2515_buttons_is_sleep_paced(void);

void applyScreenOffState(bool wantOff, const char *reason) {
    // Hall and power events come from different threads. Complete one DSI
    // transition before starting another, including the post-lock delay.
    if (!gScreenLock) return;
    IOLockLock(gScreenLock);
    const bool wasOff = (__atomic_load_n(&gScreenOff, __ATOMIC_ACQUIRE) != 0u);
    if (wantOff == wasOff) { IOLockUnlock(gScreenLock); return; }
    const char *src = reason ? reason : "btn";
    if (wantOff) {
        uint32_t ka = opd2515_kbd_get_keepalive();
        if (ka > 0) __atomic_store_n(&gSavedKeepalive, ka, __ATOMIC_RELEASE);
        __atomic_store_n(&gScreenOffSinceAbs, mach_absolute_time(), __ATOMIC_RELEASE);
        __atomic_store_n(&gScreenOff, 1u, __ATOMIC_RELEASE);
        opd2515_kbd_set_keepalive(0u);
        bool usedUnlockAction = (opd2515_touch_ctrl_active() != 0);
        if (usedUnlockAction) {
            // Path 2B: let OPDTouchControl invoke SACSwitchToLoginWindow() (when OPDUnlock ON)
            // or SACLockScreenImmediate() (when OFF) — avoids Ctrl+Cmd+Q double-lock!
            opd2515_touch_post_lock_action();
            IOSleep(150);
        } else {
            opd2515_hid_key_tap(0x09u, 0x14u); // Fallback Ctrl+Cmd+Q lock screen
        }
        opd2515_touch_set_sleep(1);
        opd2515_dpu_set_panel_sleep(1);
        opd2515_sensors_set_sleep(1);      // Pause continuous IMU/ALS streams while screen is off (Hall stays active)
        opd2515_penchg_set_screen_on(0);   // Switch MT5806 to slow scan while screen is off
        opd2515_flash_set_screen_off(1);   // Force rear torch OFF on display sleep
        opd2515_camera_set_screen_off(1);  // Power down camera rails on display sleep
        opd2515_dp_set_screen_off(1);      // Pause external DP stream & audio cleanly on sleep
        if (gBtn.logEdges) {
            sm8845_usbcon_printf("\r\n[%s] SCREEN OFF (%s + panel sleep requested + touch/IMU paused)\r\n",
                                 src, usedUnlockAction ? "OPDUnlock Path2B" : "Ctrl+Cmd+Q");
        }
    } else {
        uint32_t ka = __atomic_load_n(&gSavedKeepalive, __ATOMIC_ACQUIRE);
        opd2515_dpu_set_panel_sleep(0);
        __atomic_store_n(&gScreenOff, 0u, __ATOMIC_RELEASE);
        opd2515_kbd_set_keepalive(ka ? ka : 45u);
        opd2515_touch_set_sleep(0);
        opd2515_sensors_set_sleep(0);      // Resume IMU/ALS streams on screen wake
        opd2515_penchg_set_screen_on(1);   // Switch MT5806 back to fast scan while screen is on
        opd2515_flash_set_screen_off(0);   // Re-allow rear torch when screen is on
        opd2515_dp_set_screen_off(0);      // Resume external DP display if still connected
        opd2515_kbd_send_wake();           // Full macOS display wake
        if (gBtn.logEdges) {
            sm8845_usbcon_printf("\r\n[%s] SCREEN ON (OLED restored + IMU resumed + full wake)\r\n", src);
        }
    }
    IOLockUnlock(gScreenLock);
}

void handleButtonTransition(uint32_t prev, uint32_t now, bool &comboUsed) {
    const uint32_t pressed  = now & ~prev;
    const uint32_t released = prev & ~now;
    const bool pwrHeld = (now & 1u) != 0u;

    if (pressed & (1u << 0)) {
        comboUsed = false;
        gBtn.pwrCount++;
    }
    if (pressed & (1u << 1)) {
        gBtn.volUpCount++;
        if (pwrHeld) {
            comboUsed = true;
            opd2515_dpu_step_backlight(+15);
            if (gBtn.logEdges) sm8845_usbcon_printf("\r\n[btn] COMBO Power+VolUp -> OLED brightness +15%%\r\n");
        } else {
            opd2515_hid_consumer_set(kHidVolUp);
            if (gBtn.logEdges) sm8845_usbcon_printf("\r\n[btn] VolUp DOWN (HID 0x00e9)\r\n");
        }
    }
    if (released & (1u << 1)) {
        opd2515_hid_consumer_set(0);
        if (gBtn.logEdges) sm8845_usbcon_printf("[btn] VolUp UP\r\n");
    }
    if (pressed & (1u << 2)) {
        gBtn.volDownCount++;
        if (pwrHeld) {
            comboUsed = true;
            opd2515_dpu_step_backlight(-15);
            if (gBtn.logEdges) sm8845_usbcon_printf("\r\n[btn] COMBO Power+VolDown -> OLED brightness -15%%\r\n");
        } else {
            opd2515_hid_consumer_set(kHidVolDown);
            if (gBtn.logEdges) sm8845_usbcon_printf("\r\n[btn] VolDown DOWN (HID 0x00ea)\r\n");
        }
    }
    if (released & (1u << 2)) {
        opd2515_hid_consumer_set(0);
        if (gBtn.logEdges) sm8845_usbcon_printf("[btn] VolDown UP\r\n");
    }
    if (released & (1u << 0)) {
        if (!comboUsed) {
            uint32_t pm = __atomic_load_n(&gBtn.pwrMode, __ATOMIC_ACQUIRE);
            if (pm == kPwrToggle) {
                bool wasOff = (__atomic_load_n(&gScreenOff, __ATOMIC_ACQUIRE) != 0);
                applyScreenOffState(!wasOff, "btn");
            } else if (pm == kPwrWake) {
                if (opd2515_buttons_is_screen_off()) applyScreenOffState(false, "btn");
                else opd2515_kbd_send_wake();
                if (gBtn.logEdges) sm8845_usbcon_printf("\r\n[btn] Power tap -> full display wake (PM+F19+nudge+BL)\r\n");
            } else if (pm == kPwrLock) {
                opd2515_hid_key_tap(0x09u, 0x14u); // Ctrl+Cmd+Q
                if (gBtn.logEdges) sm8845_usbcon_printf("\r\n[btn] Power tap -> Lock Screen (Ctrl+Cmd+Q)\r\n");
            } else if (pm == kPwrHid) {
                opd2515_hid_consumer_set(kHidPower);
                IOSleep(25);
                opd2515_hid_consumer_set(0);
                if (gBtn.logEdges) sm8845_usbcon_printf("\r\n[btn] Power tap -> HID Power (0x0030)\r\n");
            } else if (pm == kPwrBl) {
                static int32_t stepDir = 25;
                if (opd2515_buttons_is_screen_off()) applyScreenOffState(false, "btn");
                opd2515_dpu_step_backlight(stepDir);
                stepDir = (stepDir > 0) ? -25 : 25;
                if (gBtn.logEdges) sm8845_usbcon_printf("\r\n[btn] Power tap -> toggle OLED brightness\r\n");
            }
        }
    }
}

void buttonPollThread(void *, wait_result_t) {
    discoverButtonsReadOnly();
    uint32_t stableMask = 0, candMask = 0, candCnt = 0;
    bool comboUsed = false;
    // True while the *previous* IOSleep ran at the slow screen-off cadence. A press can then no
    // longer be confirmed by a second sample within human reaction time, so the slow phase accepts
    // an edge on a single sample and immediately drops back to the fast cadence to track the rest
    // of the press/release sequence. This is safe against observer failures by construction:
    // readLiveMask() leaves pon=0 / gpio=0xff on a failed read, which decodes to "no key pressed"
    // for both the active-HIGH PON bits and the active-LOW GPIO bit, so a read error can never
    // synthesize a press - only drop one.
    opd2515_btn::PaceState pace;
    pace.init();
    sm8845_usbcon_printf("\r\n[btn] 40Hz SPMI v8 observer poll STARTED (PON=APID%d VOLDOWN=APID%d slow=%ums)\r\n",
                         gBtn.ponApid, gBtn.volDownApid, __atomic_load_n(&gBtn.slowMs, __ATOMIC_ACQUIRE));
    while (!__atomic_load_n(&gBtn.stopReq, __ATOMIC_ACQUIRE)) {
        uint8_t pon = 0, gpio = 0xff;
        int rcP = 0, rcG = 0;
        uint32_t raw = readLiveMask(pon, gpio, rcP, rcG);
        gBtn.polls++;
        gBtn.lastPonSts = pon;
        gBtn.lastGpioSts = gpio;
        if (rcP != 0 || rcG != 0) {
            gBtn.readErrs++;
            if (gBtn.readErrs >= 20u && gBtn.polls <= 25u) {
                sm8845_usbcon_printf("\r\n[btn] observer read errors (%d/%d), stopping poll safely\r\n", rcP, rcG);
                break;
            }
        }
        if (raw == candMask) {
            if (candCnt < 2u) candCnt++;
        } else {
            candMask = raw;
            candCnt = 1u;
        }
        // Two identical samples are required at every fast cadence (unchanged). Only a sample that
        // arrives right after a slow-cadence sleep is accepted on its own - waiting for a second
        // 250 ms sample would turn every press into a >=500 ms hold.
        const uint32_t needStable = opd2515_btn::paceNeedStable(pace);
        if (candCnt >= needStable && candMask != stableMask) {
            uint32_t prev = stableMask;
            stableMask = candMask;
            gBtn.pressMask = stableMask;
            handleButtonTransition(prev, stableMask, comboUsed);
        }

        opd2515_btn::PaceInput pin;
        pin.rawMask     = raw;
        pin.edgePending = (candMask != stableMask);
        pin.lpmSleeping = (opd2515_lpm_is_sleeping() != 0);
        pin.screenOff   = (__atomic_load_n(&gScreenOff, __ATOMIC_ACQUIRE) != 0u);
        pin.screenOffMs = screenOffElapsedMs();
        const opd2515_btn::PaceConfig cfg =
            makePaceConfig(__atomic_load_n(&gBtn.slowMs, __ATOMIC_ACQUIRE));
        const uint32_t pollMs = opd2515_btn::paceStep(cfg, pace, pin);
        gBtn.slowPolls   = pace.slowPolls;
        gBtn.fastPolls   = pace.fastPolls;
        gBtn.burstEnters = pace.burstEnters;
        IOSleep(pollMs);
    }
    opd2515_hid_consumer_set(0);
    __atomic_store_n(&gBtn.running, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&gBtn.stopReq, 0u, __ATOMIC_RELEASE);
    sm8845_usbcon_printf("\r\n[btn] poll STOPPED\r\n");
    thread_terminate(current_thread());
}

enum BtnCmdMode : uint32_t {
    kCmdStatus = 1,
    kCmdProbe  = 2,
    kCmdWatch  = 3,
    kCmdScan   = 4,
    kCmdTapPwr = 5,
    kCmdRtcRo  = 6,
    kCmdIrqInfo = 7,
};

volatile uint32_t gCmdBusy = 0;
volatile uint32_t gCmdMode = 0;

void btnCmdWorker(void *, wait_result_t) {
    uint32_t mode = __atomic_load_n(&gCmdMode, __ATOMIC_ACQUIRE);
    discoverButtonsReadOnly();

    if (mode == kCmdStatus) {
        static const char *const kPmNames[] = { "toggle", "wake", "lock", "power", "bl" };
        uint32_t pm = gBtn.pwrMode < 5u ? gBtn.pwrMode : 0u;
        sm8845_usbcon_printf(
            "\r\n[btn] SPMI ver=0x%08x feat=0x%08x maxApids=%u valid=%u | PON=APID%d(map=0x%08x own=0x%x) VOLDOWN=APID%d(map=0x%08x own=0x%x)\r\n"
            "[btn] poll=%u polls=%u errs=%u raw=(pon=0x%02x gpio=0x%02x) mask=0x%x cnt=(pwr=%u up=%u dn=%u) pwrMode=%s screenOff=%u swap=%u dynVol=%u rot=%u\r\n",
            gBtn.spmiVer, gBtn.spmiFeat, gBtn.maxApids, gBtn.validApids,
            gBtn.ponApid, gBtn.ponMap, gBtn.ponOwner,
            gBtn.volDownApid, gBtn.volDownMap, gBtn.volDownOwner,
            gBtn.running, gBtn.polls, gBtn.readErrs, gBtn.lastPonSts, gBtn.lastGpioSts, gBtn.pressMask,
            gBtn.pwrCount, gBtn.volUpCount, gBtn.volDownCount, kPmNames[pm],
            __atomic_load_n(&gScreenOff, __ATOMIC_ACQUIRE), gBtn.swapVol, gBtn.dynamicVol, gBtn.displayRot * 90u);
        const uint32_t slow = __atomic_load_n(&gBtn.slowMs, __ATOMIC_ACQUIRE);
        const uint32_t fastP = gBtn.fastPolls, slowP = gBtn.slowPolls;
        const uint32_t totalP = (fastP + slowP) ? (fastP + slowP) : 1u;
        sm8845_usbcon_printf(
            "[btn] pacing: on=%ums edge=%ums lpm=%ums off_fast=%ums off_slow=%ums(%s) entry=%ums burst=%ums"
            " | samples fast=%u slow=%u (%u%% slow) bursts=%u offFor=%ums\r\n",
            kPollMsScreenOn, kPollMsEdge, kPollMsLpm, kPollMsScreenOffFast, slow,
            (slow > kPollMsScreenOffFast) ? "adaptive" : "disabled",
            kSlowEntryMs, kBurstMs, fastP, slowP, (slowP * 100u) / totalP,
            gBtn.burstEnters, screenOffElapsedMs());
    } else if (mode == kCmdIrqInfo) {
        // ZERO-WRITE feasibility probe for the deferred PMIC-interrupt route (see file header).
        // Reads only the readable half of the QPNP interrupt block plus the arbiter ownership
        // fields; writes nothing anywhere, so it is safe to run on a production device.
        sm8845_usbcon_printf("\r\n[btn] === PMIC IRQ feasibility probe (0 writes) ===\r\n");
        auto dumpIrq = [](const char *tag, int32_t apid, uint32_t own, uint32_t map) {
            if (apid < 0) {
                sm8845_usbcon_printf("[btn]   %-7s: APID not found\r\n", tag);
                return;
            }
            const uint32_t ee = own & 7u;
            const bool irqOwner = ((map >> 31) != 0u);
            uint8_t setType = 0, polHi = 0, polLo = 0, latch = 0, pend = 0, mid = 0, prio = 0, rt = 0;
            int rcS = spmiObsRead8(apid, kRegIntSetType,  setType);
            int rcH = spmiObsRead8(apid, kRegIntPolHigh,  polHi);
            int rcL = spmiObsRead8(apid, kRegIntPolLow,   polLo);
            int rcA = spmiObsRead8(apid, kRegIntLatchSts, latch);
            int rcP = spmiObsRead8(apid, kRegIntPendSts,  pend);
            int rcM = spmiObsRead8(apid, kRegIntMidSel,   mid);
            int rcR = spmiObsRead8(apid, kRegIntPriority, prio);
            int rcT = spmiObsRead8(apid, kRegIntRtSts,    rt);
            sm8845_usbcon_printf(
                "[btn]   %-7s APID=%d own=0x%x ee=%u irq_owner=%u write_chan=%s\r\n"
                "[btn]            SET_TYPE=0x%02x(%d) POL_HI=0x%02x(%d) POL_LO=0x%02x(%d) MID_SEL=0x%02x(%d) PRIO=0x%02x(%d)\r\n"
                "[btn]            RT_STS=0x%02x(%d) LATCHED_STS=0x%02x(%d) PENDING_STS=0x%02x(%d)\r\n",
                tag, apid, own, ee, irqOwner ? 1u : 0u,
                (ee == 0u) ? "APPS-EE0-OWNED" : "NOT-OWNED-BY-EE0",
                setType, rcS, polHi, rcH, polLo, rcL, mid, rcM, prio, rcR,
                rt, rcT, latch, rcA, pend, rcP);
        };
        dumpIrq("PON", gBtn.ponApid, gBtn.ponOwner, gBtn.ponMap);
        dumpIrq("VOLDOWN", gBtn.volDownApid, gBtn.volDownOwner, gBtn.volDownMap);
        sm8845_usbcon_printf(
            "[btn]   Next steps need facts this tree does NOT have: SPMI_PIC base, EE0 periph_irq\r\n"
            "[btn]   GIC SPI number, and the PDC range for it. Capture them from the Android\r\n"
            "[btn]   live DTS (spmi@c400000 reg/reg-names/interrupts + pdc ranges) before any write.\r\n"
            "[btn]   If PENDING_STS tracks a physical press here, the PMIC side is already enabled\r\n"
            "[btn]   by XBL and only the arbiter/GIC/PDC plumbing is missing.\r\n");
    } else if (mode == kCmdScan) {
        // Dump all SID 0 and SID 1 APIDs matching PON/GPIO ranges purely read-only
        volatile uint8_t *cmap = nullptr, *own = nullptr;
        IOMemoryMap *mMap = mapMmio(kSpmiMapPhys, 0x8000, &cmap, true);
        IOMemoryMap *mOwn = mapMmio(kSpmiOwnerPhys, 0x8000, &own, true);
        if (mMap && mOwn) {
            sm8845_usbcon_printf("\r\n[btn] === Full SPMI v8 SID0/SID1 PON & GPIO APID Scan (0..%u) ===\r\n", gBtn.maxApids);
            uint32_t shown = 0;
            for (uint32_t a = 0; a < gBtn.maxApids; ++a) {
                uint32_t m = mmioRd32(cmap, a * 4u);
                if (m == 0u || m == 0xffffffffu) continue;
                uint32_t ppid = m & 0xfffu;
                uint32_t sid = (ppid >> 8) & 0xfu;
                uint32_t pid = ppid & 0xffu;
                if ((sid == 0u && (pid <= 0x20u || (pid >= 0xb8u && pid <= 0xc0u))) ||
                    (sid == 1u && (pid >= 0x88u && pid <= 0x95u))) {
                    uint32_t o = mmioRd32(own, a * 4u);
                    sm8845_usbcon_printf("[btn]   APID=%-4u PPID=0x%03x (sid=%u pid=0x%02x) map=0x%08x own=0x%x\r\n",
                                         a, ppid, sid, pid, m, o);
                    if (++shown >= 32u) break;
                }
            }
            sm8845_usbcon_printf("[btn] scan done (shown=%u)\r\n", shown);
        }
        OSSafeReleaseNULL(mMap); OSSafeReleaseNULL(mOwn);
    } else if (mode == kCmdProbe) {
        sm8845_usbcon_printf("\r\n[btn] === SPMI v8 Observer Single-Shot Probe ===\r\n");
        auto probeOne = [](const char *tag, int32_t apid) {
            if (apid < 0) {
                sm8845_usbcon_printf("[btn]   %-7s: APID not found\r\n", tag);
                return;
            }
            uint8_t ty = 0, sub = 0, rt = 0;
            uint32_t st0 = 0, st1 = 0, st2 = 0;
            int r0 = spmiObsRead8(apid, kRegType, ty, &st0);
            int r1 = spmiObsRead8(apid, kRegSubtype, sub, &st1);
            int r2 = spmiObsRead8(apid, kRegIntRtSts, rt, &st2);
            sm8845_usbcon_printf("[btn]   %-7s APID=%d: TYPE=0x%02x(rc=%d st=0x%x) SUB=0x%02x(rc=%d) RT_STS=0x%02x(rc=%d st=0x%x)\r\n",
                                 tag, apid, ty, r0, st0, sub, r1, rt, r2, st2);
        };
        probeOne("PON", gBtn.ponApid);
        probeOne("VOLDOWN", gBtn.volDownApid);
    } else if (mode == kCmdWatch) {
        sm8845_usbcon_printf("\r\n[btn] Watching Power/Vol+/Vol- for 8s (press physical keys now!)...\r\n");
        uint32_t prev = 0xffffffffu;
        for (uint32_t i = 0; i < 160u; ++i) {
            uint8_t pon = 0, gpio = 0xff;
            int rP = 0, rG = 0;
            uint32_t m = readLiveMask(pon, gpio, rP, rG);
            if (m != prev || i == 0u) {
                sm8845_usbcon_printf("[btn]   t=%4ums pon=0x%02x(rc=%d) gpio=0x%02x(rc=%d) -> PWR=%u VOL+=%u VOL-=%u\r\n",
                                     i * 50u, pon, rP, gpio, rG, m & 1u, (m >> 1) & 1u, (m >> 2) & 1u);
                prev = m;
            }
            IOSleep(50);
        }
        sm8845_usbcon_printf("[btn] Watch finished.\r\n");
    } else if (mode == kCmdTapPwr) {
        bool combo = false;
        handleButtonTransition(0u, 1u, combo);
        IOSleep(40);
        handleButtonTransition(1u, 0u, combo);
    } else if (mode == kCmdRtcRo) {
        // Pure read-only SPMI v8 probe of pmk8550@0/rtc@6100 (PPID 0x061) & sdam@7100 (PPID 0x071)
        volatile uint8_t *cmap = nullptr, *own = nullptr;
        IOMemoryMap *mMap = mapMmio(kSpmiMapPhys, 0x8000, &cmap, true);
        IOMemoryMap *mOwn = mapMmio(kSpmiOwnerPhys, 0x8000, &own, true);
        int32_t rtcApid = -1, sdamApid = -1;
        uint32_t rtcOwn = 0, sdamOwn = 0;
        if (mMap && mOwn) {
            for (uint32_t a = 0; a < gBtn.maxApids; ++a) {
                uint32_t m = mmioRd32(cmap, a * 4u);
                if (m == 0u || m == 0xffffffffu) continue;
                uint32_t ppid = m & 0xfffu;
                uint32_t o = mmioRd32(own, a * 4u);
                uint32_t ee = o & 7u;
                if (ppid == 0x061u && (rtcApid < 0 || ee == 0u)) { rtcApid = static_cast<int32_t>(a); rtcOwn = o; }
                if (ppid == 0x071u && (sdamApid < 0 || ee == 0u)) { sdamApid = static_cast<int32_t>(a); sdamOwn = o; }
            }
        }
        OSSafeReleaseNULL(mMap); OSSafeReleaseNULL(mOwn);
        uint8_t ctrl = 0, r0[4] = {}, r1[4] = {}, s0[4] = {};
        int rcCtrl = -9, rcR0 = -9, rcR1 = -9, rcS = -9;
        if (rtcApid >= 0) {
            rcCtrl = spmiObsRead8(rtcApid, 0x46u, ctrl);
            rcR0 = 0;
            for (unsigned i = 0; i < 4u; ++i) rcR0 |= spmiObsRead8(rtcApid, static_cast<uint8_t>(0x48u + i), r0[i]);
            IOSleep(1100);
            rcR1 = 0;
            for (unsigned i = 0; i < 4u; ++i) rcR1 |= spmiObsRead8(rtcApid, static_cast<uint8_t>(0x48u + i), r1[i]);
        }
        if (sdamApid >= 0) {
            rcS = 0;
            for (unsigned i = 0; i < 4u; ++i) rcS |= spmiObsRead8(sdamApid, static_cast<uint8_t>(0xbcu + i), s0[i]);
        }
        uint32_t sec0 = static_cast<uint32_t>(r0[0]) | (static_cast<uint32_t>(r0[1]) << 8) |
                        (static_cast<uint32_t>(r0[2]) << 16) | (static_cast<uint32_t>(r0[3]) << 24);
        uint32_t sec1 = static_cast<uint32_t>(r1[0]) | (static_cast<uint32_t>(r1[1]) << 8) |
                        (static_cast<uint32_t>(r1[2]) << 16) | (static_cast<uint32_t>(r1[3]) << 24);
        uint32_t cell = static_cast<uint32_t>(s0[0]) | (static_cast<uint32_t>(s0[1]) << 8) |
                        (static_cast<uint32_t>(s0[2]) << 16) | (static_cast<uint32_t>(s0[3]) << 24);
        sm8845_usbcon_printf(
            "\r\n[rtc-ro] rtc(0x061): apid=%d own=0x%x ctrl=0x%02x(rc=%d) sec0=%u(rc=%d) sec1=%u(rc=%d) dt=%d | sdam(0x071): apid=%d own=0x%x cell@bc=0x%08x(rc=%d)\r\n",
            rtcApid, rtcOwn, ctrl, rcCtrl, sec0, rcR0, sec1, rcR1, (int)(sec1 - sec0), sdamApid, sdamOwn, cell, rcS);
    }

    __atomic_store_n(&gCmdBusy, 0u, __ATOMIC_RELEASE);
    thread_terminate(current_thread());
}

void launchCmd(uint32_t mode) {
    if (__atomic_exchange_n(&gCmdBusy, 1u, __ATOMIC_ACQ_REL) != 0) {
        sm8845_usbcon_printf("\r\n[btn] cmd worker busy\r\n");
        return;
    }
    __atomic_store_n(&gCmdMode, mode, __ATOMIC_RELEASE);
    thread_t th = nullptr;
    if (kernel_thread_start(btnCmdWorker, nullptr, &th) == KERN_SUCCESS) {
        thread_deallocate(th);
    } else {
        __atomic_store_n(&gCmdBusy, 0u, __ATOMIC_RELEASE);
    }
}

void startPolling() {
    if (__atomic_exchange_n(&gBtn.running, 1u, __ATOMIC_ACQ_REL) != 0) {
        sm8845_usbcon_printf("\r\n[btn] already running\r\n");
        return;
    }
    __atomic_store_n(&gBtn.stopReq, 0u, __ATOMIC_RELEASE);
    thread_t th = nullptr;
    if (kernel_thread_start(buttonPollThread, nullptr, &th) == KERN_SUCCESS) {
        thread_deallocate(th);
    } else {
        __atomic_store_n(&gBtn.running, 0u, __ATOMIC_RELEASE);
    }
}

int opd2515BtnUsbconCmd(const char *line) {
    if (strncmp(line, "btn", 3) != 0 || (line[3] != '\0' && line[3] != ' ')) return 0;
    const char *arg = line + 3;
    while (*arg == ' ') ++arg;

    if (*arg == '\0' || strcmp(arg, "status") == 0) { launchCmd(kCmdStatus); return 1; }
    if (strcmp(arg, "help") == 0) {
        sm8845_usbcon_printf(
            "\r\n[btn] SPMI v8.0 physical button commands (Power / Vol+ / Vol-):\r\n"
            "  btn status       - show discovered APIDs & press counters (0 writes)\r\n"
            "  btn scan         - list SID0/SID1 PON & GPIO APIDs in chnl_map (0 writes)\r\n"
            "  btn probe        - read TYPE/SUBTYPE/RT_STS via SPMI v8 Observer\r\n"
            "  btn watch        - live-print physical key presses for 8 seconds\r\n"
            "  btn irqinfo      - PMIC IRQ feasibility probe: EE ownership + INT_* regs (0 writes)\r\n"
            "  btn start | stop - start/stop 40Hz native HID Volume/Power/Brightness polling\r\n"
            "  btn poll <ms|off>- screen-off idle poll period (30..1000 ms, off = fixed 30 ms)\r\n"
            "  btn pwr <toggle|wake|lock|power|bl> - set Power short-press action (default: toggle)\r\n"
            "  btn tap          - simulate a physical Power short-press\r\n"
            "  btn swap <0|1>   - swap VolUp/VolDown mapping\r\n");
        return 1;
    }
    if (strncmp(arg, "poll", 4) == 0 && (arg[4] == '\0' || arg[4] == ' ')) {
        const char *v = arg + 4;
        while (*v == ' ') ++v;
        if (*v != '\0') {
            uint32_t ms = 0u;
            bool valid = true;
            if (strcmp(v, "off") == 0 || strcmp(v, "0") == 0) {
                ms = kPollMsScreenOffFast; // rollback: fixed legacy 30 ms screen-off polling
            } else {
                for (const char *d = v; *d != '\0'; ++d) {
                    if (*d < '0' || *d > '9') { valid = false; break; }
                    ms = ms * 10u + static_cast<uint32_t>(*d - '0');
                    if (ms > kPollMsSlowMax) { ms = kPollMsSlowMax; break; }
                }
                if (ms < kPollMsSlowMin) ms = kPollMsSlowMin;
            }
            if (!valid) {
                sm8845_usbcon_printf("\r\n[btn] usage: btn poll <%u..%u ms | off>\r\n",
                                     kPollMsSlowMin, kPollMsSlowMax);
                return 1;
            }
            __atomic_store_n(&gBtn.slowMs, ms, __ATOMIC_RELEASE);
        }
        const uint32_t cur = __atomic_load_n(&gBtn.slowMs, __ATOMIC_ACQUIRE);
        sm8845_usbcon_printf("\r\n[btn] screen-off idle poll = %u ms (%s; on=%ums edge=%ums lpm=%ums off_fast=%ums)\r\n",
                             cur, (cur > kPollMsScreenOffFast) ? "adaptive" : "fixed/legacy",
                             kPollMsScreenOn, kPollMsEdge, kPollMsLpm, kPollMsScreenOffFast);
        return 1;
    }
    if (strcmp(arg, "irqinfo") == 0) { launchCmd(kCmdIrqInfo); return 1; }
    if (strcmp(arg, "scan") == 0)  { launchCmd(kCmdScan);  return 1; }
    if (strcmp(arg, "probe") == 0) { launchCmd(kCmdProbe); return 1; }
    if (strcmp(arg, "watch") == 0) { launchCmd(kCmdWatch); return 1; }
    if (strcmp(arg, "tap") == 0)   { launchCmd(kCmdTapPwr); return 1; }
    if (strcmp(arg, "rtc_ro") == 0){ launchCmd(kCmdRtcRo);  return 1; }
    if (strcmp(arg, "start") == 0) { startPolling();       return 1; }
    if (strcmp(arg, "stop") == 0)  {
        __atomic_store_n(&gBtn.stopReq, 1u, __ATOMIC_RELEASE);
        sm8845_usbcon_printf("\r\n[btn] stop requested\r\n");
        return 1;
    }
    if (strcmp(arg, "swap 1") == 0) { gBtn.swapVol = 1u; sm8845_usbcon_printf("\r\n[btn] swap=1\r\n"); return 1; }
    if (strcmp(arg, "swap 0") == 0) { gBtn.swapVol = 0u; sm8845_usbcon_printf("\r\n[btn] swap=0\r\n"); return 1; }
    if (strcmp(arg, "dynvol 1") == 0) {
        gBtn.dynamicVol = 1u;
        gBtn.swapVol = (gBtn.displayRot == 2u || gBtn.displayRot == 3u) ? 1u : 0u;
        sm8845_usbcon_printf("\r\n[btn] dynVol=1 rot=%u swap=%u\r\n", gBtn.displayRot * 90u, gBtn.swapVol);
        return 1;
    }
    if (strcmp(arg, "dynvol 0") == 0) {
        gBtn.dynamicVol = 0u;
        gBtn.swapVol = 0u;
        sm8845_usbcon_printf("\r\n[btn] dynVol=0 swap=0\r\n");
        return 1;
    }
    if (strncmp(arg, "pwr ", 4) == 0) {
        const char *m = arg + 4;
        while (*m == ' ') ++m;
        if (strcmp(m, "toggle") == 0)     gBtn.pwrMode = kPwrToggle;
        else if (strcmp(m, "wake") == 0)  gBtn.pwrMode = kPwrWake;
        else if (strcmp(m, "lock") == 0)  gBtn.pwrMode = kPwrLock;
        else if (strcmp(m, "power") == 0) gBtn.pwrMode = kPwrHid;
        else if (strcmp(m, "bl") == 0)    gBtn.pwrMode = kPwrBl;
        else { sm8845_usbcon_printf("\r\n[btn] usage: btn pwr <toggle|wake|lock|power|bl>\r\n"); return 1; }
        sm8845_usbcon_printf("\r\n[btn] pwrMode=%s\r\n", m);
        return 1;
    }
    sm8845_usbcon_printf("\r\n[btn] unknown subcommand; try 'btn help'\r\n");
    return 1;
}

void btnAutoInitThread(void *, wait_result_t) {
    IOSleep(500);
    discoverButtonsReadOnly();
    IOLog("OPD2515-BTN: SPMI v8.0 RO scan: ver=0x%08x maxApids=%u valid=%u PON=APID%d VOLDOWN=APID%d\n",
          gBtn.spmiVer, gBtn.maxApids, gBtn.validApids, gBtn.ponApid, gBtn.volDownApid);

    // boot-arg `btn-poll-slow=<ms>`: screen-off idle observer period.
    //   unset  -> kPollMsSlowDefault (200 ms adaptive)
    //   0 / 30 -> rollback to the legacy fixed 30 ms screen-off polling
    //   else   -> clamped to [kPollMsSlowMin, kPollMsSlowMax]
    unsigned slow = kPollMsSlowDefault;
    if (PE_parse_boot_argn("btn-poll-slow", &slow, sizeof(slow))) {
        if (slow == 0u) {
            slow = kPollMsScreenOffFast;
        } else if (slow < kPollMsSlowMin) {
            slow = kPollMsSlowMin;
        } else if (slow > kPollMsSlowMax) {
            slow = kPollMsSlowMax;
        }
    }
    __atomic_store_n(&gBtn.slowMs, static_cast<uint32_t>(slow), __ATOMIC_RELEASE);
    IOLog("OPD2515-BTN: screen-off idle poll = %u ms (%s), screen-on stays %u ms\n",
          static_cast<uint32_t>(slow),
          (slow > kPollMsScreenOffFast) ? "adaptive" : "fixed/legacy", kPollMsScreenOn);

    unsigned autoStart = 0;
    if (PE_parse_boot_argn("buttons", &autoStart, sizeof(autoStart)) && autoStart != 0 &&
        (gBtn.ponApid >= 0 || gBtn.volDownApid >= 0)) {
        startPolling();
    }
    thread_terminate(current_thread());
}

}  // namespace

extern "C" void opd2515_buttons_set_screen_off(int off, const char *reason) {
    applyScreenOffState(off != 0, reason);
}

// Phase C platform sleep (Opd2515PlatformSleep.cpp) wake-source read.
//
// Strictly read-only: one SPMI v8 Observer OP_EXT_READL per peripheral, zero writes,
// no state mutated here beyond the discovery cache. Returns 0 and fills `outMask`
// (bit0 Power, bit1 VolUp, bit2 VolDown, already swap-corrected) when at least one
// peripheral answered; -1 when the observer channel is dead, in which case *outMask
// is left at 0 so a failed read can never be mistaken for a key press (PON bits are
// active HIGH and the PM8550 GPIO bit is active LOW, so a failed read decodes to
// "nothing pressed" by construction).
//
// Safe to call from the platform-sleep poll loop at 100..200 ms while the rest of the
// driver stack is off; `discoverButtonsReadOnly()` is idempotent and already done.
extern "C" int opd2515_buttons_read_live_mask(uint32_t *outMask) {
    if (!outMask) return -1;
    *outMask = 0u;
    discoverButtonsReadOnly();
    if (gBtn.ponApid < 0 && gBtn.volDownApid < 0) return -1;
    uint8_t pon = 0, gpio = 0xff;
    int rcP = 0, rcG = 0;
    const uint32_t mask = readLiveMask(pon, gpio, rcP, rcG);
    const bool anyOk = (gBtn.ponApid >= 0 && rcP == 0) || (gBtn.volDownApid >= 0 && rcG == 0);
    if (!anyOk) return -1;
    *outMask = mask;
    return 0;
}

extern "C" int opd2515_buttons_is_screen_off(void) {
    return __atomic_load_n(&gScreenOff, __ATOMIC_ACQUIRE) ? 1 : 0;
}

// Delay aggressive 2 fps lock-screen pacing & 1.2 GHz CPU ceiling for 3 s after
// power-button screen-off so SACSwitchToLoginWindow() + OPDUnlockPlugin finish
// rendering the lock UI into the framebuffer while the OLED is dark (prevents
// flashing the pre-lock desktop on quick wake). Active `pm sleep` paces immediately.
extern "C" int opd2515_buttons_is_sleep_paced(void) {
    if (__atomic_load_n(&gScreenOff, __ATOMIC_ACQUIRE) == 0u) return 0;
    if (opd2515_lpm_is_sleeping() != 0) return 1;
    const uint64_t since = __atomic_load_n(&gScreenOffSinceAbs, __ATOMIC_ACQUIRE);
    const uint64_t now = mach_absolute_time();
    if (since == 0ULL || now <= since) return 0;
    uint64_t ns = 0ULL;
    absolutetime_to_nanoseconds(now - since, &ns);
    return (ns >= 3000ULL * NSEC_PER_MSEC) ? 1 : 0;
}

extern "C" void opd2515_buttons_set_display_rotation(uint32_t rot, int dynamicVol) {
    uint32_t r = rot & 3u;
    __atomic_store_n(&gBtn.displayRot, r, __ATOMIC_RELEASE);
    if (dynamicVol >= 0) {
        __atomic_store_n(&gBtn.dynamicVol, dynamicVol ? 1u : 0u, __ATOMIC_RELEASE);
    }
    uint32_t dyn = __atomic_load_n(&gBtn.dynamicVol, __ATOMIC_ACQUIRE);
    // R0/R2.3 hardware-proven OPD2515 volume key geometry:
    //   0°   (Vol+ up, Vol- down)     -> swap=0
    //   90°  (Vol+ right, Vol- left)  -> swap=0
    //   180° (Vol+ down, Vol- up)     -> swap=1
    //   270° (Vol+ left, Vol- right)  -> swap=1
    uint32_t sw = (dyn && (r == 2u || r == 3u)) ? 1u : 0u;
    __atomic_store_n(&gBtn.swapVol, sw, __ATOMIC_RELEASE);
}

extern "C" void opd2515_buttons_init(void) {
    if (!gScreenLock) gScreenLock = IOLockAlloc();
    sm8845_usbcon_register_cmd(opd2515BtnUsbconCmd);
    thread_t th = nullptr;
    if (kernel_thread_start(btnAutoInitThread, nullptr, &th) == KERN_SUCCESS) {
        thread_deallocate(th);
    }
}
