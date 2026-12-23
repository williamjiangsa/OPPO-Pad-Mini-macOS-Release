/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "app.h"
#include "screens.h"

#include <stdio.h>

static void on_continue(lv_event_t *e)
{
    (void)e;
    scr_capacity_show();
}

void scr_welcome_show(void)
{
    lv_obj_t *scr = ui_make_screen("scr_welcome");
    ui_make_label(scr, "lbl_title", "OPD2515 Installer", 40, 36, 720,
                  &lv_font_montserrat_24, 0xf8fafc);
    ui_make_label(scr, "lbl_subtitle",
                  "Self-hosted install environment (pingban mian diannao)",
                  40, 84, 720, &lv_font_montserrat_16, 0x9ca3af);

    char ver[128];
    snprintf(ver, sizeof(ver), "installer %s  proto %d",
             g_app.installer_version[0] ? g_app.installer_version : "(waiting hello)",
             g_app.proto);
    ui_make_label(scr, "lbl_version", ver, 40, 140, 720, &lv_font_montserrat_16, 0xcbd5e1);

    ui_make_label(scr, "lbl_facts",
                  "Device: OPPO Pad Mini (OPD2515 / canoe)\n"
                  "Mode: first install / reinstall / restore Android\n"
                  "boot.img is a user-supplied private artifact.",
                  40, 200, 720, &lv_font_montserrat_16, 0xe5e7eb);

    ui_make_btn(scr, "btn_continue", "Continue", 240, 380, 320, 64, on_continue);
    ui_load_screen(scr, SCREEN_WELCOME);
}
