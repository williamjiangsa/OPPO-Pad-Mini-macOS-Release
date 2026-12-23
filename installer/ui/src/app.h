/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef OPD_INSTALLER_UI_APP_H
#define OPD_INSTALLER_UI_APP_H

#include "lvgl.h"
#include "proto.h"

#include <stdbool.h>
#include <stdint.h>

#define UI_HOR_RES 800
#define UI_VER_RES 480

#define UI_MAX_NETWORKS 32
#define UI_MAX_STEPS 9
#define UI_STR 256
#define UI_ID 64

typedef enum {
    SCREEN_NONE = 0,
    SCREEN_WELCOME,
    SCREEN_CAPACITY,
    SCREEN_WIFI,
    SCREEN_PAYLOAD,
    SCREEN_PROGRESS,
    SCREEN_ERROR,
    SCREEN_DONE,
    SCREEN_ASK
} ui_screen_id_t;

typedef struct {
    char ssid[64];
    int rssi;
    char sec[16];
} ui_wifi_net_t;

typedef struct {
    char id[32];
    char title[96];
    char status[24];
    char error[UI_STR];
} ui_step_t;

typedef struct {
    bool running;
    bool headless;
    bool started;
    ui_screen_id_t screen;
    char screen_name[24];

    int proto;
    char installer_version[64];

    int data_gib; /* 0 = unset; else 328/150/118/86 */
    char payload_source[32]; /* github | usb | skip */

    char wifi_ssid[64];
    char wifi_psk[128];
    ui_wifi_net_t nets[UI_MAX_NETWORKS];
    int net_count;

    ui_step_t steps[UI_MAX_STEPS];
    int step_count;

    char progress_step[32];
    char progress_stage[64];
    char progress_message[UI_STR];
    float progress_fraction;
    int64_t bytes_done;
    int64_t bytes_total;

    char error_code[48];
    char error_message[UI_STR];
    char done_target[64];

    bool has_ask;
    char ask_id[UI_ID];
    char ask_kind[32];
    char ask_prompt[UI_STR];
    char ask_options[8][64];
    int ask_option_count;
    char device_code[32];
    char verification_uri[192];
} ui_app_t;

typedef struct {
    char id[40];
    char type[16];
} ui_widget_tag_t;

extern ui_app_t g_app;

void app_init(void);
const char *app_screen_name(ui_screen_id_t id);
void app_set_screen(ui_screen_id_t id);

void ui_tag(lv_obj_t *obj, const char *id, const char *type);
lv_obj_t *ui_make_screen(const char *id);
lv_obj_t *ui_make_label(lv_obj_t *parent, const char *id, const char *text,
                        int x, int y, int w, const lv_font_t *font, uint32_t color);
lv_obj_t *ui_make_btn(lv_obj_t *parent, const char *id, const char *text,
                      int x, int y, int w, int h, lv_event_cb_t cb);
void ui_style_screen(lv_obj_t *scr);
void ui_load_screen(lv_obj_t *scr, ui_screen_id_t sid);

/* Dump tagged widgets of the active screen into a cJSON array. */
struct cJSON;
void ui_dump_widgets(struct cJSON *arr);

#endif
