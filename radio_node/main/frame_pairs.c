#include "frame_pairs.h"
#include <string.h>

static bool unicast(const uint8_t mac[6])
{
    static const uint8_t zero[6];
    return !(mac[0] & 1) && memcmp(mac, zero, 6) != 0;
}

bool frame_station_pair(const uint8_t *frame, size_t length, station_pair_t *pair)
{
    if (!frame || !pair || length < 24) { return false; }
    uint16_t fc = frame[0] | ((uint16_t)frame[1] << 8);
    /* Version zero, data type. Ignore management, control, IBSS and WDS. */
    if ((fc & 0x000f) != 0x0008) { return false; }
    unsigned ds = (fc >> 8) & 3;
    if (ds != 1 && ds != 2) { return false; }
    bool qos = (fc & 0x0080) != 0;
    size_t header = 24 + (qos ? 2 : 0) + (qos && (fc & 0x8000) ? 4 : 0);
    if (length < header) { return false; }
    const uint8_t *station = frame + (ds == 1 ? 10 : 4);
    const uint8_t *bssid = frame + (ds == 1 ? 4 : 10);
    if (!unicast(station) || !unicast(bssid) || !memcmp(station, bssid, 6)) {
        return false;
    }
    memcpy(pair->station, station, 6);
    memcpy(pair->bssid, bssid, 6);
    return true;
}
