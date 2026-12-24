// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO Pad Mini (OPD2515 / SM8845P): phase C platform sleep (s2idle) entry point.
//
// This is the body of the `enterPlatformSleep()` step that Opd2515Suspend.cpp's
// sequencer reaches once every registered driver reported off. The loop, the risk
// tiers and the wake-source arming logic live in Opd2515PlatformSleepProto.h.
#ifndef OPD2515_PLATFORM_SLEEP_H
#define OPD2515_PLATFORM_SLEEP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Parses boot-args (opd-ss3-en / opd-sleep-poll-ms / opd-sleep-max-s), registers the
// `pm platformsleep ...` console command and wires the PSCI + forensics hooks.
// Idempotent. Does NOT set platform_live (Hot-Toggle: that is `s6 sleep on`).
void opd2515_platform_sleep_init(void);

// PWR-03 Hot-Toggle. 1 = s2idle core may run; 0 = enter() refuses (default).
void opd2515_platform_sleep_set_core(uint32_t on);
uint32_t opd2515_platform_sleep_core_on(void);

// THE platform sleep. Settle with SPMI poll, then 0048 opd2515_s2idle_enter().
// Blocks until a wake source fires, the sequencer cancels, or the deadman expires.
//   returns 0  -> slept and woke normally; sequencer proceeds to Resuming
//   returns <0 -> refused to sleep / bailed out; sequencer still proceeds to Resuming
//                 but records a platform fail
// Must run in thread context with interrupts enabled.
int opd2515_platform_sleep_enter(void);

// Records the kStageResumeDone (0x62) forensics milestone. Call once the sequencer has
// finished every on() and is back in Awake. Safe to call unconditionally / when disarmed.
void opd2515_platform_sleep_resume_done(void);

// 1 if this cycle actually called patch 0048 opd2515_s2idle_enter().
uint32_t opd2515_platform_sleep_did_freeze(void);

// 1 when boot-arg opd-ss3-en=1, i.e. the PSCI idle mode is raised to SS3 (0x0200b354)
// for the duration of the sleep window. Default 0 = park + poll at the existing mode.
uint32_t opd2515_platform_sleep_ss3_enabled(void);

// 1 once `s6 sleep on` armed the core AND the poll/deadman config is usable.
uint32_t opd2515_platform_sleep_armed(void);

#ifdef __cplusplus
}
#endif

#endif // OPD2515_PLATFORM_SLEEP_H
