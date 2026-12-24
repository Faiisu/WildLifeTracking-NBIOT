/*
 * Copyright (c) 2026 Cellular Asset Tracker Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * Activity-split tracker (ADR 0010, ADR 0011):
 *   - Moving (AWAKE): GNSS fixes only, stored in the ADR 0005 backlog. LTE off.
 *   - Still (ROOST):  a GNSS fix on landing and then periodically, with an LTE
 *     cell report as the fallback position, and the stored track sent over LTE.
 *   - The LIS2DH12 classifier (ROOST -> CANDIDATE -> AWAKE) picks the radio, and
 *     a landing during a GNSS search ends that search.
 * The MODE button runs one GNSS fix and one LTE cycle in any state.
 */

#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/reboot.h>

#include "tracker_accel.h"
#include "tracker_backlog.h"
#include "tracker_gnss.h"
#include "tracker_modem.h"
#include "tracker_mqtt.h"
#include "tracker_sleep.h"
#include "tracker_status.h"
#include "tracker_ui.h"

LOG_MODULE_REGISTER(gps_accel_tracker, LOG_LEVEL_INF);

enum activity_state {
	ACTIVITY_ROOST,
	ACTIVITY_CANDIDATE,
	ACTIVITY_AWAKE,
};

/* next_lte_ms value meaning that no LTE cycle is scheduled. */
#define LTE_NOT_SCHEDULED INT64_MAX

#define ACCEL_INIT_ATTEMPTS 3
/* Consecutive failed windows before leaving CANDIDATE or AWAKE. */
#define ACCEL_MAX_READ_ERRORS 10

static bool mqtt_ready;
static int64_t last_lte_ms = INT64_MIN / 2;
static int64_t next_lte_ms = LTE_NOT_SCHEDULED;
/* Set for each new stop (and at boot) until its first GNSS attempt. */
static bool still_gnss_pending = true;
static int64_t last_still_gnss_ms;

static struct {
	enum tracker_window_class cls;
	uint32_t active_run;
	uint32_t still_run;
} activity;

static void location_fix_from_pvt(struct tracker_location_fix *fix,
				  const struct nrf_modem_gnss_pvt_data_frame *pvt)
{
	fix->uptime_ms = k_uptime_get();
	fix->latitude = pvt->latitude;
	fix->longitude = pvt->longitude;
	fix->altitude = pvt->altitude;
	fix->accuracy = pvt->accuracy;
	fix->datetime = pvt->datetime;
}

static bool ensure_radio_initialized(void)
{
	int err;

	if (tracker_modem_is_initialized()) {
		return true;
	}

	err = tracker_modem_init();
	if (err != 0) {
		LOG_ERR("Modem init failed (%d); skipping radio cycle", err);
		return false;
	}

	err = tracker_mqtt_init();
	if (err != 0) {
		LOG_WRN("MQTT init failed (%d); fixes will remain in backlog", err);
		mqtt_ready = false;
	} else {
		mqtt_ready = true;
	}

	return true;
}

static void activity_reset(void)
{
	activity.cls = TRACKER_WINDOW_STILL;
	activity.active_run = 0;
	activity.still_run = 0;
}

/* Sample one window and update the run counters. */
static int activity_sample(bool (*cancel_fn)(void))
{
	int64_t mean_mg = 0;
	int64_t var_mg2 = 0;
	int err;

	err = tracker_accel_sample_and_classify(activity.cls, cancel_fn, &activity.cls,
						&mean_mg, &var_mg2);
	if (err != 0) {
		return err;
	}

	LOG_INF("window mean=%d mg var=%d mg^2 -> %s", (int)mean_mg, (int)var_mg2,
		activity.cls == TRACKER_WINDOW_ACTIVE ? "ACTIVE" : "STILL");

	if (activity.cls == TRACKER_WINDOW_ACTIVE) {
		activity.active_run++;
		activity.still_run = 0;
	} else {
		activity.still_run++;
		activity.active_run = 0;
	}

	return 0;
}

