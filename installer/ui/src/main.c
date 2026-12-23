/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "app.h"
#include "backend_io.h"
#include "headless.h"
#include "proto.h"
#include "screens/screens.h"

#include "lvgl.h"

#if LV_USE_LINUX_FBDEV
#include "src/drivers/display/fb/lv_linux_fbdev.h"
#endif
#if LV_USE_EVDEV
#include "src/drivers/evdev/lv_evdev.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static uint32_t tick_cb(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000u));
}

static void drain_backend(void)
{
    for (;;) {
        char *line = backend_io_pop();
        if (!line) {
            break;
        }
        ui_in_msg_t msg;
        if (proto_parse_in(line, &msg) != 0) {
            fprintf(stderr, "ui: drop unknown/bad line: %s\n", line);
            free(line);
            continue;
        }
        fprintf(stderr, "backend→ui %s\n", proto_in_type_name(msg.type));
        scr_router_on_msg(&msg);
        free(line);
    }
}

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [--headless] [--backend-cmd CMD]\n"
            "  --headless       memory display + stdin JSON tap/key/dump\n"
            "  --backend-cmd    spawn installerd; UI stdin is for headless cmds\n",
            argv0);
}

int main(int argc, char **argv)
{
    bool headless = false;
    const char *backend_cmd = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--headless") == 0) {
            headless = true;
        } else if (strcmp(argv[i], "--backend-cmd") == 0 && i + 1 < argc) {
            backend_cmd = argv[++i];
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "unknown arg %s\n", argv[i]);
            usage(argv[0]);
            return 2;
        }
    }

    app_init();
    g_app.headless = headless;

    lv_init();
    lv_tick_set_cb(tick_cb);

    if (headless || !LV_USE_LINUX_FBDEV) {
        headless_display_init(UI_HOR_RES, UI_VER_RES);
        if (headless) {
            headless_cmd_init();
        }
    } else {
#if LV_USE_LINUX_FBDEV
        lv_display_t *disp = lv_linux_fbdev_create();
        lv_linux_fbdev_set_file(disp, "/dev/fb0");
#endif
#if LV_USE_EVDEV
        const char *ev = getenv("OPD_UI_EVDEV");
        lv_evdev_create(LV_INDEV_TYPE_POINTER, ev && ev[0] ? ev : "/dev/input/event0");
#endif
    }

    if (backend_cmd) {
        if (backend_io_start_cmd(backend_cmd) != 0) {
            fprintf(stderr, "failed to spawn backend: %s\n", backend_cmd);
            return 1;
        }
    } else if (!headless) {
        if (backend_io_start_stdio() != 0) {
            fprintf(stderr, "failed to attach stdio backend\n");
            return 1;
        }
    } else {
        fprintf(stderr, "headless requires --backend-cmd\n");
        return 2;
    }

    scr_router_init();
    scr_welcome_show();

    while (g_app.running) {
        if (headless) {
            headless_poll();
        }
        drain_backend();
        lv_timer_handler();
        usleep(5000);
    }
    backend_io_stop();
    return 0;
}
