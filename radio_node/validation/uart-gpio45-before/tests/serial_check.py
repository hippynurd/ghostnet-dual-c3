#!/usr/bin/env python3
"""Run real serial protocol checks; writes exact replies to validation/."""
import argparse
import json
from pathlib import Path
import re
import termios
import time

import serial

MAC = rb'[0-9A-F]{2}(?::[0-9A-F]{2}){5}'
AP = re.compile(rb'AP (\d+) (' + MAC + rb') (-?\d+) (\d+) (.*)')
STA = re.compile(rb'STA (' + MAC + rb') (' + MAC + rb')')

class Node:
    def __init__(self, path):
        self.port = serial.Serial()
        self.port.port = path
        self.port.baudrate = 115200
        self.port.timeout = 0.02
        self.port.dtr = False
        self.port.rts = False
        self.port.open()
        attrs = termios.tcgetattr(self.port.fileno())
        attrs[2] &= ~termios.HUPCL
        termios.tcsetattr(self.port.fileno(), termios.TCSANOW, attrs)
        self.startup = b''
        deadline = time.monotonic() + 1.5
        while time.monotonic() < deadline:
            self.startup += self.port.read(4096)
        self.port.reset_input_buffer()
        self.buffer = b''

    def done(self, timeout=12):
        deadline = time.monotonic() + timeout
        lines = []
        while time.monotonic() < deadline:
            self.buffer += self.port.read(4096)
            while b'\n' in self.buffer:
                line, self.buffer = self.buffer.split(b'\n', 1)
                lines.append(line)
                if line == b'DONE':
                    return lines
        raise AssertionError(f'No DONE; partial reply: {lines!r} {self.buffer!r}')

    def request(self, data, timeout=12):
        self.port.write(data)
        self.port.flush()
        return self.done(timeout)

    def quiet(self, seconds=.3):
        deadline = time.monotonic() + seconds
        extra = self.buffer
        self.buffer = b''
        while time.monotonic() < deadline:
            extra += self.port.read(4096)
        assert not extra, f'Unexpected output after DONE: {extra!r}'

    def stop_during(self, scan):
        self.port.write(scan + b'\n')
        time.sleep(.15)
        started = time.monotonic()
        reply = self.request(b'STOP\n', 1.0)
        elapsed = time.monotonic() - started
        assert reply == [b'DONE'], (scan, reply)
        self.quiet()
        return round(elapsed * 1000, 1)


def check_ap(lines):
    assert len(lines) > 1, 'No real AP results'
    for idx, line in enumerate(lines[:-1]):
        m = AP.fullmatch(line)
        assert m is not None, f'Bad AP line: {line!r}'
        assert int(m[1]) == idx, line
        assert -127 <= int(m[3]) <= 0, line
        assert 1 <= int(m[4]) <= 14, line
    assert lines[-1] == b'DONE'


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--port', default='/dev/ttyACM0')
    parser.add_argument('--stage', default='stage1')
    parser.add_argument('--full', action='store_true', help='Run station, malformed-input and repeated STOP checks for any stage name')
    parser.add_argument('--require-uart', action='store_true', help='Require successful UART1 internal loopback in the USB boot capture')
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1] / 'validation'
    node = Node(args.port)
    report = {'port': args.port, 'stage': args.stage}
    try:
        (root / f'{args.stage}-boot.log').write_bytes(node.startup)
        if args.require_uart:
            expected = b'UART1 ready TX=0 RX=1 baud=115200 8N1; internal loopback PASS (ESP_OK)'
            assert expected in node.startup, node.startup
            report['uart_boot'] = expected.decode()
        assert node.request(b'STOP\n') == [b'DONE']
        assert node.request(b'PING\n') == [b'ERR PING', b'DONE']
        started = time.monotonic()
        first = node.request(b'SCANAP\n')
        report['scanap_seconds'] = round(time.monotonic() - started, 3)
        check_ap(first)
        node.quiet()
        report['ap_count'] = len(first) - 1
        report['stop_ap_ms'] = node.stop_during(b'SCANAP')
        if args.full or args.stage == 'final':
            for data in (b'scanap', b'WHAT EVER', b'X' * 400, b''):
                assert node.request(data + b'\n') == [b'ERR ' + data, b'DONE']
            assert node.request(b'STOP\r\n') == [b'DONE']
            node.port.write(b'SCA')
            node.quiet(.05)
            fragmented = node.request(b'NAP\n')
            check_ap(fragmented)
            started = time.monotonic()
            stations = node.request(b'SCANSTA\n')
            duration = time.monotonic() - started
            assert 5.8 <= duration <= 10, duration
            pairs = set()
            for line in stations[:-1]:
                m = STA.fullmatch(line)
                assert m is not None, line
                assert m[1] != m[2], line
                for mac in m.groups():
                    assert not (int(mac[:2], 16) & 1), line
                pairs.add(m.groups())
            assert len(pairs) == len(stations) - 1, 'Duplicate STA pairs'
            report['station_pairs'] = len(pairs)
            report['scansta_seconds'] = round(duration, 3)
            (root / f'{args.stage}-SCANSTA.txt').write_bytes(b'\n'.join(stations) + b'\n')
            report['stop_sta_ms'] = node.stop_during(b'SCANSTA')
            report['repeat_stop_ap_ms'] = [node.stop_during(b'SCANAP') for _ in range(3)]
            report['repeat_stop_sta_ms'] = [node.stop_during(b'SCANSTA') for _ in range(3)]
        # The next scan also checks that a cancelled scan cannot finish it early.
        lines = node.request(b'SCANAP\r\n')
        check_ap(lines)
        node.quiet()
        report['final_ap_count'] = len(lines) - 1
        (root / f'{args.stage}-SCANAP.txt').write_bytes(b'\n'.join(lines) + b'\n')
        (root / f'{args.stage}-checks.json').write_text(json.dumps(report, indent=2) + '\n')
        print(json.dumps(report, indent=2))
        print('Actual SCANAP response:')
        print(b'\n'.join(lines).decode('ascii'))
        if args.full or args.stage == 'final':
            print('Actual SCANSTA response:')
            print(b'\n'.join(stations).decode('ascii'))
    finally:
        node.port.close()

if __name__ == '__main__':
    main()
