/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 * Copyright (c) 2026 Cellular Asset Tracker Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#if defined(CONFIG_TRACKER_BACKLOG_PERSIST_NVS)
#include <zephyr/device.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/fs/nvs.h>
#include <zephyr/storage/flash_map.h>
#endif

#include "tracker_backlog.h"
#include "tracker_status.h"

LOG_MODULE_REGISTER(tracker_backlog, LOG_LEVEL_INF);

/*
 * ADR 0005 Adaptive Stride Sampling:
 * Keeps every Nth fix in a fixed-capacity buffer. When full, the stride
 * doubles and existing entries are refiltered to multiples of the new stride,
 * maintaining even temporal coverage across long LTE/MQTT outages.
 *
 * When CONFIG_TRACKER_BACKLOG_PERSIST_NVS=y (System OFF mode), metadata and
 * slots are mirrored to internal NVS storage_partition so unsent fixes survive
 * sys_poweroff() cold boots.
 */
struct backlog_slot {
	struct tracker_location_fix fix;
	uint32_t seq;
};

static struct backlog_slot entries[CONFIG_TRACKER_BACKLOG_CAPACITY];
static size_t count;
static uint32_t next_seq = 1;
static uint32_t stride = 1;

#if defined(CONFIG_TRACKER_BACKLOG_PERSIST_NVS)
#define BACKLOG_NVS_MAGIC      0x424B4C47U /* "BKLG" */
#define BACKLOG_NVS_VERSION    1U
#define BACKLOG_NVS_KEY_META   1U
#define BACKLOG_NVS_KEY_SLOT0  100U

struct backlog_nvs_meta {
	uint32_t magic;
	uint32_t version;
	uint32_t count;
	uint32_t next_seq;
	uint32_t stride;
};

static struct nvs_fs backlog_fs;
static bool nvs_ready;

static void nvs_save_meta(void)
{
	struct backlog_nvs_meta meta = {
		.magic = BACKLOG_NVS_MAGIC,
		.version = BACKLOG_NVS_VERSION,
		.count = (uint32_t)count,
		.next_seq = next_seq,
		.stride = stride,
	};
	int rc;

	if (!nvs_ready) {
		return;
	}

	rc = nvs_write(&backlog_fs, BACKLOG_NVS_KEY_META, &meta, sizeof(meta));
	if (rc < 0) {
		LOG_WRN("Failed to persist backlog metadata to NVS: %d", rc);
	}
}

static void nvs_save_slot(size_t index)
{
	int rc;

	if (!nvs_ready || index >= CONFIG_TRACKER_BACKLOG_CAPACITY) {
		return;
	}

	rc = nvs_write(&backlog_fs, (uint16_t)(BACKLOG_NVS_KEY_SLOT0 + index),
		       &entries[index], sizeof(entries[index]));
	if (rc < 0) {
		LOG_WRN("Failed to persist backlog slot %zu to NVS: %d", index, rc);
	}
}

static void nvs_sync_all(void)
{
	if (!nvs_ready) {
		return;
	}

	for (size_t i = 0; i < count; i++) {
		nvs_save_slot(i);
	}
	nvs_save_meta();
}

