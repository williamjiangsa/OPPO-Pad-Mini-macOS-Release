// SPDX-License-Identifier: BSD-2-Clause-Patent
// PWR-05 C ABI: Wi-Fi/BT/audio quiesce + s2idle resume (default OFF).
#ifndef OPD2515_PERIPH_SLEEP_H
#define OPD2515_PERIPH_SLEEP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int      opd2515_periph_sleep_prepare(void);
int      opd2515_periph_sleep_off(void);
int      opd2515_periph_sleep_on(void);
void     opd2515_periph_sleep_resume_hooks(void); // TFA + #103; only after real freeze

void     opd2515_wifi_s2idle_quiesce(void);
void     opd2515_wifi_s2idle_resume(int did_freeze);
void     opd2515_bt_s2idle_set(uint32_t on);
void     opd2515_audio_s2idle_pause(void);
void     opd2515_audio_s2idle_resume(int reset_inflight);
void     opd2515_tfa_s2idle_resume(void);

uint32_t opd2515_suspend_platform_live(void);
uint32_t opd2515_platform_sleep_did_freeze(void);

#ifdef __cplusplus
}
#endif

#endif
