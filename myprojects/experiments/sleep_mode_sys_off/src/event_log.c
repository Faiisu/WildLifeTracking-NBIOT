/*
 * Copyright (c) 2026 Cellular Asset Tracker Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/util.h>

#include "event_log.h"

LOG_MODULE_REGISTER(event_log, LOG_LEVEL_INF);

#define EVENT_LOG_MAGIC  0x4C45U /* "EL" */
#define SECTOR_SIZE      4096U
#define SECTOR_COUNT     (EVENT_LOG_FLASH_SIZE / SECTOR_SIZE)

/* Little-endian on flash; tools/read_event_log.py decodes the same layout. */
struct event_record {
	uint32_t seq;
	uint32_t uptime_ms;
	uint16_t magic;
	uint8_t type;
	uint8_t wake;
	int16_t result;
	uint16_t crc;
};

#define RECORDS_PER_SECTOR (SECTOR_SIZE / sizeof(struct event_record))

BUILD_ASSERT(sizeof(struct event_record) == 16, "The decoder expects 16-byte records");
/* The reader tool uses these addresses, so the flash layout must match them. */
BUILD_ASSERT(FIXED_PARTITION_OFFSET(storage_partition) == EVENT_LOG_FLASH_ADDRESS,
	     "Event log partition moved: update EVENT_LOG_FLASH_ADDRESS and the tool");
BUILD_ASSERT(FIXED_PARTITION_SIZE(storage_partition) == EVENT_LOG_FLASH_SIZE,
	     "Event log partition resized: update EVENT_LOG_FLASH_SIZE and the tool");

static const struct flash_area *area;
static uint32_t next_seq = 1;
static uint32_t next_sector;
static uint32_t next_index;

static uint16_t record_crc(const struct event_record *rec)
{
	return crc16_itu_t(0, (const uint8_t *)rec, offsetof(struct event_record, crc));
}

static bool record_valid(const struct event_record *rec)
{
	return rec->magic == EVENT_LOG_MAGIC && rec->crc == record_crc(rec);
}

static bool record_blank(const struct event_record *rec)
{
	const uint8_t *bytes = (const uint8_t *)rec;

	for (size_t i = 0; i < sizeof(*rec); i++) {
		if (bytes[i] != 0xFFU) {
			return false;
		}
	}
	return true;
}

static int record_read(uint32_t sector, uint32_t index, struct event_record *rec)
{
	return flash_area_read(area, sector * SECTOR_SIZE + index * sizeof(*rec), rec,
			       sizeof(*rec));
}

int event_log_init(void)
{
	struct event_record rec;
	bool found = false;
	int err;

	err = flash_area_open(FIXED_PARTITION_ID(storage_partition), &area);
	if (err != 0) {
		LOG_ERR("Opening the event log partition failed: %d", err);
		area = NULL;
		return err;
	}

	/* The newest sector holds the highest first sequence number. */
	for (uint32_t sector = 0; sector < SECTOR_COUNT; sector++) {
		err = record_read(sector, 0, &rec);
		if (err != 0) {
			goto fail;
		}
		if (record_valid(&rec) && rec.seq >= next_seq) {
			next_seq = rec.seq;
			next_sector = sector;
			found = true;
		}
	}
	if (!found) {
		return 0;
	}

	/* Skip every used slot, including one torn by a power loss. */
	for (next_index = 0; next_index < RECORDS_PER_SECTOR; next_index++) {
		err = record_read(next_sector, next_index, &rec);
		if (err != 0) {
			goto fail;
		}
		if (record_blank(&rec)) {
			break;
		}
		if (record_valid(&rec)) {
			next_seq = rec.seq;
		}
	}
	next_seq++;
	return 0;

fail:
	LOG_ERR("Reading the event log failed: %d", err);
	flash_area_close(area);
	area = NULL;
	return err;
}

int event_log_add(enum event_log_type type, enum event_log_wake wake, int result)
{
	struct event_record rec = {
		.seq = next_seq,
		.uptime_ms = k_uptime_get_32(),
		.magic = EVENT_LOG_MAGIC,
		.type = (uint8_t)type,
		.wake = (uint8_t)wake,
		.result = (int16_t)result,
	};
	int err;

	if (area == NULL) {
		return -ENODEV;
	}

	if (next_index >= RECORDS_PER_SECTOR) {
		next_sector = (next_sector + 1U) % SECTOR_COUNT;
		next_index = 0;
	}
	if (next_index == 0U) {
		err = flash_area_erase(area, next_sector * SECTOR_SIZE, SECTOR_SIZE);
		if (err != 0) {
			LOG_ERR("Erasing event log sector %u failed: %d", next_sector, err);
			return err;
		}
	}

	rec.crc = record_crc(&rec);
	err = flash_area_write(area, next_sector * SECTOR_SIZE + next_index * sizeof(rec), &rec,
			       sizeof(rec));
	/* A failed write may have used the slot, so never write it again. */
	next_index++;
	if (err != 0) {
		LOG_ERR("Writing event log record %u failed: %d", rec.seq, err);
		return err;
	}
	next_seq++;
	return 0;
}
