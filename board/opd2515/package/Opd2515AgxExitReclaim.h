// SPDX-License-Identifier: BSD-2-Clause-Patent
// GPU-03 C ABI: process-exit BO reclaim (default ON). Escape = 0.
#ifndef OPD2515_AGX_EXIT_RECLAIM_H
#define OPD2515_AGX_EXIT_RECLAIM_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint32_t opd2515_gpu_exit_reclaim_enabled(void);          // 1 default
int      opd2515_gpu_exit_reclaim_set_enabled(uint32_t on); // 0/1
uint64_t opd2515_gpu_exit_reclaim_pend_bytes(void);
uint32_t opd2515_gpu_exit_reclaim_pend_bos(void);
uint64_t opd2515_gpu_exit_reclaim_freed_bytes(void);

#ifdef __cplusplus
}
#endif

#endif
