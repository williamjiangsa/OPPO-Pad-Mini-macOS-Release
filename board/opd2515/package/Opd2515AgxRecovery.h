// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPD2515 GPU hang-recovery C ABI (IOKit). Default OFF. See Opd2515AgxRecoveryProto.h.
#ifndef OPD2515_AGX_RECOVERY_H
#define OPD2515_AGX_RECOVERY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint32_t opd2515_gpu_recovery_enabled(void);
int      opd2515_gpu_recovery_set_enabled(uint32_t on); // 0/1
uint32_t opd2515_gpu_recovery_gate(void);               // 0 open 1 recovering 2 lost

// 1 = watchdog hang, 2 = CP hang. EINVAL otherwise. No-op recover if disabled.
int      opd2515_gpu_recovery_fault_test(int value);
// Arm next submit of this pid as a real hang culprit. pid>1. ESRCH if none.
int      opd2515_gpu_recovery_fault_hold(int pid);
int      opd2515_gpu_recovery_hold_pid(void);
int      opd2515_gpu_recovery_consume_hold(int pid);

int      opd2515_gpu_recovery_report(uint32_t cause);
int      opd2515_gpu_recovery_smmu_fault(uint32_t conn, uint64_t far);

uint32_t opd2515_gpu_recovery_reports(void);
uint32_t opd2515_gpu_recovery_recoveries(void);
uint32_t opd2515_gpu_recovery_failures(void);
uint32_t opd2515_gpu_recovery_tests(void);
uint32_t opd2515_gpu_recovery_holds(void);
uint32_t opd2515_gpu_recovery_smmu_punish(void);
uint32_t opd2515_gpu_recovery_lost(void);

// 0049 xnu trampoline (default 0). IOKit flips this with gpu_recovery sysctl.
void     opd2515_gpu_recovery_xnu_set_enabled(uint32_t on);
uint32_t opd2515_gpu_recovery_xnu_enabled(void);
void     opd2515_gpu_recovery_set_smmu_hook(void (*fn)(uint64_t far, uint32_t fsr, uint32_t cb));
void     opd2515_gpu_smmu_fault_xnu(uint64_t far, uint32_t fsr, uint32_t cb);

#ifdef __cplusplus
}
#endif

#endif
