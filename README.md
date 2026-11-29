# GhostNet Dual-C3

A two-chip ESP32-C3 WiFi recon tool that stays controllable over its own WiFi *while it
scans* — something a single ESP32 can't do.

## Why two chips?

A single ESP32 has one radio. The moment it enters monitor mode to sniff stations
(scansta -> WIFI_MODE_NULL), its SoftAP tears down — so if you were driving it from a phone
over that AP, you lose the connection mid-scan. That's the wall a lot of single-chip
"phone-controlled" builds hit.

This project splits the job across two ESP32-C3s:
- Host (ghostnet_master/) — runs the GhostNet SoftAP and a phone-friendly web console at
  http://192.168.4.1. Never leaves AP mode.
- Radio (radio_node/) — does the scanning in monitor mode. Never runs an AP.

They talk over UART: the host sends text commands, the radio scans and streams results back.
Because the radio owns monitor mode and the host owns the AP, the control channel never
drops — you can station-scan without losing your phone.

## Single-C3 option (no second chip)

Don't want to solder two boards? One C3 covers most of it — a single chip can serve the
console and do AP scanning on its own. (This repo ships the two-chip split; for single-chip,
flash Ghost ESP / Marauder, or roll a combined build.)

The one thing you give up is station scanning. On a single radio, a station scan drops the
chip into monitor mode and tears down your control AP mid-scan, so you lose the page until
it reboots. AP scan is fine — just a brief blip during the sweep; station scan is the only
real casualty.

That single limitation is the whole reason the two-chip version exists:
- One C3  — console + AP scan, zero soldering. You lose clean station scanning.
- Two C3s — station scanning that never drops the AP, for one more $3 chip and three wires.

## Hardware

2x ESP32-C3 Super Mini, 3 wires:
- Host GPIO4 (TX)  -> Radio GPIO5 (RX)
- Radio GPIO4 (TX) -> Host GPIO5 (RX)
- Host GND         -> Radio GND
Both ends: UART1, 115200 8N1.

C3 Super Mini note: the common Super Mini has a weak ceramic antenna. If WiFi is
intermittent, cap TX power to ~15 dBm — it stabilizes immediately.

## Protocol

Newline-delimited text over UART (also the USB console, for testing):
- SCANAP  -> "AP <idx> <bssid> <rssi> <channel> <ssid>" lines, then DONE
- SCANSTA -> "STA <sta_mac> <ap_bssid>" lines, then DONE
- STOP    -> aborts, then DONE

## Build & flash

Both are ESP-IDF projects; flash each C3 over its own USB-C. See each folder's README for
exact commands.

## Status / honesty

A minimal, educational build: it proves the two-chip workaround and does AP + station
scanning without dropping the control AP. The other console tabs are scaffolded, not yet
wired to radio commands.

If you want a full-featured pocket WiFi tool, you probably don't want two chips at all —
flash Marauder or Ghost ESP onto a single screen board (e.g. a CYD / ESP32-2432S028). A
screen removes the need for a control AP entirely, so one chip can do it all. This repo
exists to solve the narrow problem of staying phone-controllable during a scan, and as a
from-scratch look at the host/radio split.

## Credits

- UI & inspiration: Spooks4576 Ghost ESP
- ESP32 Marauder (justcallmekoko)
- Espressif ESP-IDF

## License

TODO — pick one (and honor Ghost ESP's terms for any derived UI).
