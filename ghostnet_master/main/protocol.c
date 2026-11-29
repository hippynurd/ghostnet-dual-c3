#include "protocol.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static bool token(const char **cursor, char *out, size_t capacity)
{
    const char *space = strchr(*cursor, ' ');
    if (!space || space == *cursor || (size_t)(space - *cursor) >= capacity) return false;
    size_t count = (size_t)(space - *cursor);
    memcpy(out, *cursor, count);
    out[count] = 0;
    *cursor = space + 1; /* Exactly one separator: preserve SSID leading spaces. */
    return true;
}

static bool mac_valid(const char *text)
{
    if (strlen(text) != 17) return false;
    for (size_t i = 0; i < 17; ++i) {
        if (i % 3 == 2 ? text[i] != ':' : !isxdigit((unsigned char)text[i])) return false;
    }
    return true;
}

static bool number(const char *text, long minimum, long maximum, long *out)
{
    const char *p = text;
    if (*p == '-') ++p;
    if (!*p) return false;
    for (; *p; ++p) if (!isdigit((unsigned char)*p)) return false;
    char *end;
    long value = strtol(text, &end, 10);
    if (*end || value < minimum || value > maximum) return false;
    *out = value;
    return true;
}

bool protocol_parse_line(const char *line, protocol_record_t *record)
{
    memset(record, 0, sizeof(*record));
    if (!line || strlen(line) >= PROTOCOL_LINE_CAPACITY) return false;
    if (!strcmp(line, "DONE")) { record->kind = RECORD_DONE; return true; }
    if (!strncmp(line, "ERR ", 4) && strlen(line + 4) < sizeof(record->error)) {
        record->kind = RECORD_ERROR;
        strcpy(record->error, line + 4);
        return true;
    }
    if (!strncmp(line, "AP ", 3)) {
        const char *cursor = line + 3;
        char field[18];
        long value;
        if (!token(&cursor, field, sizeof(field)) || !number(field, 0, 65535, &value)) return false;
        record->index = (unsigned)value;
        if (!token(&cursor, record->bssid, sizeof(record->bssid)) || !mac_valid(record->bssid)) return false;
        if (!token(&cursor, field, sizeof(field)) || !number(field, -127, 0, &value)) return false;
        record->rssi = (int)value;
        if (!token(&cursor, field, sizeof(field)) || !number(field, 1, 196, &value)) return false;
        record->channel = (unsigned)value;
        if (strlen(cursor) >= sizeof(record->ssid)) return false;
        for (const unsigned char *p = (const unsigned char *)cursor; *p; ++p) {
            if (*p < 32 || *p > 126) return false;
            if (*p == '\\') {
                ++p;
                if (*p == '\\') continue;
                if (*p != 'x' || !p[1] || !p[2] || !isxdigit(p[1]) || !isxdigit(p[2])) return false;
                p += 2;
            }
        }
        strcpy(record->ssid, cursor);
        record->kind = RECORD_AP;
        return true;
    }
    if (!strncmp(line, "STA ", 4)) {
        const char *cursor = line + 4;
        if (!token(&cursor, record->station, sizeof(record->station)) || !mac_valid(record->station) || !mac_valid(cursor)) return false;
        strcpy(record->bssid, cursor);
        record->kind = RECORD_STA;
        return true;
    }
    return false;
}

const char *protocol_stub_reply(const char *command)
{
    if (!strcmp(command, "SCANAP")) return
        "AP 0 02:11:22:33:44:50 -38 1 Workshop WiFi\n"
        "AP 1 02:11:22:33:44:60 -61 6 Bench Guest\n"
        "AP 2 02:11:22:33:44:70 -76 11 \n"
        "AP 3 02:11:22:33:44:80 -67 6 Lab \\xE2\\x98\\x95\n"
        "DONE\n";
    if (!strcmp(command, "STOP")) return "DONE\n";
    if (!strcmp(command, "SCANSTA")) return
        "STA 02:AA:BB:CC:DD:01 02:11:22:33:44:50\n"
        "STA 02:AA:BB:CC:DD:02 02:11:22:33:44:60\n"
        "STA 02:AA:BB:CC:DD:01 02:11:22:33:44:60\n"
        "DONE\n";
    return "ERR SCANSTA\nDONE\n";
}
