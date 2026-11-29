#include "frame_pairs.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint8_t sta[6] = {0x02, 0x10, 0x20, 0x30, 0x40, 0x50};
static const uint8_t ap[6] = {0x04, 0xa0, 0xb0, 0xc0, 0xd0, 0xe0};

static void uplink(uint8_t frame[32])
{
    memset(frame, 0, 32);
    frame[0] = 0x08; frame[1] = 0x01;
    memcpy(frame + 4, ap, 6); memcpy(frame + 10, sta, 6);
}

int main(void)
{
    uint8_t frame[32];
    station_pair_t pair;
    uplink(frame);
    for (size_t n = 0; n < 24; ++n) { assert(!frame_station_pair(frame, n, &pair)); }
    assert(!frame_station_pair(NULL, 24, &pair));
    assert(!frame_station_pair(frame, 24, NULL));
    assert(frame_station_pair(frame, 24, &pair));
    assert(!memcmp(pair.station, sta, 6) && !memcmp(pair.bssid, ap, 6));
    frame[1] = 2;
    memcpy(frame + 4, sta, 6); memcpy(frame + 10, ap, 6);
    assert(frame_station_pair(frame, 24, &pair));
    assert(!memcmp(pair.station, sta, 6) && !memcmp(pair.bssid, ap, 6));
    uplink(frame); frame[1] = 0; assert(!frame_station_pair(frame, 24, &pair));
    frame[1] = 3; assert(!frame_station_pair(frame, 32, &pair));
    uplink(frame); frame[0] = 0x09; assert(!frame_station_pair(frame, 24, &pair));
    frame[0] = 0x40; assert(!frame_station_pair(frame, 24, &pair));
    uplink(frame); frame[0] = 0x88;
    assert(!frame_station_pair(frame, 24, &pair));
    assert(frame_station_pair(frame, 26, &pair));
    frame[1] |= 0x80;
    assert(!frame_station_pair(frame, 26, &pair));
    assert(frame_station_pair(frame, 30, &pair));
    uplink(frame); frame[10] |= 1; assert(!frame_station_pair(frame, 24, &pair));
    uplink(frame); frame[4] |= 1; assert(!frame_station_pair(frame, 24, &pair));
    uplink(frame); memset(frame + 10, 0, 6); assert(!frame_station_pair(frame, 24, &pair));
    uplink(frame); memset(frame + 4, 0, 6); assert(!frame_station_pair(frame, 24, &pair));
    uplink(frame); memcpy(frame + 4, sta, 6); assert(!frame_station_pair(frame, 24, &pair));
    puts("802.11 address/direction/length/validity checks passed");
}
