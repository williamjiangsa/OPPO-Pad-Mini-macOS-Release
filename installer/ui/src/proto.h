/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef OPD_INSTALLER_UI_PROTO_H
#define OPD_INSTALLER_UI_PROTO_H

#include <stdbool.h>
#include <stdint.h>

#define PROTO_VERSION 1
#define PROTO_STEP_COUNT 9

typedef enum {
    UI_IN_UNKNOWN = 0,
    UI_IN_HELLO,
    UI_IN_STEP_LIST,
    UI_IN_STEP_STATUS,
    UI_IN_PROGRESS,
    UI_IN_WIFI_SCAN_RESULT,
    UI_IN_ASK,
    UI_IN_LOG,
    UI_IN_DONE,
    UI_IN_FATAL
} ui_in_type_t;

typedef enum {
    UI_ASK_UNKNOWN = 0,
    UI_ASK_CONFIRM,
    UI_ASK_CHOICE,
    UI_ASK_TEXT,
    UI_ASK_PASSWORD,
    UI_ASK_WIFI_SELECT,
    UI_ASK_DEVICE_CODE,
    UI_ASK_USB_PICK
} ui_ask_kind_t;

typedef struct {
    char id[32];
    char title[96];
    char status[24];
} ui_proto_step_t;

typedef struct {
    char ssid[64];
    int rssi;
    char sec[16];
} ui_proto_net_t;

typedef struct {
    ui_in_type_t type;

    int proto;
    char installer_version[64];

    ui_proto_step_t steps[9];
    int step_count;

    char step[32];
    char status[24];
    char error[256];

    char stage[64];
    char message[256];
    float fraction;
    int64_t bytes_done;
    int64_t bytes_total;
    bool has_bytes;

    ui_proto_net_t nets[32];
    int net_count;

    char ask_id[64];
    ui_ask_kind_t ask_kind;
    char prompt[256];
    char options[8][64];
    int option_count;
    char user_code[32];
    char verification_uri[192];
    int expires_in;
    int interval;

    char log_level[16];
    char reboot_target[64];
    char fatal_code[48];
} ui_in_msg_t;

int proto_parse_in(const char *line, ui_in_msg_t *out);
const char *proto_in_type_name(ui_in_type_t t);
int proto_valid_step_id(const char *id);
const char *proto_step_id(int idx);
ui_ask_kind_t proto_ask_kind_from_str(const char *s);
const char *proto_ask_kind_name(ui_ask_kind_t k);

void proto_send_start(int data_gib, const char *payload_source);
void proto_send_answer(const char *id, const char *value);
void proto_send_retry(const char *step);
void proto_send_skip(const char *step);
void proto_send_wifi_scan(void);
void proto_send_wifi_join(const char *ssid, const char *psk);
void proto_send_abort(void);

#endif