static bool activity_is_still(void)
{
	return activity.still_run >= CONFIG_TRACKER_ACCEL_SLEEP_CONFIRM_WINDOWS;
}

/* GNSS wait hook: keep classifying during the search and stop it on landing. */
static bool landed_during_gnss(void)
{
	if (activity_sample(NULL) != 0) {
		/* Cannot classify: keep searching until the GNSS timeout. */
		k_sleep(K_SECONDS(1));
		return false;
	}

	return activity_is_still();
}

/* GNSS wait hook while still: stop the search on a confirmed takeoff. */
static bool took_off_during_gnss(void)
{
	if (activity_sample(NULL) != 0) {
		k_sleep(K_SECONDS(1));
		return false;
	}

	return activity.active_run >= CONFIG_TRACKER_ACCEL_WAKE_CONFIRM_WINDOWS;
}

static bool still_gnss_due(void)
{
	return still_gnss_pending ||
	       (CONFIG_TRACKER_STILL_GNSS_INTERVAL_S > 0 &&
		(k_uptime_get() - last_still_gnss_ms) >=
		(int64_t)CONFIG_TRACKER_STILL_GNSS_INTERVAL_S * 1000LL);
}

/* Take one GNSS fix with LTE off and store it in the backlog. */
static int run_gnss_cycle(const char *reason, int timeout_s, bool (*should_abort)(void))
{
	struct nrf_modem_gnss_pvt_data_frame pvt = { 0 };
	struct tracker_location_fix fix;
	int err;

	LOG_INF("=== GNSS cycle (trigger: %s, backlog: %zu) ===",
		reason, tracker_backlog_count());

	if (!ensure_radio_initialized()) {
		return -ENODEV;
	}

	tracker_ui_set_state(TRACKER_UI_GNSS);
	err = tracker_modem_activate_gnss();
	if (err == 0) {
		err = tracker_gnss_start(timeout_s);
		if (err == 0) {
			err = tracker_gnss_wait_for_fix(&pvt, timeout_s, should_abort);
		}
		tracker_gnss_stop();
	}

	if (err == 0) {
		location_fix_from_pvt(&fix, &pvt);
		tracker_backlog_add(&fix);
		LOG_INF("Fix stored (%zu in backlog, stride %u)",
			tracker_backlog_count(), tracker_backlog_stride());
	} else if (err == -ECANCELED) {
		LOG_INF("GNSS search stopped: activity changed");
	} else {
		LOG_WRN("GNSS fix failed: %d", err);
	}

	tracker_ui_set_state(TRACKER_UI_IDLE);
	return err;
}

static int lte_connect_with_retries(void)
{
	int err = -ETIMEDOUT;

	for (int attempt = 1; attempt <= CONFIG_TRACKER_LTE_CONNECT_MAX_ATTEMPTS; attempt++) {
		err = tracker_modem_connect(K_SECONDS(CONFIG_TRACKER_LTE_CONNECT_TIMEOUT));
		if (err == 0) {
			break;
		}
		LOG_ERR("LTE connect failed: %d (attempt %d/%d)",
			err, attempt, CONFIG_TRACKER_LTE_CONNECT_MAX_ATTEMPTS);
		if (attempt < CONFIG_TRACKER_LTE_CONNECT_MAX_ATTEMPTS) {
			k_sleep(K_SECONDS(2));
		}
	}

	return err;
}

/* Publish stored fixes oldest first, evicting each only after its PUBACK. */
static int drain_backlog(void)
{
	struct tracker_location_fix fix;
	size_t delivered = 0;
	int err = 0;

	while (tracker_backlog_peek_oldest(&fix)) {
		err = tracker_mqtt_publish_location(&fix, K_SECONDS(15));
		if (err != 0) {
			LOG_ERR("Location publish failed: %d", err);
			break;
		}
		tracker_backlog_remove_oldest();
		delivered++;
	}

	LOG_INF("Delivered %zu GNSS fix(es), %zu remaining",
		delivered, tracker_backlog_count());
	return err;
}

