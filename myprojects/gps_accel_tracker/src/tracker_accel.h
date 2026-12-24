/* SPDX-License-Identifier: Apache-2.0 */

#ifndef TRACKER_ACCEL_H_
#define TRACKER_ACCEL_H_

#include <stdbool.h>
#include <stdint.h>

enum tracker_window_class {
	TRACKER_WINDOW_STILL,
	TRACKER_WINDOW_ACTIVE,
};

struct tracker_window_stats {
	uint32_t n;
	int64_t sum;
	int64_t sum_sq;
};

typedef void (*tracker_motion_cb_t)(void);

/* Configure LIS2DH12 range, ODR, INT1 high-pass filter, and slope threshold. */
int tracker_accel_init(tracker_motion_cb_t motion_cb);

/* Arm or disarm the LIS2DH12 any-motion interrupt for System ON Idle. */
int tracker_accel_arm_motion(bool arm);

/*
 * Sample one CONFIG_TRACKER_ACCEL_WINDOW_MS window of |a| (mg) and classify
 * with hysteresis into TRACKER_WINDOW_ACTIVE or TRACKER_WINDOW_STILL.
 * Returns 0 on success, -ECANCELED if cancel_fn() returns true mid-window.
 */
int tracker_accel_sample_and_classify(enum tracker_window_class previous,
				      bool (*cancel_fn)(void),
				      enum tracker_window_class *class_out,
				      int64_t *mean_mg_out,
				      int64_t *var_mg2_out);

/*
 * Enable the LIS2DH12 any-motion output on INT1 (P0.29) for nRF9160 System OFF
 * wake-up. The GPIO sense is enabled separately, right before power-off.
 */
int tracker_accel_prepare_sysoff_wakeup(void);

/*
 * Enable GPIO level sense on INT1. Call with interrupts locked, immediately
 * before sys_poweroff(): the sensor driver disables this sense for a moment
 * each time it handles a motion interrupt.
 */
int tracker_accel_enable_sysoff_sense(void);

#endif /* TRACKER_ACCEL_H_ */
