# ESP32-C3 radio node

Standalone ESP-IDF v5.3.1 project for the ESP32-C3 Super Mini on `/dev/ttyACM0`.
Replaces Ghost ESP on the board. Original Ghost sources remain at `/root/ghost_src`.
The radio runs in station mode, never hosts an AP, never associates to a network,
and has no HTTP server, UI, BLE, or attack commands. Wi-Fi configuration uses RAM;
it does not read Ghost's saved network credentials.

## Wire protocol

USB Serial/JTAG, opened at 115200 baud, 8N1, no flow control. This is the native
USB connection, not GPIO UART. Commands are case sensitive. Terminate commands
with LF (`\n`); CRLF is also accepted. Responses use LF only. There is no command
echo, prompt, ready banner, or normal application logging.

Send one request and read through its final `DONE` before the next request.
`STOP` may interrupt a request. Its one `DONE` closes the cancelled operation;
there is no second completion for the cancelled scan and no later result lines.
A new scan submitted while one is running supersedes it; hosts should use the
one-request-at-a-time convention to avoid ambiguous completions.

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

For a future UART host, replace the USB read/write transport calls in
`main/radio_node.c`; radio commands and frame parsing do not depend on USB.
No GPIO UART pin assignment or second-chip wiring has been assumed.

## Build and flash

```sh
cd /root/radio_node
export IDF_PATH=/root/esp-idf
. "$IDF_PATH/export.sh"
idf.py set-target esp32c3
idf.py build
idf.py -p /dev/ttyACM0 flash
```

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
