# ESP32-C3 radio node

Standalone ESP-IDF v5.3.1 project for the radio ESP32-C3 Super Mini. Identify it
by USB serial/MAC **84:C7:BB:FC:64:98**, not a changing `/dev/ttyACM*` number.
The master has MAC **44:7B:30:85:25:B8**; do not flash it with this project.
Replaces Ghost ESP on the board. Original Ghost sources remain at `/root/ghost_src`.
The radio runs in station mode, never hosts an AP, never associates to a network,
and has no HTTP server, UI, BLE, or attack commands. Wi-Fi configuration uses RAM;
it does not read Ghost's saved network credentials.

## Wire protocol

Two independent command transports are active together:

- Native **USB Serial/JTAG**, still usable for standalone tests. Open at 115200
  baud, 8N1, no flow control, as before.
- Dedicated **UART1**, **TX GPIO4**, **RX GPIO5**, **115200 baud, 8N1**, no flow
  control. UART0 and USB GPIO18/19 are untouched. GPIO4/5 are unused by other radio
  code and are **not** C3 strapping pins (those are GPIO2/8/9), per the
  [Espressif GPIO reference](https://docs.espressif.com/projects/esp-idf/en/v5.3/esp32c3/api-reference/peripherals/gpio.html).

Commands are case sensitive. Terminate commands with LF (`\n`); CRLF is also
accepted. Responses use LF only. The AP/STA/DONE/ERR formats are unchanged. Replies
go **only to the transport that sent the request**; there is no command echo or
prompt, and no normal application logging on either protocol stream.

A single USB-only boot diagnostic reports UART setup and the peripheral's internal
loopback self-check, before command service begins:

```text
UART1 ready TX=4 RX=5 baud=115200 8N1; internal loopback PASS (ESP_OK)
```

The self-check sends and receives a binary test pattern **internally**, before
mapping TX to GPIO4, then disables loopback, clears RX and assigns the pins.
It does not send test bytes or diagnostic text to the master. This checks the
UART peripheral/driver, not a physical jumper, solder joint or cable. If UART
initialization fails, USB reports the failure and remains usable.

Send one request and read through its final `DONE` before the next request.
`STOP` may interrupt a request. Its one `DONE` closes the cancelled operation;
there is no second completion for the cancelled scan and no later result lines.
A new scan submitted while one is running supersedes it; hosts should use the
one-request-at-a-time convention to avoid ambiguous completions. The scan worker
is shared across USB and UART. Each interface has its own partial-line/CRLF/error
state. A valid command from the other interface cancels the old operation and
closes the old request with DONE on its original interface; the new request then
replies on its own interface. STOP on either transport can therefore cancel a
scan started on the other. Unknown commands do not cancel a running scan.
An absent or non-reading USB host has a bounded write wait and cannot indefinitely
stall the UART command path. Responses are not mirrored to USB during UART use.

| Input | Response |
| --- | --- |
| `SCANAP\n` | Zero or more `AP` lines, then `DONE\n` |
| `SCANSTA\n` | Zero or more `STA` lines, then `DONE\n` |
| `STOP\n` | `DONE\n`, including when idle |
| Any unknown command | `ERR <command>\nDONE\n` |

Exact result formats:

```text
AP <idx> <bssid> <rssi> <channel> <ssid>\n
STA <sta_mac> <ap_bssid>\n
DONE\n
ERR <command>\n
```

- AP indices start at 0 for each response and increase by one.
- MACs are uppercase hex octets separated by colons, e.g. `20:E5:2A:0C:FD:59`.
- RSSI is a signed decimal dBm value; channel is decimal.
- SSID is the entire remainder after the first five spaces in an AP line.
  Preserve spaces inside it; do not split the entire line on whitespace.
  A hidden SSID is empty: the line ends with the channel's separator space and LF.
- Printable ASCII SSID bytes are preserved, except backslash is escaped as `\\`.
  Control/non-ASCII bytes are escaped as `\xHH` to keep every record on one line.
  The SDK's NUL-terminated SSID representation ends at the first NUL byte.
- A STA record describes an observed station/AP pair, not an association query.
  The same station can appear with different APs. Exact pairs appear once per run.
- A radio/initialization/allocation failure uses `ERR SCANAP` or `ERR SCANSTA`,
  followed by `DONE`. There are no extra diagnostic lines on the protocol stream.

The ROM may print boot messages immediately after reset, before the application
starts. After opening/resetting, allow about 1.5 seconds, discard startup bytes,
then send `STOP\n` and wait for `DONE\n` to synchronize. No eFuses were changed
to suppress the ROM banner. The test client shows how to avoid serial hang-up
resets on this Linux host.

## Scan behavior

`SCANAP` starts an asynchronous active 2.4 GHz scan in station mode. It includes
hidden SSIDs. The driver determines the channel range from its country settings;
no forced country or out-of-region channel override is used. All driver results
are retrieved and driver scan memory is released. Results follow completion.
A separate serial task remains responsive while the radio worker scans.

`SCANSTA` passively listens for 6000 ms, hopping through the driver's permitted
2.4 GHz channels every 120 ms. It parses the 802.11 MAC header using ToDS/FromDS
bits, accepting only valid infrastructure data headers with unicast station and
BSSID addresses. CRC-error, short, multicast, IBSS and WDS frames are ignored.
Quiet stations and channels not visited while a packet is sent may not be seen.
The fixed collection pool retains up to 256 unique pairs per run; later new pairs
are ignored once full. Memory use is bounded, and the receive callback never
allocates, prints, or accesses USB. Collection is disabled before results print.

The radio worker notices cancellation at 10 ms intervals. The USB reader and
result writer are separate from the Wi-Fi callback; results print one line per
main-loop iteration so STOP can interrupt result delivery too. AP cancellation
consumes its scan-complete event before another scan starts, preventing a stale
completion from terminating the next request.

## Solder connections to the master

The master's existing UART1 configuration was checked in
`/root/ghostnet_master/main/radio_transport.c` and `sdkconfig`: **TX GPIO4,
RX GPIO5, 115200 baud, 8N1**, no flow control. Wire the 3.3 V logic signals:

| From | To |
| --- | --- |
| Master **GPIO4 (TX)** | Radio **GPIO5 (RX)** |
| Radio **GPIO4 (TX)** | Master **GPIO5 (RX)** |
| Master **GND** | Radio **GND** |

USB can stay connected to the radio for solo testing. No power-pin connection is
required when each board is already powered. The master is still flashed with
**STUB_MODE=1**; switch it off and rebuild/flash the master when ready to use the
wired radio. No master firmware or configuration was changed for this task.

The previous USB-only source, binary, config and documentation are preserved in
`validation/uart-before/`. New evidence uses the `validation/uart-*` prefix.

## GPIO4/5 remap verification

UART1 now uses **TX GPIO4 / RX GPIO5**. The wiring table above and the serial
check's expected boot diagnostic use this mapping. The pre-remap source,
documentation, serial checker, configuration and binary are preserved in
`validation/uart-gpio45-before/`; earlier validation evidence is unchanged.

The remapped firmware built successfully with ESP-IDF v5.3.1 on 2026-11-28
(690256 bytes; 34% of the factory partition free). `sdkconfig` and
`sdkconfig.defaults` are unchanged. Build evidence is in
`validation/uart-gpio45-build.log`.

The radio was identified with esptool as **84:C7:BB:FC:64:98** and flashed via
its stable USB device path on 2026-11-28. All three written image hashes were
verified. The new USB boot capture reports:

```text
UART1 ready TX=4 RX=5 baud=115200 8N1; internal loopback PASS (ESP_OK)
```

The full USB serial checks passed, including SCANAP (11 APs initially, 8 on the
final scan), SCANSTA (1 station/AP pair in 6.034 seconds), malformed and fragmented
commands, CRLF, and repeated STOP/cancellation/recovery (20.3–20.7 ms STOP replies).
This verifies the internal UART self-check and successful assignment of GPIO4/5;
physical pin wiring and the master/radio link were not tested. No files in
`ghostnet_master/` were changed and the master was not flashed.

Evidence: `validation/uart-gpio45-chip-id.log`, `uart-gpio45-build.log`,
`uart-gpio45-flash.log`, `uart-gpio45-boot.log`, `uart-gpio45-checks.json`,
`uart-gpio45-test.log`, `uart-gpio45-SCANAP.txt`, `uart-gpio45-SCANSTA.txt`, and
`uart-gpio45-manifest.json`. The GPIO0/1 results below are historical.

## Previous UART adaptation verification (GPIO0/1)

The firmware builds successfully (application 690256 bytes; 34% of its factory
partition remains free). Sanitizer-enabled host checks pass for independent USB
and UART input fragments, CRLF, oversized unknown-command replies, recovery and
the existing station-frame parser. The radio was subsequently connected,
identified as **84:C7:BB:FC:64:98**, and flashed successfully on 2026-11-24;
esptool verified the written bootloader, application and partition-table hashes.
No new firmware has been flashed onto the master.

Solo verification of this flashed build passed:

- USB SCANAP found **9 APs** in 2.387 seconds, then **11 APs** on the final scan.
  These are real Wi-Fi driver results, including hidden SSIDs. The AP
  `20:E5:2A:0C:FD:59` appeared on channel 3, independently matching this computer's
  active NetworkManager connection.
- The USB boot capture reports `UART1 ready TX=0 RX=1 baud=115200 8N1; internal
  loopback PASS (ESP_OK)`. No physical TX-to-RX jumper was used; external GPIO
  operation and the soldered master/radio link remain untested.
- USB SCANSTA returned **2 station/AP pairs** in 6.038 seconds. STOP during AP
  and station scans passed, with repeated cancellation acknowledgments in
  **20.3–40.5 ms**, no late output, and successful scans afterward.
- Unknown/lowercase/empty/oversized commands, split command writes and CRLF
  requests preserved their existing protocol behavior.

Evidence: `validation/uart-chip-id.log`, `uart-flash.log`, `uart-boot.log`,
`uart-SCANAP.txt`, `uart-SCANSTA.txt`, `uart-checks.json`, `uart-test.log`,
`uart-host-wifi.txt`, and `uart-manifest.json`. Earlier verification files remain
preserved.

To verify the current GPIO4/5 build after identifying and flashing the radio, run:

```sh
python3 tests/serial_check.py --port /dev/ttyACM_RADIO --stage uart-gpio45 --full --require-uart
```

That check captures the boot diagnostic and real SCANAP/SCANSTA responses, tests
STOP/cancellation, and preserves the earlier `final-*` verification files.

Host checks:

```sh
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
  -I main main/command_input.c tests/test_command_input.c -o /tmp/radio-command-input-check
/tmp/radio-command-input-check
```

## Build and flash

```sh
cd /root/radio_node
export IDF_PATH=/root/esp-idf
. "$IDF_PATH/export.sh"
idf.py set-target esp32c3
idf.py build
idf.py -p /dev/ttyACM0 flash
```

Confirm the target MAC with esptool before flashing. `/dev/ttyACM0` is only an
example port; on 2026-11-24 it was reassigned from the master to the radio after
the USB boards were exchanged. Prefer the stable radio device path
`/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_84:C7:BB:FC:64:98-if00`.

Firmware: `build/radio_node.bin`; flash layout: `build/flash_args`.
The board is an ESP32-C3, revision v0.4, 4 MB flash. The new partition layout has
one factory application; no running Ghost application or Ghost AP remains.

## Verification

SCANAP-only firmware was built, flashed, and tested successfully **before**
SCANSTA was added. That source, binary, and transcripts are under
`validation/stage1-*`.

The final firmware was built/flashed with verified flash hashes and tested using
`tests/serial_check.py`. Captured records are literal device replies:

- `validation/final-SCANAP.txt`: final AP response, ending in DONE.
- `validation/final-SCANSTA.txt`: six-second passive scan response.
- `validation/final-checks.json`: counts, durations, repeated STOP timings.
- `validation/final-test.log`: test summary and actual protocol responses.
- `validation/final-build.log`, `validation/final-flash.log`: build/flash evidence.

The station check captured the host's MAC `2C:6F:C9:1B:1E:05` with its actual AP
`20:E5:2A:0C:FD:59`, independently confirmed using NetworkManager. Normal ICMP
traffic to the host's local gateway was used to make its Wi-Fi frames observable.
Serial checks also cover unknown/lowercase/empty/long commands, split command
writes, CRLF input, unique station pairs, STOP for both scan types, no late output
after STOP, and a successful AP scan after station/cancellation activity.

Run hardware checks (overwrites final transcripts with a fresh capture):

```sh
python tests/serial_check.py --port /dev/ttyACM0 --stage final
```

Parser checks exercise address direction, truncated and QoS/HT headers,
multicast/zero addresses, incorrect frame types and WDS/IBSS rejection:

```sh
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -I main main/frame_pairs.c tests/test_frame_pairs.c -o /tmp/radio-node-frame-check
/tmp/radio-node-frame-check
```

SDK reference: [Espressif Wi-Fi API](https://docs.espressif.com/projects/esp-idf/en/v5.3/esp32c3/api-reference/network/esp_wifi.html).
