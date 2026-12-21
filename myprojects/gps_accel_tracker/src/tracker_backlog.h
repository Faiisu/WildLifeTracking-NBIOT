/* SPDX-License-Identifier: Apache-2.0 */

#ifndef TRACKER_BACKLOG_H_
#define TRACKER_BACKLOG_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <nrf_modem_gnss.h>

/*
 * Compact GNSS fix record retained across LTE/MQTT outages using ADR 0005
 * adaptive stride sampling. Stored in RAM (System ON Idle) and mirrored to
 * internal NVS flash when CONFIG_TRACKER_BACKLOG_PERSIST_NVS=y (System OFF).
 */
struct tracker_location_fix {
	int64_t uptime_ms;
	double latitude;
	double longitude;
	float altitude;
	float accuracy;
	struct nrf_modem_gnss_datetime datetime;
};

/* Initialize backlog (and restore persisted entries from NVS if enabled). */
int tracker_backlog_init(void);

/* Add a GNSS fix to the adaptive-stride backlog. */
void tracker_backlog_add(const struct tracker_location_fix *fix);

/* Number of unsent fixes currently held in the backlog. */
size_t tracker_backlog_count(void);

/* Current adaptive sampling stride (1 = full resolution). */
uint32_t tracker_backlog_stride(void);

/* Read the oldest backlog entry without removing it. */
bool tracker_backlog_peek_oldest(struct tracker_location_fix *out);

/* Remove the oldest backlog entry after QoS 1 PUBACK confirmation. */
void tracker_backlog_remove_oldest(void);

#endif /* TRACKER_BACKLOG_H_ */
