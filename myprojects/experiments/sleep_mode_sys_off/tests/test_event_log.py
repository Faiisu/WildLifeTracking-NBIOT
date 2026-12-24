#!/usr/bin/env python3
"""Write the event log with the real event_log.c and decode it with the real tool."""
from pathlib import Path
import subprocess
import sys
import tempfile

APP = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(APP / 'tools'))
import read_event_log as tool  # noqa: E402

MOCK = r'''
#pragma once
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#define BUILD_ASSERT(c, m) _Static_assert(c, m)
#define LOG_MODULE_REGISTER(...)
#define LOG_ERR(...) ((void)0)
#define FIXED_PARTITION_ID(x) 0
#define FIXED_PARTITION_OFFSET(x) 0xd8000
#define FIXED_PARTITION_SIZE(x) 0x10000
struct flash_area { int unused; };
extern uint8_t flash[0x10000];
extern uint32_t uptime;
static inline uint32_t k_uptime_get_32(void) { return uptime; }
static inline int flash_area_open(int id, const struct flash_area **a)
{ static struct flash_area area; (void)id; *a = &area; return 0; }
static inline void flash_area_close(const struct flash_area *a) { (void)a; }
static inline int flash_area_read(const struct flash_area *a, uint32_t o, void *d, uint32_t n)
{ (void)a; assert(o + n <= sizeof(flash)); memcpy(d, flash + o, n); return 0; }
static inline int flash_area_erase(const struct flash_area *a, uint32_t o, uint32_t n)
{ (void)a; assert(o % 4096 == 0 && n == 4096); memset(flash + o, 0xff, n); return 0; }
static inline int flash_area_write(const struct flash_area *a, uint32_t o, const void *s, uint32_t n)
{
	(void)a;
	for (uint32_t i = 0; i < n; i++) {
		assert(flash[o + i] == 0xff); /* NOR flash: only write erased bytes. */
		flash[o + i] = ((const uint8_t *)s)[i];
	}
	return 0;
}
static inline uint16_t crc16_itu_t(uint16_t crc, const uint8_t *p, size_t n)
{
	while (n--) {
		crc ^= (uint16_t)(*p++ << 8);
		for (int i = 0; i < 8; i++) {
			crc = (crc & 0x8000) ? (uint16_t)(crc << 1) ^ 0x1021 : (uint16_t)(crc << 1);
		}
	}
	return crc;
}
'''

# argv: image file, number of cycles, tear a write after this many cycles (or -1).
TEST = r'''
#include <stdio.h>
#include <stdlib.h>
#include "event_log.c"
uint8_t flash[0x10000];
uint32_t uptime;
int main(int argc, char **argv)
{
	int cycles = atoi(argv[2]), tear = atoi(argv[3]);
	(void)argc;
	memset(flash, 0x5a, sizeof(flash)); /* Old firmware may have left data here. */
	for (int i = 0; i < cycles; i++) {
		next_seq = 1; next_sector = 0; next_index = 0; area = NULL; /* Cold boot. */
		assert(event_log_init() == 0);
		uptime = 5;
		assert(event_log_add(EVENT_LOG_BOOT, i ? EVENT_LOG_WAKE_TIMER :
				     EVENT_LOG_WAKE_POWER_ON, 0) == 0);
		if (i == tear) {
			flash[next_sector * SECTOR_SIZE + next_index * 16] = 0x12;
			continue;
		}
		uptime = 10000;
		assert(event_log_add(EVENT_LOG_SLEEP, EVENT_LOG_WAKE_OTHER, 0) == 0);
	}
	FILE *f = fopen(argv[1], "wb");
	assert(f && fwrite(flash, 1, sizeof(flash), f) == sizeof(flash));
	return fclose(f);
}
'''


def to_hex(image):
    def line(address, kind, data):
        raw = bytes([len(data)]) + address.to_bytes(2, 'big') + bytes([kind]) + data
        return ':' + (raw + bytes([-sum(raw) & 0xFF])).hex().upper()

    lines = []
    for offset in range(0, len(image), 16):
        address = tool.ADDRESS + offset
        if offset == 0 or address & 0xFFFF == 0:
            lines.append(line(0, 4, (address >> 16).to_bytes(2, 'big')))
        lines.append(line(address & 0xFFFF, 0, image[offset:offset + 16]))
    return '\n'.join(lines + [':00000001FF'])


with tempfile.TemporaryDirectory(prefix='event-log-test-') as tmp:
    root = Path(tmp)
    (root / 'mock.h').write_text(MOCK)
    for name in ('kernel', 'logging/log', 'storage/flash_map', 'sys/crc', 'sys/util'):
        header = root / 'zephyr' / f'{name}.h'
        header.parent.mkdir(parents=True, exist_ok=True)
        header.write_text('#include "mock.h"\n')
    (root / 'test.c').write_text(TEST)
    subprocess.run(['cc', '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-I', str(root),
                    '-I', str(APP / 'src'), str(root / 'test.c'), '-o', str(root / 'test')],
                   check=True)

    def run(cycles, tear=-1):
        subprocess.run([str(root / 'test'), str(root / 'image'), str(cycles), str(tear)],
                       check=True)
        return tool.decode(tool.parse_intel_hex(to_hex((root / 'image').read_bytes())))

    records = run(3)
    assert [r['seq'] for r in records] == [1, 2, 3, 4, 5, 6]
    assert [r['event'] for r in records] == ['BOOT', 'SLEEP'] * 3
    assert [r['wake'] for r in records[::2]] == ['power-on', 'timer', 'timer']
    assert records[1]['uptime_ms'] == 10000

    records = run(3, tear=1)
    assert [r['event'] for r in records] == ['BOOT', 'SLEEP', 'BOOT', 'BOOT', 'SLEEP']
    assert 'never reached System OFF: 1' in tool.summarize(records)

    # More than the capacity: the newest records stay, in order and without gaps.
    records = run(5000)
    sequence = [r['seq'] for r in records]
    assert sequence[-1] == 10000 and 15 * 256 <= len(sequence) <= 16 * 256
    assert sequence == list(range(sequence[0], 10001))

print('PASS: append across cold boots, torn record, wrap-around, HEX decoding')
