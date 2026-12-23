// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO Pad Mini (OPD2515 / SM8845P): cross-reset sleep-forensics kernel API.
//
// Keeps a 12-byte record in PMK8550 sdam@7100 (PPID 0x071) so the last milestone a
// session reached survives a hard reset / watchdog / black-screen hang and can be read
// back on the next boot with `pm forensics`. Wire format, the SDAM offset occupancy
// table and all encode/decode logic live in Opd2515SleepForensicsProto.h.
//
// Calling rules (all APIs):
//   - Thread context only. These take a spin lock and then issue a synchronous SPMI
//     transaction; they must not be called from an interrupt handler.
//   - NEVER call while holding Opd2515Rtc.cpp's rtcLock(): the write path acquires it
//     and it is not recursive. Mark *after* the RTC accessor has returned.
//   - Each call costs AT MOST one SPMI write transaction, and zero when the encoded
//     cell value is unchanged. There is no periodic/background writer anywhere in this
//     module - every write is driven by a discrete milestone event.
//   - Safe to call before init: the first call arms the module lazily, which always
//     snapshots the previous session's record into RAM *before* writing anything.
#ifndef OPD2515_SLEEP_FORENSICS_H
#define OPD2515_SLEEP_FORENSICS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Arms the module (probe + fail-closed span claim + previous-session snapshot) and
// records kStageBootComplete from a one-shot worker thread. Optional: every other entry
// point arms lazily, so skipping this call only costs the boot-complete milestone.
void opd2515_forensics_init(void);

// Record the last milestone reached. `stage_code` is an opd2515_forensics::FxStage.
// One SPMI write, or none if stage+reason+elapsed-second are unchanged.
void opd2515_forensics_mark(uint32_t stage_code);

// Record the wake / reset reason (opd2515_forensics::FxReason) without changing the
// stage. One SPMI write.
void opd2515_forensics_wake(uint32_t reason);

// Publish the boot-CPU wake-source poll count for the current sleep cycle (phase C
// s2idle). One SPMI write to the counters cell; call once per sleep cycle, not per poll.
void opd2515_forensics_set_poll_count(uint32_t polls);

// 1 if the module is armed and writing, 0 if the SDAM span was classified foreign or
// the SPMI write channel is unavailable.
int opd2515_forensics_is_armed(void);

#ifdef __cplusplus
}
#endif

#endif /* OPD2515_SLEEP_FORENSICS_H */
