// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO Pad Mini (OPD2515): kernel registry + serial surface for the s2idle sequencer.
#ifndef OPD2515_SUSPEND_H
#define OPD2515_SUSPEND_H

#include "Opd2515PowerContract.h"

#ifdef __cplusplus
extern "C" {
#endif

// Registers `pm suspendlist` / `pm suspend dryrun` / `pm sleep status`.
// Must be called from an existing init path (Opd2515Rproc.cpp after opd2515_lpm_init).
void opd2515_suspend_init(void);

// Opt-in. Returns 0 on success, <0 if table full / duplicate / not Awake.
int opd2515_power_register(const Opd2515PowerDriver *d);

// Wake source hook (power button / hall lid later, and IOPM HasPoweredOn).
// Safe from IRQ context: only sets a flag the sequencer samples between steps.
void opd2515_suspend_request_cancel(void);

int      opd2515_suspend_dryrun(void);
int      opd2515_suspend_go(void); // prepare+off; platform or fake-sleep rollback; on
uint8_t  opd2515_suspend_state(void);
uint32_t opd2515_suspend_driver_count(void);
int      opd2515_suspend_copy_fail(Opd2515SuspendFail *out);

// 1 when boot-arg opd-sleep-en=1 (macOS sleep → sequencer). Default 0.
uint32_t opd2515_suspend_sleep_enabled(void);

// Flip to 1 when enterPlatformSleep is replaced with real SS3 + PMIC RTC WDT.
// Until then suspend_go() fake-sleeps (prepare/off → immediate Resuming).
void opd2515_suspend_set_platform_live(uint32_t live);

// STUB — see Opd2515Suspend.cpp for the fill-in contract (SS3 + PMIC RTC WDT).
int opd2515_enter_platform_sleep(void);

#ifdef __cplusplus
}
#endif

#endif // OPD2515_SUSPEND_H
