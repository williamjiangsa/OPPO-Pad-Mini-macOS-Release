/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "app.h"
#include "screens.h"

#include <stdio.h>

void scr_done_show(void)
{
    lv_obj_t *scr = ui_make_screen("scr_done");
    ui_make_label(scr, "lbl_title", "Install complete", 40, 48, 720,
                  &lv_font_montserrat_24, 0x86efac);
    char line[160];
    snprintf(line, sizeof(line), "reboot target: %s",
             g_app.done_target[0] ? g_app.done_target : "macos");
    ui_make_label(scr, "lbl_done", line, 40, 120, 720, &lv_font_montserrat_20, 0xe5e7eb);
    ui_make_label(scr, "lbl_hint",
                  "Remove USB-C if you want. Device will reboot into GBL / UniXNU.",
                  40, 180, 720, &lv_font_montserrat_16, 0x9ca3af);
    ui_make_btn(scr, "btn_reboot", "Reboot", 240, 360, 320, 64, NULL);
    ui_load_screen(scr, SCREEN_DONE);
}
