/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "proto.h"
#include "backend_io.h"

#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *k_steps[PROTO_STEP_COUNT] = {
    "check", "probe", "gpt", "esp", "shngroot", "firmware", "payload", "selfimage", "boot"
};

int proto_valid_step_id(const char *id)
{
    if (!id) {
        return 0;
    }
    for (int i = 0; i < PROTO_STEP_COUNT; i++) {
        if (strcmp(id, k_steps[i]) == 0) {
            return 1;
        }
    }
    return 0;
}

const char *proto_step_id(int idx)
{
    if (idx < 0 || idx >= PROTO_STEP_COUNT) {
        return "";
    }
    return k_steps[idx];
}

ui_ask_kind_t proto_ask_kind_from_str(const char *s)
{
    if (!s) {
        return UI_ASK_UNKNOWN;
    }
    if (strcmp(s, "confirm") == 0) {
        return UI_ASK_CONFIRM;
    }
    if (strcmp(s, "choice") == 0) {
        return UI_ASK_CHOICE;
    }
    if (strcmp(s, "text") == 0) {
        return UI_ASK_TEXT;
    }
    if (strcmp(s, "password") == 0) {
        return UI_ASK_PASSWORD;
    }
    if (strcmp(s, "wifi_select") == 0) {
        return UI_ASK_WIFI_SELECT;
    }
    if (strcmp(s, "device_code") == 0) {
        return UI_ASK_DEVICE_CODE;
    }
    if (strcmp(s, "usb_pick") == 0) {
        return UI_ASK_USB_PICK;
    }
    return UI_ASK_UNKNOWN;
}

const char *proto_ask_kind_name(ui_ask_kind_t k)
{
    switch (k) {
    case UI_ASK_CONFIRM:
        return "confirm";
    case UI_ASK_CHOICE:
        return "choice";
    case UI_ASK_TEXT:
        return "text";
    case UI_ASK_PASSWORD:
        return "password";
    case UI_ASK_WIFI_SELECT:
        return "wifi_select";
    case UI_ASK_DEVICE_CODE:
        return "device_code";
    case UI_ASK_USB_PICK:
        return "usb_pick";
    default:
        return "unknown";
    }
}

const char *proto_in_type_name(ui_in_type_t t)
{
    switch (t) {
    case UI_IN_HELLO:
        return "hello";
    case UI_IN_STEP_LIST:
        return "step_list";
    case UI_IN_STEP_STATUS:
        return "step_status";
    case UI_IN_PROGRESS:
        return "progress";
    case UI_IN_WIFI_SCAN_RESULT:
        return "wifi_scan_result";
    case UI_IN_ASK:
        return "ask";
    case UI_IN_LOG:
        return "log";
    case UI_IN_DONE:
        return "done";
    case UI_IN_FATAL:
        return "fatal";
    default:
        return "unknown";
    }
}

static void cpy(char *dst, size_t n, const char *src)
{
    if (!dst || n == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, n, "%s", src);
}

static const char *js(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsString(v) && v->valuestring) {
        return v->valuestring;
    }
    return NULL;
}

static int jnum(const cJSON *o, const char *key, double *out)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsNumber(v)) {
        *out = v->valuedouble;
        return 1;
    }
    return 0;
}

