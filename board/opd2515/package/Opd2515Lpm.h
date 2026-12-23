// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO Pad Mini (OPD2515 / SM8845P): Public C hooks for B5 Deep Sleep (LPM) telemetry & coordination.
#ifndef OPD2515_LPM_H
#define OPD2515_LPM_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Register `lpm` serial console commands (zero boot-time MMIO reads or writes).
// `lpm sleepstats` reads SMEM only on the command worker, never on the PSCI idle path.
void opd2515_lpm_init(void);

// Global sleep-window hint used to back off periodic kernel timers (govThread, Buttons).
void opd2515_lpm_set_sleeping(int sleeping);
int  opd2515_lpm_is_sleeping(void);

// Extended PSCI idle counters exported by 0014-opd2515-psci-cpu-idle.patch (ABI-additive).
void opd2515_psci_idle_get_ext(uint64_t *cl5_denied, uint64_t *ss3_denied,
                               uint64_t *c4_fallback, uint32_t *idle_mask,
                               uint32_t *cl0_mask, uint32_t *cl1_mask);

// Dedicated CL5 observability for first-boot "did CL5 actually enter?" (ABI-additive).
void opd2515_psci_idle_get_cl5_obs(uint64_t *enter, uint64_t *try_cnt,
                                   uint64_t *denied, uint64_t *c4_fb,
                                   uint64_t *res_ns, uint64_t *downgrade);

// Manual idle-state delivery (`pm idle wfi|c4|cl5|ss3`). mode: 0=WFI 1=C4 2=CL5 3=SS3.
// Phase C platform sleep raises this to 3 (SS3 param 0x0200b354) only while
// opd-ss3-en=1, and restores the previous mode on wake.
int      opd2515_psci_idle_set_mode(uint32_t mode);
uint32_t opd2515_psci_idle_get_mode(void);

// Phase B/C cross-reset forensics milestone hook (0014-opd2515-psci-cpu-idle.patch).
// The hook is invoked ONLY from opd2515_psci_idle_set_mode(), i.e. on a deliberate
// CL5/SS3 arm (0x40 / 0x50) or disarm (0x41 / 0x51), always from thread context. It is
// never invoked from opd2515_psci_idle_wfi(): that runs inside cpu_idle() with interrupts
// off, while the forensics writer takes a spin lock and polls a synchronous SPMI
// transaction. "Did CL5 actually enter" stays answered by the lock-free counters above.
// Registered by Opd2515PlatformSleep.cpp (which owns the forensics dependency).
void     opd2515_psci_register_forensics_hook(void (*fn)(uint32_t stage_code));
uint64_t opd2515_psci_forensics_marks(void);

#ifdef __cplusplus
}
#endif

#endif // OPD2515_LPM_H