/*
 * Send the stored GNSS track over LTE, with a cell report unless this cycle
 * already has a new GNSS fix. GNSS stays off.
 */
static void run_lte_cycle(const char *reason, bool have_new_fix)
{
	struct tracker_cell_report report;
	bool have_report = false;
	int err;

	LOG_INF("=== LTE cycle (trigger: %s, backlog: %zu) ===",
		reason, tracker_backlog_count());

	if (!ensure_radio_initialized()) {
		goto out;
	}
	if (!mqtt_ready) {
		LOG_WRN("MQTT not initialized (check CA cert/credentials); LTE cycle skipped");
		goto out;
	}

	tracker_ui_set_state(TRACKER_UI_LTE);
	err = lte_connect_with_retries();
	if (err != 0) {
		LOG_WRN("No LTE network; %zu fix(es) retained", tracker_backlog_count());
		goto out;
	}

	if (!have_new_fix) {
		err = tracker_modem_measure_cells(&report,
						  K_SECONDS(CONFIG_TRACKER_CELL_MEAS_TIMEOUT));
		have_report = (err == 0);
		if (!have_report) {
			LOG_WRN("Cell measurement failed (%d); sending the backlog only", err);
			if (tracker_backlog_count() == 0U) {
				goto out;
			}
		}
	}

	err = tracker_mqtt_connect(K_SECONDS(15));
	if (err == 0 && have_report) {
		err = tracker_mqtt_publish_cell_report(&report, K_SECONDS(15));
		if (err != 0) {
			LOG_ERR("Cell report publish failed: %d", err);
		}
	}
	if (err == 0) {
		(void)drain_backlog();
	}
	(void)tracker_mqtt_disconnect(K_SECONDS(10));

out:
	tracker_modem_ensure_radios_off();
	tracker_ui_set_state(TRACKER_UI_IDLE);

	/* Schedule the next report for as long as the tracker stays still. */
	last_lte_ms = k_uptime_get();
	next_lte_ms = LTE_NOT_SCHEDULED;
#if defined(CONFIG_TRACKER_SLEEP_SYSTEM_ON_IDLE)
	if (CONFIG_TRACKER_STILL_LTE_INTERVAL_S > 0) {
		next_lte_ms = last_lte_ms +
			(int64_t)CONFIG_TRACKER_STILL_LTE_INTERVAL_S * 1000LL;
	}
#endif
}

/* Report a confirmed stop, delayed when the previous LTE cycle was recent. */
static void schedule_stop_report(void)
{
	still_gnss_pending = true;
	next_lte_ms = k_uptime_get();
#if defined(CONFIG_TRACKER_SLEEP_SYSTEM_ON_IDLE)
	next_lte_ms = MAX(next_lte_ms, last_lte_ms +
			  (int64_t)CONFIG_TRACKER_LTE_MIN_INTERVAL_S * 1000LL);
#endif
}

static k_timeout_t time_until_next_lte(void)
{
	if (next_lte_ms == LTE_NOT_SCHEDULED) {
		return K_FOREVER;
	}

	return K_MSEC(MAX(next_lte_ms - k_uptime_get(), 0));
}

static void run_button_cycle(void)
{
	(void)run_gnss_cycle("mode-button", CONFIG_TRACKER_GNSS_TIMEOUT_SECONDS, NULL);
	run_lte_cycle("mode-button", false);
}

/* Without the accelerometer the tracker cannot wake; try again from a cold boot. */
static FUNC_NORETURN void wait_and_reboot(void)
{
	tracker_status_set("SYSTEM ERROR");
	tracker_ui_set_state(TRACKER_UI_IDLE);
	LOG_ERR("Accelerometer unavailable; rebooting in %d s",
		CONFIG_TRACKER_RECOVERY_REBOOT_DELAY_S);
	k_sleep(K_SECONDS(CONFIG_TRACKER_RECOVERY_REBOOT_DELAY_S));
	sys_reboot(SYS_REBOOT_COLD);
	CODE_UNREACHABLE;
}

