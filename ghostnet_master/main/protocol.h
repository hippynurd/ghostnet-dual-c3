#pragma once
#include <stdbool.h>
#include <stddef.h>

#define PROTOCOL_LINE_CAPACITY 224
#define PROTOCOL_SSID_CAPACITY 129

typedef enum { RECORD_INVALID, RECORD_AP, RECORD_STA, RECORD_DONE, RECORD_ERROR } record_kind_t;
typedef struct {
    record_kind_t kind;
    unsigned index;
    int rssi;
    unsigned channel;
    char bssid[18];
    char station[18];
    char ssid[PROTOCOL_SSID_CAPACITY];
    char error[32];
} protocol_record_t;

bool protocol_parse_line(const char *line, protocol_record_t *record);
const char *protocol_stub_reply(const char *command);
