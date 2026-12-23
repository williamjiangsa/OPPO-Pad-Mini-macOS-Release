/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "app.h"
#include "screens.h"

#include <stdio.h>

static const int k_gib[] = {328, 150, 118, 86};

static void select_gib(int gib)
{
    g_app.data_gib = gib;
    scr_capacity_show();
}

static void on_328(lv_event_t *e)
{
    (void)e;
    select_gib(328);
}
static void on_150(lv_event_t *e)
{
    (void)e;
    select_gib(150);
}
static void on_118(lv_event_t *e)
{
    (void)e;
    select_gib(118);
}
static void on_86(lv_event_t *e)
{
    (void)e;
    select_gib(86);
}

static void on_confirm(lv_event_t *e)
{
    (void)e;
    if (g_app.data_gib == 0) {
        return;
    }
    scr_wifi_show();
}

void scr_capacity_show(void)
{
    lv_obj_t *scr = ui_make_screen("scr_capacity");
    ui_make_label(scr, "lbl_title", "Data volume size", 40, 24, 720,
                  &lv_font_montserrat_24, 0xf8fafc);

    const char *warn =
        "WARNING: First initialization cannot losslessly expand.\n"
        "shouci chushihua hou buke wusun kuorong\n"
        "(shouci init-data hou, Data juan buneng wusun kuorong)";
    ui_make_label(scr, "lbl_warn", warn, 40, 64, 720, &lv_font_montserrat_14, 0xf59e0b);

    struct {
        const char *id;
        const char *text;
        int x, y;
        lv_event_cb_t cb;
        int gib;
    } btns[] = {
        {"btn_gib_328", "328 GiB", 40, 160, on_328, 328},
        {"btn_gib_150", "150 GiB", 420, 160, on_150, 150},
        {"btn_gib_118", "118 GiB", 40, 250, on_118, 118},
        {"btn_gib_86", "86 GiB", 420, 250, on_86, 86},
    };
    (void)k_gib;
    for (int i = 0; i < 4; i++) {
        lv_obj_t *b = ui_make_btn(scr, btns[i].id, btns[i].text, btns[i].x, btns[i].y, 340, 70,
                                  btns[i].cb);
        if (g_app.data_gib == btns[i].gib) {
            lv_obj_set_style_bg_color(b, lv_color_hex(0x059669), 0);
        }
    }

    const char *ct = g_app.data_gib ? "Confirm size (cannot expand later)" : "Select a size first";
    lv_obj_t *c = ui_make_btn(scr, "btn_confirm", ct, 200, 390, 400, 64, on_confirm);
    if (g_app.data_gib == 0) {
        lv_obj_set_style_bg_color(c, lv_color_hex(0x4b5563), 0);
    }
    ui_load_screen(scr, SCREEN_CAPACITY);
}
