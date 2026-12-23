/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "app.h"
#include "screens.h"

#include <stdio.h>

void scr_progress_show(void)
{
    lv_obj_t *scr = ui_make_screen("scr_progress");
    ui_make_label(scr, "lbl_title", "Installing", 40, 28, 720, &lv_font_montserrat_24, 0xf8fafc);

    char step[160];
    snprintf(step, sizeof(step), "step %s  stage %s",
             g_app.progress_step[0] ? g_app.progress_step : "-",
             g_app.progress_stage[0] ? g_app.progress_stage : "-");
    ui_make_label(scr, "lbl_step", step, 40, 90, 720, &lv_font_montserrat_16, 0xcbd5e1);
    ui_make_label(scr, "lbl_message",
                  g_app.progress_message[0] ? g_app.progress_message : "Waiting for backend...",
                  40, 130, 720, &lv_font_montserrat_16, 0xe5e7eb);

    lv_obj_t *bar = lv_bar_create(scr);
    lv_obj_set_pos(bar, 40, 200);
    lv_obj_set_size(bar, 720, 28);
    lv_bar_set_range(bar, 0, 1000);
    int v = (int)(g_app.progress_fraction * 1000.0f);
    if (v < 0) {
        v = 0;
    }
    if (v > 1000) {
        v = 1000;
    }
    lv_bar_set_value(bar, v, LV_ANIM_OFF);
    ui_tag(bar, "bar_progress", "bar");

    char pct[64];
    snprintf(pct, sizeof(pct), "%d%%", v / 10);
    ui_make_label(scr, "lbl_pct", pct, 40, 240, 200, &lv_font_montserrat_16, 0x93c5fd);

    if (g_app.bytes_total > 0) {
        char b[96];
        snprintf(b, sizeof(b), "%lld / %lld bytes",
                 (long long)g_app.bytes_done, (long long)g_app.bytes_total);
        ui_make_label(scr, "lbl_bytes", b, 40, 280, 720, &lv_font_montserrat_14, 0x9ca3af);
    }

    ui_load_screen(scr, SCREEN_PROGRESS);
}
