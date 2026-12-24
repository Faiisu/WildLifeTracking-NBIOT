#!/usr/bin/env python3
"""Read the sleep_mode_sys_off event log over J-Link and print it.

The firmware writes the log to internal flash (src/event_log.c), so it survives
System OFF, power loss, and reflashing the same firmware.
"""
import argparse
import binascii
import csv
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ADDRESS = 0xD8000
SIZE = 0x10000
RECORD = struct.Struct('<IIHBBhH')
MAGIC = 0x4C45
EVENTS = {1: 'BOOT', 2: 'SLEEP'}
WAKES = {0: 'other', 1: 'power-on', 2: 'reset pin', 3: 'debugger', 4: 'timer', 5: 'MODE',
         6: 'software'}


def parse_intel_hex(text):
    """Return the log partition as bytes; addresses not in the file read as erased."""
    image = bytearray(b'\xff' * SIZE)
    base = 0
    found = False
    for number, line in enumerate(text.splitlines(), 1):
        line = line.strip()
        if not line:
            continue
        raw = bytes.fromhex(line[1:]) if line.startswith(':') else b''
        if len(raw) < 5 or len(raw) != raw[0] + 5 or sum(raw) & 0xFF:
            raise ValueError(f'invalid Intel HEX record on line {number}')
        kind, data = raw[3], raw[4:-1]
        if kind == 0:
            start = base + int.from_bytes(raw[1:3], 'big') - ADDRESS
            for offset, value in enumerate(data, start):
                if 0 <= offset < SIZE:
                    image[offset] = value
                    found = True
        elif kind == 2:
            base = int.from_bytes(data, 'big') << 4
        elif kind == 4:
            base = int.from_bytes(data, 'big') << 16
    if not found:
        raise ValueError(f'no data for the log partition at 0x{ADDRESS:x}')
    return bytes(image)


def decode(image):
    """Return the valid records, oldest first."""
    records = []
    for offset in range(0, len(image), RECORD.size):
        raw = image[offset:offset + RECORD.size]
        seq, uptime_ms, magic, event, wake, result, crc = RECORD.unpack(raw)
        if magic == MAGIC and crc == binascii.crc_hqx(raw[:-2], 0):
            records.append({
                'seq': seq,
                'event': EVENTS.get(event, str(event)),
                'wake': WAKES.get(wake, str(wake)),
                'uptime_ms': uptime_ms,
                'result': result,
            })
    return sorted(records, key=lambda record: record['seq'])


def summarize(records):
    boots = [r for r in records if r['event'] == 'BOOT']
    sleeps = [r for r in records if r['event'] == 'SLEEP']
    wakes = {}
    for record in boots:
        wakes[record['wake']] = wakes.get(record['wake'], 0) + 1
    unfinished = sum(1 for a, b in zip(records, records[1:])
                     if a['event'] == 'BOOT' and b['event'] == 'BOOT')
    lines = [
        f'Records: {len(records)} (seq {records[0]["seq"]} to {records[-1]["seq"]})',
        'Boots by wake source: ' + ', '.join(f'{k}={v}' for k, v in sorted(wakes.items())),
        f'Timer arm failures: {sum(1 for r in sleeps if r["result"] != 0)}',
        f'Boots that never reached System OFF: {unfinished}',
    ]
    if sleeps:
        awake = [r['uptime_ms'] / 1000 for r in sleeps]
        lines.append(f'Awake time: mean {sum(awake) / len(awake):.3f} s, '
                     f'min {min(awake):.3f} s, max {max(awake):.3f} s')
    return '\n'.join(lines)


def read_device(nrfutil, serial):
    with tempfile.TemporaryDirectory(prefix='event-log-') as tmp:
        path = Path(tmp) / 'log.hex'
        command = [nrfutil, 'device', 'read', '--address', hex(ADDRESS),
                   '--bytes', str(SIZE), '--to-file', str(path)]
        if serial:
            command += ['--serial-number', serial]
        else:
            command += ['--traits', 'jlink']
        result = subprocess.run(command, capture_output=True, text=True, check=False)
        if result.returncode != 0:
            raise RuntimeError(f'nrfutil failed: {(result.stderr or result.stdout).strip()}')
        return path.read_text()


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--hex', type=Path, help='decode a saved HEX file, without a device')
    parser.add_argument('--save-hex', type=Path, help='also keep the raw flash image')
    parser.add_argument('--csv', type=Path, help='also write the records to a CSV file')
    parser.add_argument('--serial-number', help='J-Link serial number, if several are connected')
    parser.add_argument('--nrfutil', default='nrfutil', help='path to nrfutil')
    args = parser.parse_args()

    try:
        text = args.hex.read_text() if args.hex else read_device(args.nrfutil,
                                                                 args.serial_number)
        if args.save_hex:
            args.save_hex.write_text(text)
        records = decode(parse_intel_hex(text))
    except (OSError, RuntimeError, ValueError) as error:
        print(f'Error: {error}', file=sys.stderr)
        return 1

    if not records:
        print('The event log is empty.')
        return 0
    print(f'{"seq":>6}  {"event":<5}  {"wake source":<11}  {"uptime (s)":>10}  timer')
    for r in records:
        timer = '' if r['event'] == 'BOOT' else ('ok' if r['result'] == 0 else r['result'])
        print(f'{r["seq"]:>6}  {r["event"]:<5}  {r["wake"]:<11}  '
              f'{r["uptime_ms"] / 1000:>10.3f}  {timer}')
    print('\n' + summarize(records))
    if args.csv:
        with args.csv.open('w', newline='') as output:
            writer = csv.DictWriter(output, fieldnames=list(records[0]))
            writer.writeheader()
            writer.writerows(records)
        print(f'CSV: {args.csv.resolve()}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
