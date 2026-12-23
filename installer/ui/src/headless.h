/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef OPD_INSTALLER_UI_HEADLESS_H
#define OPD_INSTALLER_UI_HEADLESS_H

#include "lvgl.h"

#include <stdbool.h>
#include <stdint.h>

void headless_display_init(int hor, int ver);
void headless_cmd_init(void);
/* Non-blocking: drain stdin JSON commands (tap/key/dump). */
void headless_poll(void);
void headless_pointer_read(lv_indev_t *indev, lv_indev_data_t *data);

#endif
