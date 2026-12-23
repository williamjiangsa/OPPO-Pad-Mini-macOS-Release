/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "app.h"
#include "proto.h"
#include "screens.h"

#include <stdio.h>
#include <string.h>

static lv_obj_t *g_ta;
static lv_obj_t *g_kb;

static void on_scan(lv_event_t *e)
{
    (void)e;
    proto_send_wifi_scan();
}

static void on_net(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target_obj(e);
    ui_widget_tag_t *tag = lv_obj_get_user_data(btn);
    if (!tag) {
        return;
    }
    /* id wifi_N */
    int idx = 0;
    if (sscanf(tag->id, "wifi_%d", &idx) != 1) {
        return;
    }
    if (idx < 0 || idx >= g_app.net_count) {
        return;
    }
    snprintf(g_app.wifi_ssid, sizeof(g_app.wifi_ssid), "%s", g_app.nets[idx].ssid);
    if (g_ta) {
        /* keep psk; update prompt via rebuild */
    }
    scr_wifi_show();
}

static void on_join(lv_event_t *e)
{
    (void)e;
    if (!g_app.wifi_ssid[0]) {
        return;
    }
    if (g_ta) {
        snprintf(g_app.wifi_psk, sizeof(g_app.wifi_psk), "%s", lv_textarea_get_text(g_ta));
    }
    proto_send_wifi_join(g_app.wifi_ssid, g_app.wifi_psk);
    scr_payload_show();
}

static void on_kb_ready(lv_event_t *e)
{
    (void)e;
    if (g_kb) {
        lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    }
}

static void on_ta_clicked(lv_event_t *e)
{
    (void)e;
    if (g_kb) {
        lv_obj_remove_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    }
}

void scr_wifi_show(void)
{
    g_ta = NULL;
    g_kb = NULL;
    lv_obj_t *scr = ui_make_screen("scr_wifi");
    ui_make_label(scr, "lbl_title", "Wi-Fi", 40, 16, 500, &lv_font_montserrat_24, 0xf8fafc);
    ui_make_btn(scr, "btn_scan", "Scan", 620, 16, 140, 44, on_scan);

    char sel[96];
    snprintf(sel, sizeof(sel), "selected: %s", g_app.wifi_ssid[0] ? g_app.wifi_ssid : "(none)");
    ui_make_label(scr, "lbl_selected", sel, 40, 64, 720, &lv_font_montserrat_14, 0x9ca3af);

    int y = 92;
    int shown = g_app.net_count;
    if (shown > 4) {
        shown = 4;
    }
    for (int i = 0; i < shown; i++) {
        char id[32];
        char lab[96];
        snprintf(id, sizeof(id), "wifi_%d", i);
        snprintf(lab, sizeof(lab), "%s  rssi=%d  %s", g_app.nets[i].ssid, g_app.nets[i].rssi,
                 g_app.nets[i].sec);
        lv_obj_t *b = ui_make_btn(scr, id, lab, 40, y, 720, 44, on_net);
        if (g_app.wifi_ssid[0] && strcmp(g_app.wifi_ssid, g_app.nets[i].ssid) == 0) {
            lv_obj_set_style_bg_color(b, lv_color_hex(0x059669), 0);
        } else {
            lv_obj_set_style_bg_color(b, lv_color_hex(0x1f2937), 0);
        }
        y += 50;
    }
    if (g_app.net_count == 0) {
        ui_make_label(scr, "lbl_empty", "No networks yet. Tap Scan.", 40, 100, 720,
                      &lv_font_montserrat_16, 0x9ca3af);
        proto_send_wifi_scan();
    }

    g_ta = lv_textarea_create(scr);
    lv_textarea_set_one_line(g_ta, true);
    lv_textarea_set_password_mode(g_ta, true);
    lv_textarea_set_placeholder_text(g_ta, "Wi-Fi password");
    if (g_app.wifi_psk[0]) {
        lv_textarea_set_text(g_ta, g_app.wifi_psk);
    }
    lv_obj_set_pos(g_ta, 40, 300);
    lv_obj_set_size(g_ta, 520, 44);
    lv_obj_add_flag(g_ta, LV_OBJ_FLAG_CLICKABLE);
    ui_tag(g_ta, "ta_password", "textarea");

    ui_make_btn(scr, "btn_join", "Join", 580, 300, 180, 44, on_join);

    g_kb = lv_keyboard_create(scr);
    lv_keyboard_set_textarea(g_kb, g_ta);
    lv_obj_add_event_cb(g_kb, on_kb_ready, LV_EVENT_READY, NULL);
    lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(g_ta, on_ta_clicked, LV_EVENT_CLICKED, NULL);
    ui_tag(g_kb, "kb_wifi", "keyboard");

    ui_load_screen(scr, SCREEN_WIFI);
}