int main(void)
{
	enum activity_state state = ACTIVITY_ROOST;
	bool woke_motion = false;
	bool woke_button = false;
	int64_t last_wake_fix_ms = INT64_MIN / 2;
	int64_t last_moving_fix_ms = INT64_MIN / 2;
	int accel_errors = 0;
	int err;

	tracker_sleep_boot_init(&woke_motion, &woke_button);

	tracker_status_set("SYSTEM INIT");
	err = tracker_ui_init();
	if (err != 0) {
		LOG_WRN("Tracker UI init failed: %d", err);
	}
	tracker_ui_set_state(TRACKER_UI_RUN);

	LOG_INF("=======================================================");
	LOG_INF("GNSS-while-moving, LTE-while-still Tracker v%d.%d.%d",
		CONFIG_TRACKER_VERSION_MAJOR,
		CONFIG_TRACKER_VERSION_MINOR,
		CONFIG_TRACKER_VERSION_PATCH);
	LOG_INF("Sleep backend: %s | Backlog: %s (cap %d)",
		IS_ENABLED(CONFIG_TRACKER_SLEEP_SYSTEM_OFF) ?
		"System OFF (sys_poweroff)" : "System ON Idle",
		IS_ENABLED(CONFIG_TRACKER_BACKLOG_PERSIST_NVS) ? "NVS flash" : "RAM",
		CONFIG_TRACKER_BACKLOG_CAPACITY);
	LOG_INF("=======================================================");

	err = tracker_backlog_init();
	if (err != 0) {
		LOG_WRN("Backlog init returned %d; continuing with empty RAM backlog", err);
	}

	for (int attempt = 1; attempt <= ACCEL_INIT_ATTEMPTS; attempt++) {
		err = tracker_accel_init(tracker_sleep_notify_motion);
		if (err == 0) {
			break;
		}
		LOG_ERR("LIS2DH12 init failed: %d (attempt %d of %d)", err, attempt,
			ACCEL_INIT_ATTEMPTS);
		k_sleep(K_MSEC(100));
	}
	if (err != 0) {
		wait_and_reboot();
	}

	activity_reset();
	if (woke_button) {
		run_button_cycle();
	} else if (woke_motion) {
		LOG_INF("[STATE] CANDIDATE (woken from System OFF by motion; classifying windows)");
		state = ACTIVITY_CANDIDATE;
	} else {
		/*
		 * Cold boot: go to sleep with the radios off. System ON Idle
		 * sends its first report one still interval later; System OFF
		 * stays silent until motion or MODE.
		 */
#if defined(CONFIG_TRACKER_SLEEP_SYSTEM_ON_IDLE)
		if (CONFIG_TRACKER_STILL_LTE_INTERVAL_S > 0) {
			next_lte_ms = k_uptime_get() +
				(int64_t)CONFIG_TRACKER_STILL_LTE_INTERVAL_S * 1000LL;
		}
#endif
	}

	while (true) {
		if (state == ACTIVITY_ROOST) {
			if (next_lte_ms <= k_uptime_get()) {
				bool have_new_fix = false;

				if (still_gnss_due()) {
					activity_reset();
					err = run_gnss_cycle("still",
							     CONFIG_TRACKER_STILL_GNSS_TIMEOUT_SECONDS,
							     took_off_during_gnss);
					if (err == -ECANCELED) {
						next_lte_ms = LTE_NOT_SCHEDULED;
						state = ACTIVITY_AWAKE;
						LOG_INF("[STATE] AWAKE (took off during GNSS)");
						continue;
					}
					still_gnss_pending = false;
					last_still_gnss_ms = k_uptime_get();
					have_new_fix = (err == 0);
				}
				run_lte_cycle("still", have_new_fix);
			}

			tracker_ui_set_state(TRACKER_UI_IDLE);
			woke_motion = false;
			woke_button = false;
			err = tracker_sleep_roost_wait(time_until_next_lte(),
						       &woke_motion, &woke_button);
			if (err == -EAGAIN) {
				/* The LTE report is due; handled at the top of the loop. */
				continue;
			}
			if (err != 0) {
				if (IS_ENABLED(CONFIG_TRACKER_SLEEP_SYSTEM_OFF)) {
					/* The modem is off and the backlog is in NVS. */
					wait_and_reboot();
				}
				LOG_ERR("ROOST sleep failed (%d); retrying in 5 s", err);
				k_sleep(K_SECONDS(5));
				continue;
			}

			if (woke_button) {
				run_button_cycle();
				continue;
			}

			if (woke_motion) {
				tracker_ui_set_state(TRACKER_UI_RUN);
				activity_reset();
				state = ACTIVITY_CANDIDATE;
				LOG_INF("[STATE] CANDIDATE (motion interrupt; classifying windows)");
			}
			continue;
		}

		/* CANDIDATE and AWAKE both classify |a| variance windows. */
		tracker_ui_set_state(TRACKER_UI_AWAKE);
		err = activity_sample(tracker_sleep_take_button_press);
		if (err == -ECANCELED) {
			run_button_cycle();
			last_moving_fix_ms = k_uptime_get();
			continue;
		}
		if (err != 0) {
			if (++accel_errors >= ACCEL_MAX_READ_ERRORS) {
				LOG_ERR("[STATE] ROOST (accelerometer unreadable: %d)", err);
				accel_errors = 0;
				if (state == ACTIVITY_AWAKE) {
					schedule_stop_report();
				}
				state = ACTIVITY_ROOST;
				continue;
			}
			k_sleep(K_SECONDS(1));
			continue;
		}
		accel_errors = 0;

		if (state == ACTIVITY_CANDIDATE) {
			if (activity.cls == TRACKER_WINDOW_STILL) {
				/* Keep next_lte_ms: a false wake must not delay the report. */
				LOG_INF("[STATE] ROOST (false wake: no sustained activity)");
				state = ACTIVITY_ROOST;
			} else if (activity.active_run >= CONFIG_TRACKER_ACCEL_WAKE_CONFIRM_WINDOWS) {
				int64_t now_ms = k_uptime_get();

				state = ACTIVITY_AWAKE;
				LOG_INF("[STATE] AWAKE (movement confirmed; GNSS only)");

				if ((now_ms - last_wake_fix_ms) >=
				    (int64_t)CONFIG_TRACKER_ACCEL_MIN_WAKE_INTERVAL_S * 1000LL) {
					last_wake_fix_ms = now_ms;
					(void)run_gnss_cycle("motion-wake",
							     CONFIG_TRACKER_GNSS_TIMEOUT_SECONDS,
							     landed_during_gnss);
					last_moving_fix_ms = k_uptime_get();
				} else {
					LOG_INF("Motion-wake fix suppressed (min interval %d s)",
						CONFIG_TRACKER_ACCEL_MIN_WAKE_INTERVAL_S);
				}
			}
		} else if (!activity_is_still() && CONFIG_TRACKER_MOVING_FIX_INTERVAL_S > 0 &&
			   (k_uptime_get() - last_moving_fix_ms) >=
			   (int64_t)CONFIG_TRACKER_MOVING_FIX_INTERVAL_S * 1000LL) {
			(void)run_gnss_cycle("moving-periodic",
					     CONFIG_TRACKER_GNSS_TIMEOUT_SECONDS,
					     landed_during_gnss);
			last_moving_fix_ms = k_uptime_get();
		}

		if (state == ACTIVITY_AWAKE && activity_is_still()) {
			LOG_INF("[STATE] ROOST (still confirmed; switching to LTE)");
			state = ACTIVITY_ROOST;
			schedule_stop_report();
		}
	}

	return 0;
}
