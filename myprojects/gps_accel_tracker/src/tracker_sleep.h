/* SPDX-License-Identifier: Apache-2.0 */

#ifndef TRACKER_SLEEP_H_
#define TRACKER_SLEEP_H_

#include <stdbool.h>
#include <zephyr/kernel.h>

/*
 * Common sleep-backend interface implemented separately by:
 *   - tracker_sleep_idle.c   (CONFIG_TRACKER_SLEEP_SYSTEM_ON_IDLE=y)
 *   - tracker_sleep_sysoff.c (CONFIG_TRACKER_SLEEP_SYSTEM_OFF=y)
 */

/* Boot housekeeping (external flash DPD, reset cause, MODE button init). */
void tracker_sleep_boot_init(bool *woke_from_motion, bool *woke_from_button);

/* Callback passed to tracker_accel_init() for runtime motion interrupts. */
void tracker_sleep_notify_motion(void);

/* Non-blocking check/consume of a pending MODE button press while awake. */
bool tracker_sleep_take_button_press(void);

/*
 * Enter the ROOST sleep state until woken by motion, MODE button, or timeout.
 *   - System ON Idle: deactivates radios, arms LIS2DH12 INT1, blocks on sem.
 *   - System OFF: shuts down modem, arms LIS2DH12 INT1 + MODE, calls sys_poweroff().
 *
 * Returns 0 if woken by motion or button, -EAGAIN when max_wait expires, or a
 * negative errno if sleep setup failed.
 */
int tracker_sleep_roost_wait(k_timeout_t max_wait,
			     bool *woke_from_motion,
			     bool *woke_from_button);

#endif /* TRACKER_SLEEP_H_ */
