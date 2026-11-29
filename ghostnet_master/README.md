# GhostNet ESP32-C3 master

Master/host firmware for the **second ESP32-C3 Super Mini**. It creates an
open `GhostNet` SoftAP and serves its embedded page at <http://192.168.4.1>.
The flashed build has **STUB_MODE=0**: scan/stop requests use the real radio
transport over **UART1 TX GPIO4 / RX GPIO5, 115200 baud, 8N1**. Stub mode is also
off in Kconfig and `sdkconfig.defaults`. The matching radio wiring is documented
under **Radio UART follow-up** below.

## Phone check

1. Keep the master powered over USB.
2. Join the open **GhostNet** Wi-Fi network.
3. Open **http://192.168.4.1**.
4. With the radio powered and wired, tap **Scan APs** for actual nearby APs.
5. Tap **Scan Stations** for station/AP pairs observed by the radio.
6. **Stop** cancels an active request or acknowledges an idle stop.

The page shows **Radio mode · UART1 link**. Results depend on radio observations;
without a responding radio, commands time out instead of returning sample data.

## Tabbed console update (2026-11-24)

The master now embeds the full **Ghost Console** shell from
`/home/user/Downloads/ghost_site(2).html`, preserving its dark purple/orange theme,
horizontal phone-friendly tabs and confirmation modal. Tabs are **Scan, Attack,
Portal, BLE, Network, Hunt, RGB, Terminal**. They support touch and keyboard
navigation. Tables scroll horizontally within the page on narrow screens.

Only **Scan APs**, **Scan Stations** and **Stop** send protocol commands. The page
uses the existing master's `/api/scan/ap`, `/api/scan/sta`, `/api/stop` and
`/api/status` routes, never Ghost ESP's `/api/command` or `/api/logs`. The parser
still requires the exact AP/STA records and final DONE, preserves SSID spaces
and renders received text safely. Stop remains available during either scan;
late cancelled responses cannot overwrite the stopped state. The local **Scan
activity** pane shows only this browser's scan requests/replies. Its Clear and
hide controls do not send commands.

Every other tab displays **Not yet supported by the radio**. All of its buttons,
inputs and forms are natively disabled; Terminal cannot send raw commands.
Transmit/attack controls retain confirmation declarations and the confirm/cancel
dialog structure, with an additional disabled-state check. Even their reserved
confirmation callbacks have no command transport. The old List/target selection,
STOP ALL, Ghost log polling and unsupported command dispatch were removed.

That UI update left the backend, radio firmware, protocol, UART1 pins
(TX GPIO4/RX GPIO5), AP settings and STUB_MODE default unchanged; its verification
used **STUB_MODE=1**. The current build disables the stub. Physical two-chip
operation remains unverified until the boards are wired together and tested.

Previous UI/source and the previously flashed application are preserved in
`validation/console-before/`. New build/flash/chip logs use `validation/console-*`;
on-board HTTP/browser reports and screenshots are in `validation/console/`.
`validation/console-manifest.json` records the source/binary hashes and checks.

The updated browser checks cover both scan tables, idle and active Stop,
recovery, all disabled tabs, no requests from unsupported controls, preserved
confirm/cancel guards, keyboard tab navigation and 320/390/1280-pixel layouts.
Use a Python environment with `websockets` 15.x for `tests/browser_check.py`.
Both Python checks accept `GHOSTNET_BASE_URL` and `GHOSTNET_VALIDATION_DIR` for a
local fixture or a different evidence directory.

### AP visibility follow-up

The initial build's GhostNet network was intermittent in independent radio
scans, and direct connection attempts sometimes timed out even though startup
logs reported a running AP. The current build explicitly broadcasts its SSID
with a 100-TU beacon interval and caps Wi-Fi transmit power at **15 dBm**. The
SSID remains **GhostNet**, open, on **2.4 GHz channel 6**. This is a transmit-power
adjustment for this bench board; it does not change the stub or radio protocol.

