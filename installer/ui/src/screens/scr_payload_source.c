/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "app.h"
#include "proto.h"
#include "screens.h"

#include <stdio.h>
#include <string.h>

static void commit_start(const char *src)
{
    snprintf(g_app.payload_source, sizeof(g_app.payload_source), "%s", src);
    if (g_app.data_gib <= 0) {
        g_app.data_gib = 86;
    }
    g_app.started = true;
    proto_send_start(g_app.data_gib, g_app.payload_source);
    scr_progress_show();
}

static void on_github(lv_event_t *e)
{
    (void)e;
    commit_start("github");
}

static void on_usb(lv_event_t *e)
{
    (void)e;
    commit_start("usb");
}

static void on_skip(lv_event_t *e)
{
    (void)e;
    commit_start("skip");
}

void scr_payload_show(void)
{
    lv_obj_t *scr = ui_make_screen("scr_payload");
    ui_make_label(scr, "lbl_title", "boot.img source", 40, 24, 720,
                  &lv_font_montserrat_24, 0xf8fafc);
    ui_make_label(scr, "lbl_help",
                  "boot.img is private (Apple payload + vendor FW). "
                  "GitHub Device Flow pulls YOUR private CI artifact.",
                  40, 70, 720, &lv_font_montserrat_14, 0x9ca3af);

    if (g_app.device_code[0]) {
        char line[192];
        snprintf(line, sizeof(line), "GitHub code: %s", g_app.device_code);
        ui_make_label(scr, "lbl_device_code", line, 40, 120, 720, &lv_font_montserrat_20, 0xfde68a);
        if (g_app.verification_uri[0]) {
            ui_make_label(scr, "lbl_device_uri", g_app.verification_uri, 40, 152, 720,
                          &lv_font_montserrat_14, 0xcbd5e1);
        }
    }

    ui_make_btn(scr, "btn_github", "GitHub login (device code)", 160, 200, 480, 60, on_github);
    ui_make_btn(scr, "btn_usb", "USB-OTG drive", 160, 276, 480, 60, on_usb);
    lv_obj_t *sk = ui_make_btn(scr, "btn_skip", "Skip (payload later)", 160, 352, 480, 60, on_skip);
    lv_obj_set_style_bg_color(sk, lv_color_hex(0x4b5563), 0);
    ui_load_screen(scr, SCREEN_PAYLOAD);
}
