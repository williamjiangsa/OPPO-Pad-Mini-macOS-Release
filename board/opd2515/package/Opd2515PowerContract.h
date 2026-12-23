// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO Pad Mini (OPD2515): two-state driver power contract (s2idle Phase C).
//
// Inspired by onepluspad Sm8750PowerContract.h, rewritten in this tree's style.
// Drivers opt in later; this header is the only API they should depend on.
// Do not call RPMh / PSCI from here — the sequencer owns the global order.
#ifndef OPD2515_POWER_CONTRACT_H
#define OPD2515_POWER_CONTRACT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---------------------------------------------------------------------------
// Two-state model. There is no "idle-but-clocks-on" grey zone in the contract:
// a registered driver is either fully on (bright / operational) or fully off
// (quiesced, IRQs masked, no periodic work). Screen-off callbacks that leave
// DMA running are NOT this contract.
// ---------------------------------------------------------------------------
enum {
    kOpdPowerOff = 0,
    kOpdPowerOn  = 1,
};

// Suggested priority bands (lower number = power OFF first, ON last).
// UFS must go down before anyone drops APPS DDR below the 16.5 GB/s hash floor.
enum {
    kOpdPrioLeaf      = 10u,  // GPU / sensors / misc
    kOpdPrioDisplay   = 20u,
    kOpdPrioAudio     = 30u,
    kOpdPrioNet       = 40u,  // Wi-Fi / BT / USB net / console polling
    kOpdPrioStorage   = 50u,  // UFS quiesce (Auto-Hibern8) BEFORE DDR vote drop
    kOpdPrioInterconnect = 80u,
    kOpdPrioPlatform  = 100u, // RPMh last
};

// Forensics phase/code — SleepForensics (worker B) persists these; we only fill them.
enum {
    kOpdSusPhaseNone     = 0,
    kOpdSusPhasePrepare  = 1,
    kOpdSusPhaseOff      = 2,
    kOpdSusPhaseOn       = 3,
    kOpdSusPhasePlatform = 4,
    kOpdSusPhaseCancel   = 5,
};

enum {
    kOpdSusFailNone     = 0,
    kOpdSusFailPrepare  = 1,
    kOpdSusFailTimeout  = 2,
    kOpdSusFailCancel   = 3,  // informational when cancel is the expected path
    kOpdSusFailOff      = 4,
    kOpdSusFailOn       = 5,
    kOpdSusFailBusy     = 6,
};

// prepare():  0 = this driver can sleep now; <0 = refuse (busy DMA, audio stream, …).
//             Must be idempotent-ish: a following on() restores bright state even
//             if off() was never called (cancel during Preparing).
// off():      actually quiesce. Called only after ALL prepares succeeded and
//             dry-run is false.
// on():       restore bright state. Also the cancel/rollback primitive.
// canCancel:  1 = sequencer may abort before this driver's next op if a wake
//             arrives; 0 = finish the current op then abort (no mid-function
//             yank of a non-cancellable driver).
typedef struct Opd2515PowerDriver {
    const char *name;          // stable tag, e.g. "ufs"; owned by registrant
    uint8_t     priority;
    uint8_t     canCancel;
    int       (*prepare)(void *ctx);
    int       (*off)(void *ctx);
    int       (*on)(void *ctx);
    void       *ctx;
} Opd2515PowerDriver;

// Filled by the sequencer on any failed step. SleepForensics should copy this
// ring to SDAM/disk; do not log PII — name is a static driver tag only.
typedef struct Opd2515SuspendFail {
    char     name[16];
    uint8_t  phase;     // kOpdSusPhase*
    uint8_t  code;      // kOpdSusFail*
    uint32_t elapsedMs;
} Opd2515SuspendFail;

#ifdef __cplusplus
} // extern "C"

namespace opd2515_power_contract {

constexpr uint8_t kOff = kOpdPowerOff;
constexpr uint8_t kOn  = kOpdPowerOn;

} // namespace opd2515_power_contract
#endif

#endif // OPD2515_POWER_CONTRACT_H
