/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "app.h"

#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

ui_app_t g_app;

static void ui_tag_on_delete(lv_event_t *e)
{
    ui_widget_tag_t *t = lv_event_get_user_data(e);
    free(t);
}

void app_init(void)
{
    memset(&g_app, 0, sizeof(g_app));
    g_app.running = true;
    snprintf(g_app.payload_source, sizeof(g_app.payload_source), "%s", "skip");
    snprintf(g_app.screen_name, sizeof(g_app.screen_name), "%s", "none");
}

const char *app_screen_name(ui_screen_id_t id)
{
    switch (id) {
    case SCREEN_WELCOME:
        return "welcome";
    case SCREEN_CAPACITY:
        return "capacity";
    case SCREEN_WIFI:
        return "wifi";
    case SCREEN_PAYLOAD:
        return "payload";
    case SCREEN_PROGRESS:
        return "progress";
    case SCREEN_ERROR:
        return "error";
    case SCREEN_DONE:
        return "done";
    case SCREEN_ASK:
        return "ask";
    default:
        return "none";
    }
}

void app_set_screen(ui_screen_id_t id)
{
    g_app.screen = id;
    snprintf(g_app.screen_name, sizeof(g_app.screen_name), "%s", app_screen_name(id));
}

void ui_tag(lv_obj_t *obj, const char *id, const char *type)
{
    if (!obj) {
        return;
    }
    ui_widget_tag_t *t = calloc(1, sizeof(*t));
    if (!t) {
        return;
    }
    snprintf(t->id, sizeof(t->id), "%s", id ? id : "");
    snprintf(t->type, sizeof(t->type), "%s", type ? type : "obj");
    lv_obj_set_user_data(obj, t);
    lv_obj_add_event_cb(obj, ui_tag_on_delete, LV_EVENT_DELETE, t);
}

void ui_style_screen(lv_obj_t *scr)
{
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x12141a), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(scr, lv_color_hex(0xf3f4f6), 0);
    lv_obj_set_style_text_font(scr, &lv_font_montserrat_16, 0);
}

lv_obj_t *ui_make_screen(const char *id)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    ui_style_screen(scr);
    ui_tag(scr, id, "screen");
    return scr;
}

lv_obj_t *ui_make_label(lv_obj_t *parent, const char *id, const char *text,
                        int x, int y, int w, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_label_set_text(lbl, text ? text : "");
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_pos(lbl, x, y);
    lv_obj_set_width(lbl, w);
    if (font) {
        lv_obj_set_style_text_font(lbl, font, 0);
    }
    lv_obj_set_style_text_color(lbl, lv_color_hex(color), 0);
    ui_tag(lbl, id, "label");
    return lbl;
}

lv_obj_t *ui_make_btn(lv_obj_t *parent, const char *id, const char *text,
                      int x, int y, int w, int h, lv_event_cb_t cb)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x2563eb), 0);
    lv_obj_set_style_radius(btn, 8, 0);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    if (cb) {
        lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);
    }
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text ? text : "");
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, 0);
    lv_obj_center(lbl);
    ui_tag(btn, id, "btn");
    return btn;
}

void ui_load_screen(lv_obj_t *scr, ui_screen_id_t sid)
{
    app_set_screen(sid);
    lv_screen_load(scr);
}

static void dump_walk(lv_obj_t *obj, cJSON *arr)
{
    if (!obj) {
        return;
    }
    const ui_widget_tag_t *tag = lv_obj_get_user_data(obj);
    if (tag && tag->id[0]) {
        cJSON *w = cJSON_CreateObject();
        cJSON_AddStringToObject(w, "id", tag->id);
        cJSON_AddStringToObject(w, "type", tag->type);
        const char *text = "";
        char buf[192];
        buf[0] = '\0';
        if (lv_obj_check_type(obj, &lv_label_class)) {
            text = lv_label_get_text(obj);
        } else {
            uint32_t n = lv_obj_get_child_count(obj);
            for (uint32_t i = 0; i < n; i++) {
                lv_obj_t *ch = lv_obj_get_child(obj, i);
                if (lv_obj_check_type(ch, &lv_label_class)) {
                    snprintf(buf, sizeof(buf), "%s", lv_label_get_text(ch));
                    text = buf;
                    break;
                }
            }
            if (lv_obj_check_type(obj, &lv_textarea_class)) {
                text = lv_textarea_get_text(obj);
            }
        }
        cJSON_AddStringToObject(w, "text", text ? text : "");
        cJSON_AddBoolToObject(w, "clickable", lv_obj_has_flag(obj, LV_OBJ_FLAG_CLICKABLE));
        lv_area_t a;
        lv_obj_get_coords(obj, &a);
        cJSON_AddNumberToObject(w, "x", a.x1);
        cJSON_AddNumberToObject(w, "y", a.y1);
        cJSON_AddNumberToObject(w, "w", a.x2 - a.x1 + 1);
        cJSON_AddNumberToObject(w, "h", a.y2 - a.y1 + 1);
        cJSON_AddItemToArray(arr, w);
    }
    uint32_t n = lv_obj_get_child_count(obj);
    for (uint32_t i = 0; i < n; i++) {
        dump_walk(lv_obj_get_child(obj, i), arr);
    }
}

void ui_dump_widgets(cJSON *arr)
{
    dump_walk(lv_screen_active(), arr);
}
