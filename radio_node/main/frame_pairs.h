#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t station[6];
    uint8_t bssid[6];
} station_pair_t;

/* An 802.11 MAC frame, without the trailing FCS. */
bool frame_station_pair(const uint8_t *frame, size_t length, station_pair_t *pair);