static int nvs_init_and_restore(void)
{
	struct flash_pages_info page_info;
	struct backlog_nvs_meta meta;
	size_t part_size = FIXED_PARTITION_SIZE(storage_partition);
	int rc;

	backlog_fs.flash_device = FIXED_PARTITION_DEVICE(storage_partition);
	if (backlog_fs.flash_device == NULL || !device_is_ready(backlog_fs.flash_device)) {
		LOG_ERR("NVS flash device is not ready");
		return -ENODEV;
	}

	backlog_fs.offset = FIXED_PARTITION_OFFSET(storage_partition);
	rc = flash_get_page_info_by_offs(backlog_fs.flash_device, backlog_fs.offset, &page_info);
	if (rc != 0) {
		LOG_ERR("flash_get_page_info_by_offs failed: %d", rc);
		return rc;
	}

	backlog_fs.sector_size = page_info.size;
	backlog_fs.sector_count = (uint16_t)(part_size / page_info.size);
	if (backlog_fs.sector_count < 2U) {
		LOG_ERR("storage_partition too small for NVS (%zu bytes)", part_size);
		return -ENOSPC;
	}

	rc = nvs_mount(&backlog_fs);
	if (rc != 0) {
		LOG_ERR("nvs_mount failed: %d", rc);
		return rc;
	}

	nvs_ready = true;

	rc = nvs_read(&backlog_fs, BACKLOG_NVS_KEY_META, &meta, sizeof(meta));
	if (rc != (int)sizeof(meta) || meta.magic != BACKLOG_NVS_MAGIC ||
	    meta.version != BACKLOG_NVS_VERSION) {
		LOG_INF("NVS backlog initialized empty (capacity %d)",
			CONFIG_TRACKER_BACKLOG_CAPACITY);
		return 0;
	}

	if (meta.count > CONFIG_TRACKER_BACKLOG_CAPACITY) {
		LOG_WRN("Stored NVS backlog count %u exceeds capacity %d; resetting",
			meta.count, CONFIG_TRACKER_BACKLOG_CAPACITY);
		count = 0;
		next_seq = 1;
		stride = 1;
		nvs_save_meta();
		return 0;
	}

	size_t loaded = 0;

	for (size_t i = 0; i < meta.count; i++) {
		struct backlog_slot slot;

		rc = nvs_read(&backlog_fs, (uint16_t)(BACKLOG_NVS_KEY_SLOT0 + i),
			      &slot, sizeof(slot));
		if (rc == (int)sizeof(slot)) {
			entries[loaded++] = slot;
		} else {
			LOG_WRN("Missing NVS backlog slot %zu (rc=%d)", i, rc);
		}
	}

	count = loaded;
	next_seq = (meta.next_seq == 0U) ? 1U : meta.next_seq;
	stride = (meta.stride == 0U) ? 1U : meta.stride;

	LOG_INF("Restored %zu unsent GPS fix(es) from NVS (stride %u, next_seq %u)",
		count, stride, next_seq);
	return 0;
}
#endif /* CONFIG_TRACKER_BACKLOG_PERSIST_NVS */

int tracker_backlog_init(void)
{
	count = 0;
	next_seq = 1;
	stride = 1;

#if defined(CONFIG_TRACKER_BACKLOG_PERSIST_NVS)
	return nvs_init_and_restore();
#else
	LOG_INF("RAM adaptive-stride backlog ready (capacity %d)",
		CONFIG_TRACKER_BACKLOG_CAPACITY);
	return 0;
#endif
}

void tracker_backlog_add(const struct tracker_location_fix *fix)
{
	uint32_t seq;
	bool full_rewrite = false;

	if (fix == NULL) {
		return;
	}

	if (count == 0U) {
		stride = 1U;
	}

	seq = next_seq++;
	if ((seq % stride) != 0U) {
#if defined(CONFIG_TRACKER_BACKLOG_PERSIST_NVS)
		nvs_save_meta();
#endif
		return;
	}

	if (count == CONFIG_TRACKER_BACKLOG_CAPACITY) {
		size_t write = 0;

		stride *= 2U;
		for (size_t i = 0; i < count; i++) {
			if ((entries[i].seq % stride) == 0U) {
				entries[write++] = entries[i];
			}
		}
		count = write;
		full_rewrite = true;

		if ((seq % stride) != 0U) {
#if defined(CONFIG_TRACKER_BACKLOG_PERSIST_NVS)
			nvs_sync_all();
#endif
			tracker_status_set("BACKLOG STRIDE DOUBLED");
			LOG_INF("Backlog full; stride now %u, fix waits for next multiple",
				stride);
			return;
		}
	}

	entries[count].fix = *fix;
	entries[count].seq = seq;
	count++;

#if defined(CONFIG_TRACKER_BACKLOG_PERSIST_NVS)
	if (full_rewrite) {
		nvs_sync_all();
	} else {
		nvs_save_slot(count - 1U);
		nvs_save_meta();
	}
#else
	ARG_UNUSED(full_rewrite);
#endif

	tracker_status_set("BACKLOG FIX STORED");
	LOG_INF("Buffered GPS fix (%zu/%d, stride %u)",
		count, CONFIG_TRACKER_BACKLOG_CAPACITY, stride);
}

size_t tracker_backlog_count(void)
{
	return count;
}

uint32_t tracker_backlog_stride(void)
{
	return stride;
}

bool tracker_backlog_peek_oldest(struct tracker_location_fix *out)
{
	if (count == 0U || out == NULL) {
		return false;
	}

	*out = entries[0].fix;
	return true;
}

void tracker_backlog_remove_oldest(void)
{
	if (count == 0U) {
		return;
	}

	memmove(&entries[0], &entries[1], (count - 1U) * sizeof(entries[0]));
	count--;

#if defined(CONFIG_TRACKER_BACKLOG_PERSIST_NVS)
	nvs_sync_all();
#endif
}