int proto_parse_in(const char *line, ui_in_msg_t *out)
{
    if (!line || !out) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    cJSON *root = cJSON_Parse(line);
    if (!root) {
        return -1;
    }
    const char *type = js(root, "type");
    if (!type) {
        cJSON_Delete(root);
        return -1;
    }

    double n = 0;
    if (strcmp(type, "hello") == 0) {
        out->type = UI_IN_HELLO;
        if (jnum(root, "proto", &n)) {
            out->proto = (int)n;
        }
        cpy(out->installer_version, sizeof(out->installer_version), js(root, "installer_version"));
    } else if (strcmp(type, "step_list") == 0) {
        out->type = UI_IN_STEP_LIST;
        const cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "steps");
        if (cJSON_IsArray(arr)) {
            int i = 0;
            const cJSON *it = NULL;
            cJSON_ArrayForEach(it, arr) {
                if (i >= 9) {
                    break;
                }
                const char *id = js(it, "id");
                if (!proto_valid_step_id(id)) {
                    fprintf(stderr, "proto: ignore unknown step id '%s'\n", id ? id : "");
                    continue;
                }
                cpy(out->steps[i].id, sizeof(out->steps[i].id), id);
                cpy(out->steps[i].title, sizeof(out->steps[i].title), js(it, "title"));
                cpy(out->steps[i].status, sizeof(out->steps[i].status), js(it, "status"));
                i++;
            }
            out->step_count = i;
        }
    } else if (strcmp(type, "step_status") == 0) {
        out->type = UI_IN_STEP_STATUS;
        cpy(out->step, sizeof(out->step), js(root, "step"));
        cpy(out->status, sizeof(out->status), js(root, "status"));
        {
            const cJSON *err = cJSON_GetObjectItemCaseSensitive(root, "error");
            if (cJSON_IsObject(err)) {
                const char *code = js(err, "code");
                const char *msg = js(err, "message");
                if (code && msg) {
                    snprintf(out->error, sizeof(out->error), "%s: %s", code, msg);
                } else {
                    cpy(out->error, sizeof(out->error), msg ? msg : code);
                }
            } else {
                cpy(out->error, sizeof(out->error), js(root, "error"));
            }
        }
        if (out->step[0] && !proto_valid_step_id(out->step)) {
            fprintf(stderr, "proto: step_status unknown step '%s'\n", out->step);
        }
    } else if (strcmp(type, "progress") == 0) {
        out->type = UI_IN_PROGRESS;
        cpy(out->step, sizeof(out->step), js(root, "step"));
        cpy(out->stage, sizeof(out->stage), js(root, "stage"));
        cpy(out->message, sizeof(out->message), js(root, "message"));
        if (jnum(root, "fraction", &n)) {
            out->fraction = (float)n;
        }
        if (jnum(root, "bytesDone", &n)) {
            out->bytes_done = (int64_t)n;
            out->has_bytes = true;
        }
        if (jnum(root, "bytesTotal", &n)) {
            out->bytes_total = (int64_t)n;
            out->has_bytes = true;
        }
    } else if (strcmp(type, "wifi_scan_result") == 0) {
        out->type = UI_IN_WIFI_SCAN_RESULT;
        const cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "networks");
        if (cJSON_IsArray(arr)) {
            int i = 0;
            const cJSON *it = NULL;
            cJSON_ArrayForEach(it, arr) {
                if (i >= 32) {
                    break;
                }
                cpy(out->nets[i].ssid, sizeof(out->nets[i].ssid), js(it, "ssid"));
                if (jnum(it, "rssi", &n)) {
                    out->nets[i].rssi = (int)n;
                }
                cpy(out->nets[i].sec, sizeof(out->nets[i].sec), js(it, "sec"));
                i++;
            }
            out->net_count = i;
        }
    } else if (strcmp(type, "ask") == 0) {
        out->type = UI_IN_ASK;
        cpy(out->ask_id, sizeof(out->ask_id), js(root, "id"));
        out->ask_kind = proto_ask_kind_from_str(js(root, "kind"));
        cpy(out->prompt, sizeof(out->prompt), js(root, "prompt"));
        const cJSON *opts = cJSON_GetObjectItemCaseSensitive(root, "options");
        if (cJSON_IsArray(opts)) {
            int i = 0;
            const cJSON *it = NULL;
            cJSON_ArrayForEach(it, opts) {
                if (i >= 8) {
                    break;
                }
                if (cJSON_IsString(it) && it->valuestring) {
                    cpy(out->options[i], sizeof(out->options[i]), it->valuestring);
                    i++;
                } else if (cJSON_IsObject(it)) {
                    const char *val = js(it, "value");
                    if (!val) {
                        val = js(it, "label");
                    }
                    cpy(out->options[i], sizeof(out->options[i]), val);
                    i++;
                }
            }
            out->option_count = i;
        }
        const cJSON *meta = cJSON_GetObjectItemCaseSensitive(root, "meta");
        if (cJSON_IsObject(meta)) {
            cpy(out->user_code, sizeof(out->user_code), js(meta, "user_code"));
            cpy(out->verification_uri, sizeof(out->verification_uri), js(meta, "verification_uri"));
            if (jnum(meta, "expires_in", &n)) {
                out->expires_in = (int)n;
            }
            if (jnum(meta, "interval", &n)) {
                out->interval = (int)n;
            }
        }
        if (out->ask_kind == UI_ASK_UNKNOWN) {
            fprintf(stderr, "proto: unknown ask kind\n");
        }
    } else if (strcmp(type, "log") == 0) {
        out->type = UI_IN_LOG;
        cpy(out->log_level, sizeof(out->log_level), js(root, "level"));
        cpy(out->message, sizeof(out->message), js(root, "message"));
    } else if (strcmp(type, "done") == 0) {
        out->type = UI_IN_DONE;
        {
            const char *tgt = js(root, "reboot_target");
            if (tgt && (strcmp(tgt, "macos") == 0 || strcmp(tgt, "android") == 0 ||
                        strcmp(tgt, "installer") == 0 || strcmp(tgt, "none") == 0)) {
                cpy(out->reboot_target, sizeof(out->reboot_target), tgt);
            } else {
                cpy(out->reboot_target, sizeof(out->reboot_target), tgt ? tgt : "macos");
            }
        }
    } else if (strcmp(type, "fatal") == 0) {
        out->type = UI_IN_FATAL;
        cpy(out->fatal_code, sizeof(out->fatal_code), js(root, "code"));
        cpy(out->message, sizeof(out->message), js(root, "message"));
    } else {
        out->type = UI_IN_UNKNOWN;
        cJSON_Delete(root);
        return -1;
    }

    cJSON_Delete(root);
    return 0;
}

static void send_obj(cJSON *o)
{
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!s) {
        return;
    }
    backend_io_send_line(s);
    free(s);
}

void proto_send_start(int data_gib, const char *payload_source)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "type", "start");
    cJSON *cfg = cJSON_AddObjectToObject(o, "config");
    cJSON_AddNumberToObject(cfg, "data_gib", data_gib);
    cJSON_AddStringToObject(cfg, "payload_source", payload_source ? payload_source : "skip");
    send_obj(o);
}

void proto_send_answer(const char *id, const char *value)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "type", "answer");
    cJSON_AddStringToObject(o, "id", id ? id : "");
    cJSON_AddStringToObject(o, "value", value ? value : "");
    send_obj(o);
}

void proto_send_retry(const char *step)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "type", "retry");
    cJSON_AddStringToObject(o, "step", step ? step : "");
    send_obj(o);
}

void proto_send_skip(const char *step)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "type", "skip");
    cJSON_AddStringToObject(o, "step", step ? step : "");
    send_obj(o);
}

void proto_send_wifi_scan(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "type", "wifi_scan");
    send_obj(o);
}

void proto_send_wifi_join(const char *ssid, const char *psk)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "type", "wifi_join");
    cJSON_AddStringToObject(o, "ssid", ssid ? ssid : "");
    cJSON_AddStringToObject(o, "psk", psk ? psk : "");
    send_obj(o);
}

void proto_send_abort(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "type", "abort");
    send_obj(o);
}
