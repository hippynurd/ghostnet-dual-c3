#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdatomic.h>

#define RADIO_REPLY_CAPACITY 32768
typedef struct {
    char wire[RADIO_REPLY_CAPACITY];
    size_t length;
    unsigned ap_count;
    unsigned station_count;
    bool done;
    bool cancelled;
    bool stop_sent;
    bool radio_error;
} radio_reply_t;

esp_err_t radio_transport_init(void);
esp_err_t radio_exchange(const char *command, atomic_bool *cancel, radio_reply_t *reply);
