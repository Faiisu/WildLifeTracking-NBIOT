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
 * Arm LIS2DH12 any-motion interrupt on INT1 (P0.29) with GPIO level sense for
 * nRF9160 System OFF wake-up.
 */
int tracker_accel_prepare_sysoff_wakeup(void);

#endif /* TRACKER_ACCEL_H_ */
