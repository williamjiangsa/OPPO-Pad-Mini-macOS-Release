/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "app.h"
#include "proto.h"
#include "screens.h"

#include <stdio.h>
#include <string.h>

static void copy_steps(const ui_in_msg_t *msg)
{
    g_app.step_count = msg->step_count;
    for (int i = 0; i < msg->step_count && i < UI_MAX_STEPS; i++) {
        snprintf(g_app.steps[i].id, sizeof(g_app.steps[i].id), "%s", msg->steps[i].id);
        snprintf(g_app.steps[i].title, sizeof(g_app.steps[i].title), "%s", msg->steps[i].title);
        snprintf(g_app.steps[i].status, sizeof(g_app.steps[i].status), "%s", msg->steps[i].status);
        g_app.steps[i].error[0] = '\0';
    }
}

static int is_progress_step(const char *step)
{
    return proto_valid_step_id(step);
}

static void apply_step_status(const ui_in_msg_t *msg)
{
    snprintf(g_app.progress_step, sizeof(g_app.progress_step), "%s", msg->step);
    for (int i = 0; i < g_app.step_count; i++) {
        if (strcmp(g_app.steps[i].id, msg->step) == 0) {
            snprintf(g_app.steps[i].status, sizeof(g_app.steps[i].status), "%s", msg->status);
            snprintf(g_app.steps[i].error, sizeof(g_app.steps[i].error), "%s", msg->error);
            break;
        }
    }
    if (strcmp(msg->status, "error") == 0 || strcmp(msg->status, "failed") == 0) {
        snprintf(g_app.error_code, sizeof(g_app.error_code), "%s", msg->step);
        snprintf(g_app.error_message, sizeof(g_app.error_message), "%s",
                 msg->error[0] ? msg->error : "step failed");
        scr_error_show();
        return;
    }
    if (g_app.started && is_progress_step(msg->step) && g_app.screen != SCREEN_DONE &&
        g_app.screen != SCREEN_ERROR) {
        if (g_app.screen != SCREEN_PROGRESS) {
            scr_progress_show();
        } else {
            scr_progress_show();
        }
    }
}

static void handle_ask(const ui_in_msg_t *msg)
{
    g_app.has_ask = true;
    snprintf(g_app.ask_id, sizeof(g_app.ask_id), "%s", msg->ask_id);
    snprintf(g_app.ask_kind, sizeof(g_app.ask_kind), "%s", proto_ask_kind_name(msg->ask_kind));
    snprintf(g_app.ask_prompt, sizeof(g_app.ask_prompt), "%s", msg->prompt);
    g_app.ask_option_count = msg->option_count;
    for (int i = 0; i < msg->option_count && i < 8; i++) {
        snprintf(g_app.ask_options[i], sizeof(g_app.ask_options[i]), "%s", msg->options[i]);
    }
    snprintf(g_app.device_code, sizeof(g_app.device_code), "%s", msg->user_code);
    snprintf(g_app.verification_uri, sizeof(g_app.verification_uri), "%s", msg->verification_uri);

    switch (msg->ask_kind) {
    case UI_ASK_WIFI_SELECT:
        scr_wifi_show();
        break;
    case UI_ASK_DEVICE_CODE:
    case UI_ASK_USB_PICK:
        scr_payload_show();
        break;
    case UI_ASK_CONFIRM:
    case UI_ASK_CHOICE:
    case UI_ASK_TEXT:
    case UI_ASK_PASSWORD:
    default:
        /* Minimal overlay: reuse capacity/error-style prompt on a payload-like page.
         * Confirm Yes answers "true"; the welcome/capacity wizard covers the happy path. */
        if (g_app.screen == SCREEN_WIFI) {
            scr_wifi_show();
        } else if (!g_app.started) {
            scr_payload_show();
        } else {
            scr_progress_show();
        }
        break;
    }
}

void scr_router_init(void)
{
}

void scr_router_on_msg(const ui_in_msg_t *msg)
{
    if (!msg) {
        return;
    }
    switch (msg->type) {
    case UI_IN_HELLO:
        g_app.proto = msg->proto;
        snprintf(g_app.installer_version, sizeof(g_app.installer_version), "%s",
                 msg->installer_version);
        if (g_app.screen == SCREEN_NONE || g_app.screen == SCREEN_WELCOME) {
            scr_welcome_show();
        }
        break;
    case UI_IN_STEP_LIST:
        copy_steps(msg);
        break;
    case UI_IN_STEP_STATUS:
        apply_step_status(msg);
        break;
    case UI_IN_PROGRESS:
        snprintf(g_app.progress_step, sizeof(g_app.progress_step), "%s", msg->step);
        snprintf(g_app.progress_stage, sizeof(g_app.progress_stage), "%s", msg->stage);
        snprintf(g_app.progress_message, sizeof(g_app.progress_message), "%s", msg->message);
        g_app.progress_fraction = msg->fraction;
        if (msg->has_bytes) {
            g_app.bytes_done = msg->bytes_done;
            g_app.bytes_total = msg->bytes_total;
        }
        if (g_app.started && g_app.screen != SCREEN_DONE && g_app.screen != SCREEN_ERROR) {
            scr_progress_show();
        }
        break;
    case UI_IN_WIFI_SCAN_RESULT:
        g_app.net_count = msg->net_count;
        for (int i = 0; i < msg->net_count && i < UI_MAX_NETWORKS; i++) {
            snprintf(g_app.nets[i].ssid, sizeof(g_app.nets[i].ssid), "%s", msg->nets[i].ssid);
            g_app.nets[i].rssi = msg->nets[i].rssi;
            snprintf(g_app.nets[i].sec, sizeof(g_app.nets[i].sec), "%s", msg->nets[i].sec);
        }
        if (g_app.screen == SCREEN_WIFI) {
            scr_wifi_show();
        }
        break;
    case UI_IN_ASK:
        handle_ask(msg);
        break;
    case UI_IN_LOG:
        fprintf(stderr, "backend log [%s] %s\n",
                msg->log_level[0] ? msg->log_level : "info", msg->message);
        break;
    case UI_IN_DONE:
        snprintf(g_app.done_target, sizeof(g_app.done_target), "%s",
                 msg->reboot_target[0] ? msg->reboot_target : "macos");
        scr_done_show();
        break;
    case UI_IN_FATAL:
        snprintf(g_app.error_code, sizeof(g_app.error_code), "%s", msg->fatal_code);
        snprintf(g_app.error_message, sizeof(g_app.error_message), "%s", msg->message);
        scr_error_show();
        break;
    default:
        break;
    }
}
