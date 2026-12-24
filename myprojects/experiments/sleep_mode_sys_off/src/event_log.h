/* SPDX-License-Identifier: Apache-2.0 */

#ifndef EVENT_LOG_H_
#define EVENT_LOG_H_

#include <stdint.h>

/*
 * Append-only event log in the nvs_storage flash partition. It survives System
 * OFF and is read back over J-Link with tools/read_event_log.py, so it works in
 * release.conf builds that have no UART. The oldest 4 KB is erased when full.
 */
#define EVENT_LOG_FLASH_ADDRESS 0xd8000
#define EVENT_LOG_FLASH_SIZE    0x10000

enum event_log_type {
	EVENT_LOG_BOOT = 1,
	EVENT_LOG_SLEEP = 2,
};

enum event_log_wake {
	EVENT_LOG_WAKE_OTHER = 0,
	EVENT_LOG_WAKE_POWER_ON = 1,
	EVENT_LOG_WAKE_RESET_PIN = 2,
	EVENT_LOG_WAKE_DEBUGGER = 3,
	EVENT_LOG_WAKE_TIMER = 4,
	EVENT_LOG_WAKE_BUTTON = 5,
	EVENT_LOG_WAKE_SOFTWARE = 6,
};

/* Find the end of the log. Call once per boot, before event_log_add(). */
int event_log_init(void);

/* Write one record: the wake source for BOOT, the timer result for SLEEP. */
int event_log_add(enum event_log_type type, enum event_log_wake wake, int result);

#endif /* EVENT_LOG_H_ */
