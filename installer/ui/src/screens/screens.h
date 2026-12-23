/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef OPD_INSTALLER_UI_SCREENS_H
#define OPD_INSTALLER_UI_SCREENS_H

#include "proto.h"

void scr_welcome_show(void);
void scr_capacity_show(void);
void scr_wifi_show(void);
void scr_payload_show(void);
void scr_progress_show(void);
void scr_error_show(void);
void scr_done_show(void);

void scr_router_init(void);
void scr_router_on_msg(const ui_in_msg_t *msg);

#endif
