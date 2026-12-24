// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO Pad Mini (OPD2515 / SM8845P): C ABI for the XNU s2idle core (patch 0048).
//
// Layout must match osfmk/arm64/opd2515_s2idle.c. IOKit cannot include that
// file; this header is the board-side contract. The kernel symbol is only
// present after 0048 is applied.
#ifndef OPD2515_S2IDLE_H
#define OPD2515_S2IDLE_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct opd2515_s2idle_ops {
    void (*quiesce)(void);
    int  (*poll)(void);
    void (*active)(void);
    void (*arm)(uint64_t cval);
    int  (*irq)(uint32_t id);
};

// >0 poll wake reason; 0 = max_ms; -1 IRQ; -2 park; -3 freeze; -4 busy; -5 arg.
int opd2515_s2idle_enter(uint32_t max_ms, uint32_t poll_ms,
                         const struct opd2515_s2idle_ops *ops, uint64_t out[6]);

#ifdef __cplusplus
}
#endif

#endif // OPD2515_S2IDLE_H
