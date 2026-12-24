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

// Flip to 1 only from `s6 sleep on` (PWR-03). opd-sleep-en alone stays fake.
void opd2515_suspend_set_platform_live(uint32_t live);
uint32_t opd2515_suspend_platform_live(void);

// Body of sequencer enterPlatformSleep: PlatformSleep → 0048 s2idle_enter.
int opd2515_enter_platform_sleep(void);

// Serial Hot-Toggle: leftover after `s6 sleep` (`on`/`off`/`status`). Always 1.
int opd2515_suspend_handle_s6_sleep(const char *arg);

// 1 when seqRequestCancel latched (freeze poll, IRQs off — no locks).
uint32_t opd2515_suspend_cancel_latched(void);

#ifdef __cplusplus
}
#endif

#endif // OPD2515_SUSPEND_H
