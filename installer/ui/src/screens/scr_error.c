/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "app.h"
#include "proto.h"
#include "screens.h"

#include <stdio.h>

static void on_retry(lv_event_t *e)
{
    (void)e;
    const char *step = g_app.progress_step[0] ? g_app.progress_step : "check";
    proto_send_retry(step);
    g_app.started = true;
    scr_progress_show();
}

static void on_abort(lv_event_t *e)
{
    (void)e;
    proto_send_abort();
}

void scr_error_show(void)
{
    lv_obj_t *scr = ui_make_screen("scr_error");
    ui_make_label(scr, "lbl_title", "Install failed", 40, 32, 720,
                  &lv_font_montserrat_24, 0xfca5a5);
    char code[96];
    snprintf(code, sizeof(code), "code: %s", g_app.error_code[0] ? g_app.error_code : "error");
    ui_make_label(scr, "lbl_code", code, 40, 90, 720, &lv_font_montserrat_16, 0xfde68a);
    ui_make_label(scr, "lbl_error",
                  g_app.error_message[0] ? g_app.error_message : "(no message)",
                  40, 130, 720, &lv_font_montserrat_16, 0xe5e7eb);

    ui_make_btn(scr, "btn_retry", "Retry step", 80, 380, 280, 60, on_retry);
    lv_obj_t *ab = ui_make_btn(scr, "btn_abort", "Abort", 440, 380, 280, 60, on_abort);
    lv_obj_set_style_bg_color(ab, lv_color_hex(0xb91c1c), 0);
    ui_load_screen(scr, SCREEN_ERROR);
}
