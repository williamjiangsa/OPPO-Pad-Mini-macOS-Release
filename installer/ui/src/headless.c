/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "headless.h"
#include "app.h"

#include "cJSON.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int g_hor;
static int g_ver;
static uint8_t *g_fb;
static lv_display_t *g_disp;
static lv_indev_t *g_indev;

static int g_px;
static int g_py;
static bool g_pressed;
static uint32_t g_release_at; /* 0 = not scheduled */
static char g_line[4096];
static size_t g_line_n;

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000u));
}

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    (void)area;
    (void)px_map;
    lv_display_flush_ready(disp);
}

void headless_pointer_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    if (g_release_at && (int32_t)(now_ms() - g_release_at) >= 0) {
        g_pressed = false;
        g_release_at = 0;
    }
    data->point.x = (lv_coord_t)g_px;
    data->point.y = (lv_coord_t)g_py;
    data->state = g_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void do_tap(int x, int y, int hold_ms)
{
    if (x < 0) {
        x = 0;
    }
    if (y < 0) {
        y = 0;
    }
    if (x >= g_hor) {
        x = g_hor - 1;
    }
    if (y >= g_ver) {
        y = g_ver - 1;
    }
    g_px = x;
    g_py = y;
    g_pressed = true;
    if (hold_ms < 40) {
        hold_ms = 40;
    }
    g_release_at = now_ms() + (uint32_t)hold_ms;
    fprintf(stderr, "headless tap (%d,%d) hold=%d\n", x, y, hold_ms);
}

static lv_obj_t *find_textarea(lv_obj_t *obj)
{
    if (!obj) {
        return NULL;
    }
    if (lv_obj_check_type(obj, &lv_textarea_class)) {
        return obj;
    }
    uint32_t n = lv_obj_get_child_count(obj);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *f = find_textarea(lv_obj_get_child(obj, i));
        if (f) {
            return f;
        }
    }
    return NULL;
}

static void do_key(const char *s)
{
    if (!s) {
        return;
    }
    lv_obj_t *ta = lv_group_get_focused(lv_group_get_default());
    if (!ta || !lv_obj_check_type(ta, &lv_textarea_class)) {
        ta = find_textarea(lv_screen_active());
    }
    if (!ta) {
        fprintf(stderr, "headless key: no textarea\n");
        return;
    }
    if (strcmp(s, "Backspace") == 0 || strcmp(s, "\b") == 0) {
        lv_textarea_delete_char(ta);
        return;
    }
    lv_textarea_add_text(ta, s);
}

static void do_dump(void)
{
    cJSON *root = cJSON_CreateObject();
    cJSON *st = cJSON_AddObjectToObject(root, "ui_state");
    cJSON_AddStringToObject(st, "screen", g_app.screen_name);
    cJSON *arr = cJSON_AddArrayToObject(st, "widgets");
    ui_dump_widgets(arr);
    char *s = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!s) {
        return;
    }
    fputs(s, stdout);
    fputc('\n', stdout);
    fflush(stdout);
    free(s);
}

static void handle_cmd(const char *line)
{
    cJSON *o = cJSON_Parse(line);
    if (!o) {
        fprintf(stderr, "headless: bad json %s\n", line);
        return;
    }
    const cJSON *tap = cJSON_GetObjectItemCaseSensitive(o, "tap");
    const cJSON *key = cJSON_GetObjectItemCaseSensitive(o, "key");
    const cJSON *dump = cJSON_GetObjectItemCaseSensitive(o, "dump");
    if (cJSON_IsArray(tap) && cJSON_GetArraySize(tap) >= 2) {
        int x = (int)cJSON_GetArrayItem(tap, 0)->valuedouble;
        int y = (int)cJSON_GetArrayItem(tap, 1)->valuedouble;
        int hold = 50;
        const cJSON *hm = cJSON_GetObjectItemCaseSensitive(o, "hold_ms");
        if (cJSON_IsNumber(hm)) {
            hold = (int)hm->valuedouble;
        }
        do_tap(x, y, hold);
    } else if (cJSON_IsString(key) && key->valuestring) {
        do_key(key->valuestring);
    } else if (dump && !cJSON_IsNull(dump) && !(cJSON_IsNumber(dump) && dump->valuedouble == 0)) {
        do_dump();
    }
    cJSON_Delete(o);
}

void headless_display_init(int hor, int ver)
{
    g_hor = hor;
    g_ver = ver;
    size_t nbytes = (size_t)hor * (size_t)ver * 2u;
    g_fb = calloc(1, nbytes);
    if (!g_fb) {
        fprintf(stderr, "headless: framebuffer alloc failed\n");
        exit(1);
    }
    g_disp = lv_display_create(hor, ver);
    lv_display_set_buffers(g_disp, g_fb, NULL, (uint32_t)nbytes, LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(g_disp, flush_cb);

    g_indev = lv_indev_create();
    lv_indev_set_type(g_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(g_indev, headless_pointer_read);
}

void headless_cmd_init(void)
{
    int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
    }
    g_line_n = 0;
}

void headless_poll(void)
{
    char buf[512];
    for (;;) {
        ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            break;
        }
        if (n == 0) {
            break;
        }
        for (ssize_t i = 0; i < n; i++) {
            char c = buf[i];
            if (c == '\n') {
                g_line[g_line_n] = '\0';
                if (g_line_n > 0) {
                    handle_cmd(g_line);
                }
                g_line_n = 0;
            } else if (g_line_n + 1 < sizeof(g_line)) {
                g_line[g_line_n++] = c;
            }
        }
    }
}