Fresh beacon scans, sustained HTTP checks, and disconnect/reconnect evidence
for this follow-up are recorded under `validation/ap-power-*`. The previously
verified application/source/manifest are preserved in `validation/ap-before-fix/`.
After the adjustment, 16 HTTP checks passed over 30 seconds, two independent
disconnect/reconnect cycles succeeded, and the final radio scan found GhostNet
at -51 dBm with a beacon received 55 ms earlier. These checks ran with the USB
serial monitor closed. The original computer Wi-Fi connection was restored.
Related C3 transmit-power troubleshooting is reported in the upstream
[Espressif issue #7265](https://github.com/espressif/arduino-esp32/issues/7265).

## Toolchain and board

- ESP-IDF **v5.3.1**, installed at `/root/esp-idf`.
- RISC-V GCC **13.2.0** (`esp-13.2.0_20240530`), the same compiler as the radio.
- Board: ESP32-C3 revision v0.4, embedded 4 MB flash.
- Master MAC: **44:7b:30:85:25:b8**; GhostNet BSSID: **44:7B:30:85:25:B9**.
- Flash/USB console: **115200** baud. Prefer the stable master device path
  `/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_44:7B:30:85:25:B8-if00`;
  `/dev/ttyACM*` numbering can change.
- Flash tool used: esptool **5.6.0**, with `--chip esp32c3` and 460800 baud.
- The original radio board MAC is **84:c7:bb:fc:64:98**. Do not flash that board
  with this host project; port names alone do not distinguish the boards.

Build using the existing environment:

```sh
cd /root/ghostnet_master
. /root/esp-idf/export.sh
idf.py build
# Confirm the master MAC with esptool before flashing:
idf.py -p /dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_44:7B:30:85:25:B8-if00 -b 460800 flash
```

The generated `build/flasher_args.json` places the bootloader at `0x0`, partition
table at `0x8000`, and application at `0x10000`. Bootloader, partition table, and
application were flashed and verified successfully. The final application is
`build/ghostnet_master.bin`.

## HTTP endpoints

| Method | Path | Result |
| --- | --- | --- |
| GET | `/` | One embedded HTML page, including CSS and JavaScript |
| GET | `/api/status` | JSON identifying stub mode, busy state, AP BSSID, and uptime |
| POST | `/api/scan/ap` | Execute `SCANAP`; raw AP lines followed by `DONE` |
| POST | `/api/scan/sta` | Execute `SCANSTA`; raw STA lines followed by `DONE` |
| POST | `/api/stop` | Execute `STOP`; `DONE` |

Command requests have empty bodies. A second scan while a command is active
returns HTTP 409; Stop remains responsive because scans run outside the HTTP
server task. A transport or malformed-response failure returns HTTP 502.
The page validates completion before rendering and uses DOM text nodes for
SSID/MAC values. It ignores a cancelled request's late HTTP completion.

```sh
curl --noproxy '*' -X POST http://192.168.4.1/api/scan/ap
curl --noproxy '*' -X POST http://192.168.4.1/api/scan/sta
curl --noproxy '*' -X POST http://192.168.4.1/api/stop
```

## Radio contract

**No wire-format changes were made.** The parser was reconciled against the
radio's source, README, and saved actual SCANAP/SCANSTA replies:

```text
AP <idx> <bssid> <rssi> <channel> <ssid>
STA <sta_mac> <ap_bssid>
DONE
```

Commands and lines use LF; CRLF replies are also accepted. `ERR <command>` then
`DONE` is the radio's existing error response and is supported. AP indices start
at zero. SSID is the complete remainder after the channel's separator, including
leading/interior/trailing spaces. A hidden SSID is empty, with the separator
space still present in the wire line. The page displays that empty value as
`(hidden)`. The radio's `\\` and `\xHH` SSID escapes remain literal in the table.
Station rows represent observed station/AP pairs; one station may have more
than one AP entry.

## UART mode (STUB_MODE=0)

`main/CMakeLists.txt` defines the compile-time **STUB_MODE** macro from
`CONFIG_GHOSTNET_STUB_MODE`; it is OFF in `sdkconfig`, `sdkconfig.defaults` and
the Kconfig default. CMake therefore compiles the master with **STUB_MODE=0**.
For standalone canned-data demos only, `idf.py menuconfig` can enable the solo
stub under **GhostNet master**; rebuild and flash after any mode change.

The non-stub branch uses dedicated **UART1**, 115200 baud, 8N1, no flow control:

- Master TX: **GPIO4** (configurable).
- Master RX: **GPIO5** (configurable).
- UART0 is not used for the radio; the master console is USB Serial/JTAG.

That branch sends LF-terminated SCANAP/SCANSTA/STOP commands, assembles bounded
reply lines, waits through DONE, supports cancellation, and reports timeouts.
The physical link has not yet been exercised with a radio.

### Radio UART follow-up (2026-11-24; pin remap 2026-11-28)

The radio-only firmware update in `/root/radio_node` now accepts this exact
contract over **both native USB Serial/JTAG and UART1**, routing replies to the
requester's transport. Radio UART1 is **TX GPIO4 / RX GPIO5, 115200 baud, 8N1**,
with no flow control. USB remains available for solo testing. The radio board
MAC **84:C7:BB:FC:64:98** was confirmed before flashing; verified flash hashes,
real USB scans, and the UART1 internal loopback PASS for the GPIO4/5 build are
recorded in `/root/radio_node/validation/uart-gpio45-*`.

Connect **master GPIO4 TX → radio GPIO5 RX**, **radio GPIO4 TX → master GPIO5 RX**,
and **GND → GND**. The master's current configuration enables real UART commands
with **STUB_MODE=0**. The radio firmware was not changed by this master update.
The radio's internal loopback does not verify the external pins, solder joints
or cable.

## UART-mode build and flash verification (2026-11-28)

The master was identified with esptool as **44:7B:30:85:25:B8** before flashing
through its stable USB device path. The ESP-IDF v5.3.1 build succeeded
(831760-byte application; 21% of the factory partition free). Generated compiler
commands for `master_main.c`, `radio_transport.c` and `protocol.c` all contain
**`-DSTUB_MODE=0`**; generated configuration also confirms the stub is disabled.
The build reports an unused `http_selftest` function warning because that
existing self-test is only launched in stub mode.

All three flashed image hashes were verified. The USB boot capture confirms:

```text
GhostNet master starting; STUB_MODE=0; target=ESP32-C3
STUB_MODE=0; UART1 TX=4 RX=5 115200 8N1 (console separate)
AP GhostNet started (open); http://192.168.4.1
HTTP server listening on port 80; STUB_MODE=0
```

This verifies the flashed mode, UART initialization, and AP/HTTP startup; the
physical master/radio link was not tested. `radio_node/` was left untouched.
The previous configuration, README and binary are preserved in
`validation/uart-live-before/`. New evidence is in `validation/uart-live-chip-id.log`,
`uart-live-config.log`, `uart-live-build.log`, `uart-live-flash.log`,
`uart-live-boot.log`, and `uart-live-manifest.json`.

## Previous stub-mode verification

AP parsing and button/table tests passed before station support was added.
Final verification covered:

- Sanitizer-enabled C parser tests, including actual saved radio records
  (15 APs and 5 station/AP pairs), hidden/spaced/escaped SSIDs, and malformed lines.
- Embedded JavaScript button-to-table tests for APs, stations, safe text rendering,
  incomplete/error replies, and Stop.
- Successful ESP-IDF build and compiler check of the STUB_MODE=0 UART1 branch.
- Verified flash hashes and serial startup showing STUB_MODE=1, open GhostNet,
  DHCP at 192.168.4.1, and HTTP server startup.
- On-device HTTP loopback self-checks for the page, status, AP scan, station scan,
  and Stop; serial logs include their raw contract replies.
- This computer actually joined GhostNet at **192.168.4.2**, using the master's
  BSSID. curl retrieved both exact canned responses over Wi-Fi.
- Live HTTP checks verified idle Stop, cancellation of AP and station scans, and
  successful scans after cancellation.
- Installed Chrome, in headless mode with a **390×844** phone viewport, clicked
  the actual board's buttons and rendered **4 AP rows** and **3 station rows**.
  The page itself stayed within the viewport; the results table scrolls horizontally.

The computer's original Wi-Fi connection was restored after the checks; the
temporary GhostNet client profile was removed. Those checks used stub mode;
their canned AP/STA counts do not describe the current UART build.

Evidence: `validation/manifest.json`, `chip-id.log`, `build-final.log`, `flash.log`,
`boot.log`, `http-checks.json`, `curl-SCANAP.txt`, `curl-SCANSTA.txt`,
`browser-checks.json`, and `mobile-ui.png`.

Tests while associated with GhostNet:

```sh
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
  -I main main/protocol.c tests/test_protocol.c -o /tmp/ghostnet-protocol-check
/tmp/ghostnet-protocol-check /root/radio_node/validation/final-SCANAP.txt \
  /root/radio_node/validation/final-SCANSTA.txt
node tests/test_page.js
python3 tests/http_check.py
/tmp/ghostnet-console-venv/bin/python tests/browser_check.py
```

SDK references: [ESP-IDF HTTP server](https://docs.espressif.com/projects/esp-idf/en/v5.3.1/esp32c3/api-reference/protocols/esp_http_server.html)
and [UART driver](https://docs.espressif.com/projects/esp-idf/en/v5.3.1/esp32c3/api-reference/peripherals/uart.html).
