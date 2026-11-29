#include "protocol.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void check_ap(void)
{
    protocol_record_t r;
    assert(protocol_parse_line("AP 0 02:11:22:33:44:50 -38 1 Workshop WiFi", &r));
    assert(r.kind == RECORD_AP && r.index == 0 && r.rssi == -38 && r.channel == 1);
    assert(!strcmp(r.ssid, "Workshop WiFi"));
    assert(protocol_parse_line("AP 2 02:11:22:33:44:70 -76 11 ", &r));
    assert(!r.ssid[0]);
    assert(protocol_parse_line("AP 1 02:11:22:33:44:50 -50 6   spaced  ssid ", &r));
    assert(!strcmp(r.ssid, "  spaced  ssid "));
    assert(protocol_parse_line("AP 1 02:11:22:33:44:50 -50 6 back\\\\slash \\xE2\\x98\\x95", &r));
    assert(!strcmp(r.ssid, "back\\\\slash \\xE2\\x98\\x95"));
    assert(protocol_parse_line("AP 1 02:11:22:33:44:50 -50 6 <img src=x onerror=alert(1)>", &r));
    const char *bad[] = {
        "AP 0 02:11:22:33:44:50 -38 1", "AP x 02:11:22:33:44:50 -38 1 name",
        "AP 0 02:11:22:33:44:ZZ -38 1 name", "AP 0 02:11:22:33:44:50 1 1 name",
        "AP 0 02:11:22:33:44:50 -128 1 name", "AP 0 02:11:22:33:44:50 -40 0 name",
        "AP 0 02:11:22:33:44:50 -40 6 bad\\", "AP 0 02:11:22:33:44:50 -40 6 bad\\x",
        "AP 0 02:11:22:33:44:50 -40 6 bad\\xA", "AP 0 02:11:22:33:44:50 -40 6 bad\\q",
        "DONE extra", "ap 0 02:11:22:33:44:50 -38 1 name"
    };
    for (size_t i = 0; i < sizeof(bad)/sizeof(bad[0]); ++i) assert(!protocol_parse_line(bad[i], &r));
    assert(protocol_parse_line("DONE", &r) && r.kind == RECORD_DONE);
    assert(protocol_parse_line("ERR SCANAP", &r) && r.kind == RECORD_ERROR);
}

int main(int argc, char **argv)
{
    check_ap();
    protocol_record_t station;
    assert(protocol_parse_line("STA 02:AA:BB:CC:DD:01 02:11:22:33:44:50", &station));
    assert(station.kind == RECORD_STA && !strcmp(station.station, "02:AA:BB:CC:DD:01"));
    assert(!protocol_parse_line("STA 02:AA:BB:CC:DD:01 02:11:22:33:44:50 extra", &station));
    assert(!protocol_parse_line("STA 02:AA:BB:CC:DD:XX 02:11:22:33:44:50", &station));
    const char *stub = protocol_stub_reply("SCANAP");
    FILE *fixture = fopen("validation/stub-SCANAP.txt", "wb");
    assert(fixture); fputs(stub, fixture); fclose(fixture);
    fixture = fopen("validation/stub-SCANSTA.txt", "wb");
    assert(fixture); fputs(protocol_stub_reply("SCANSTA"), fixture); fclose(fixture);
    for (int i = 1; i < argc; ++i) {
        FILE *input = fopen(argv[i], "r"); assert(input);
        char line[256]; unsigned count = 0;
        while (fgets(line, sizeof(line), input)) {
            line[strcspn(line, "\r\n")] = 0;
            protocol_record_t record;
            assert(protocol_parse_line(line, &record));
            if (record.kind == RECORD_AP || record.kind == RECORD_STA) ++count;
        }
        fclose(input);
        printf("Validated %u records from %s\n", count, argv[i]);
    }
    puts("AP and STA protocol tests passed");
    return 0;
}
