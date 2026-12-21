/*
 * Copyright (c) 2026 Cellular Asset Tracker Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * Merged GPS + Accelerometer + Adaptive-Stride Backlog Tracker:
 *   1. LIS2DH12 activity wake policy (ROOST -> CANDIDATE -> AWAKE), triggering
 *      a GPS-first fix on confirmed movement AND on confirmed stop/still.
 *   2. GPS-first GNSS PVT fix -> LTE -> MQTTS (unified JSON, QoS 1 PUBACK).
 *   3. ADR 0005 adaptive-stride backlog retaining unsent fixes when LTE or
 *      MQTT is unavailable (RAM in System ON Idle; NVS flash in System OFF).
 *   4. Selectable sleep backend compiled separately:
 *        - tracker_sleep_idle.c   (CONFIG_TRACKER_SLEEP_SYSTEM_ON_IDLE=y)
 *        - tracker_sleep_sysoff.c (CONFIG_TRACKER_SLEEP_SYSTEM_OFF=y)
 */

#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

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

static bool mqtt_ready;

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

/*
 * GPS-first cycle with ADR 0005 outage backlog:
 *   1. Acquire a single GNSS fix while LTE is deactivated.
 *   2. Immediately store the fix in the adaptive-stride backlog.
 *   3. Stop and deactivate GNSS, then connect LTE (bounded attempts).
 *   4. If LTE + MQTT succeed, drain the backlog (evicting only on QoS 1 PUBACK).
 *   5. Always deactivate radios before returning to the activity loop.
 */
static void run_gps_and_upload_cycle(const char *trigger_reason)
{
	struct nrf_modem_gnss_pvt_data_frame pvt;
	struct tracker_location_fix fix;
	int err;

	LOG_INF("=== GPS + LTE/MQTT cycle (trigger: %s, backlog: %zu) ===",
		trigger_reason, tracker_backlog_count());

	if (!ensure_radio_initialized()) {
		return;
	}

	/* Step 1: GPS-first GNSS fix (LTE off). */
	tracker_ui_set_state(TRACKER_UI_GNSS);
	err = tracker_modem_activate_gnss();
	if (err == 0) {
		err = tracker_gnss_start();
		if (err == 0) {
			err = tracker_gnss_wait_for_fix(&pvt);
		}
		/* Always stop and deactivate GNSS before activating LTE. */
		tracker_gnss_stop();
	}

	if (err == 0) {
		location_fix_from_pvt(&fix, &pvt);
		tracker_backlog_add(&fix);
	} else {
		LOG_WRN("GNSS fix failed (%d); %zu buffered fix(es) pending",
			err, tracker_backlog_count());
	}

	/* Step 2: Upload current + any previously buffered fixes if backlog is non-empty. */
	if (tracker_backlog_count() == 0U) {
		tracker_modem_ensure_radios_off();
		tracker_ui_set_state(TRACKER_UI_IDLE);
		return;
	}

	tracker_ui_set_state(TRACKER_UI_LTE);
	err = -ETIMEDOUT;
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

	if (err != 0) {
		LOG_WRN("No LTE network; %zu fix(es) retained in adaptive-stride backlog (stride %u)",
			tracker_backlog_count(), tracker_backlog_stride());
		tracker_modem_ensure_radios_off();
		tracker_ui_set_state(TRACKER_UI_IDLE);
		return;
	}

	if (!mqtt_ready) {
		LOG_WRN("MQTT not initialized (check CA cert/credentials); %zu fix(es) retained",
			tracker_backlog_count());
		tracker_modem_ensure_radios_off();
		tracker_ui_set_state(TRACKER_UI_IDLE);
		return;
	}

	tracker_ui_set_state(TRACKER_UI_MQTT);
	err = tracker_mqtt_connect(K_SECONDS(15));
	if (err == 0) {
		size_t delivered = 0;

		while (tracker_backlog_peek_oldest(&fix)) {
			err = tracker_mqtt_publish_location(&fix, K_SECONDS(15));
			if (err != 0) {
				LOG_ERR("Location publish failed (%d); %zu fix(es) remain in backlog",
					err, tracker_backlog_count());
				break;
			}
			/* Evict only after QoS 1 PUBACK confirmation. */
			tracker_backlog_remove_oldest();
			delivered++;
		}
		if (delivered > 0U) {
			LOG_INF("Delivered %zu GPS fix(es) (%zu remaining in backlog)",
				delivered, tracker_backlog_count());
		}
	}

	(void)tracker_mqtt_disconnect(K_SECONDS(10));
	tracker_modem_ensure_radios_off();
	tracker_ui_set_state(TRACKER_UI_IDLE);
}

int main(void)
{
	enum activity_state state = ACTIVITY_ROOST;
	enum tracker_window_class cls = TRACKER_WINDOW_STILL;
	bool woke_motion = false;
	bool woke_button = false;
	uint32_t active_run = 0;
	uint32_t still_run = 0;
	int64_t last_wake_fix_ms = INT64_MIN / 2;
	int64_t last_moving_fix_ms = INT64_MIN / 2;
	int64_t roost_since_ms;
	bool immobile_handled = false;
	int err;

	tracker_sleep_boot_init(&woke_motion, &woke_button);

	tracker_status_set("SYSTEM INIT");
	err = tracker_ui_init();
	if (err != 0) {
		LOG_WRN("Tracker UI init failed: %d", err);
	}

	LOG_INF("=======================================================");
	LOG_INF("GPS + Accel + Adaptive-Stride Backlog Tracker v%d.%d.%d",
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

	err = tracker_accel_init(tracker_sleep_notify_motion);
	if (err != 0) {
		tracker_status_set("SYSTEM ERROR");
		LOG_ERR("LIS2DH12 init failed: %d", err);
		return 0;
	}

	if (woke_button) {
		run_gps_and_upload_cycle("mode-button-boot");
		state = ACTIVITY_ROOST;
	} else if (woke_motion) {
		LOG_INF("[STATE] CANDIDATE (woken from System OFF by motion; classifying windows)");
		state = ACTIVITY_CANDIDATE;
	}

	roost_since_ms = k_uptime_get();

	while (true) {
		if (state == ACTIVITY_ROOST) {
			k_timeout_t wait = K_FOREVER;

			tracker_ui_set_state(TRACKER_UI_IDLE);
			if (IS_ENABLED(CONFIG_TRACKER_SLEEP_SYSTEM_ON_IDLE) && !immobile_handled) {
				int64_t deadline = roost_since_ms +
					(int64_t)CONFIG_TRACKER_ACCEL_IMMOBILE_SECONDS * 1000LL;
				int64_t left = deadline - k_uptime_get();

				wait = (left > 0) ? K_MSEC(left) : K_NO_WAIT;
			}

			woke_motion = false;
			woke_button = false;
			err = tracker_sleep_roost_wait(wait, &woke_motion, &woke_button);
			if (err == -EAGAIN) {
				LOG_WRN("[STATE] IMMOBILE: no motion for %d s",
					CONFIG_TRACKER_ACCEL_IMMOBILE_SECONDS);
				immobile_handled = true;
				if (IS_ENABLED(CONFIG_TRACKER_IMMOBILE_FIX_ENABLE)) {
					run_gps_and_upload_cycle("immobile");
				}
				continue;
			}
			if (err != 0) {
				LOG_ERR("ROOST sleep failed (%d); retrying in 5 s", err);
				k_sleep(K_SECONDS(5));
				continue;
			}

			if (woke_button) {
				run_gps_and_upload_cycle("mode-button");
				roost_since_ms = k_uptime_get();
				immobile_handled = false;
				continue;
			}

			if (woke_motion) {
				immobile_handled = false;
				active_run = 0;
				still_run = 0;
				cls = TRACKER_WINDOW_STILL;
				state = ACTIVITY_CANDIDATE;
				LOG_INF("[STATE] CANDIDATE (motion interrupt; classifying windows)");
			}
			continue;
		}

		/* CANDIDATE and AWAKE both classify 2 s |a| variance windows. */
		int64_t mean_mg = 0;
		int64_t var_mg2 = 0;

		err = tracker_accel_sample_and_classify(
			cls, tracker_sleep_take_button_press, &cls, &mean_mg, &var_mg2);
		if (err == -ECANCELED) {
			run_gps_and_upload_cycle("mode-button");
			last_moving_fix_ms = k_uptime_get();
			continue;
		}
		if (err != 0) {
			k_sleep(K_SECONDS(1));
			continue;
		}

		LOG_INF("window mean=%d mg var=%d mg^2 -> %s",
			(int)mean_mg, (int)var_mg2,
			cls == TRACKER_WINDOW_ACTIVE ? "ACTIVE" : "STILL");

		if (cls == TRACKER_WINDOW_ACTIVE) {
			active_run++;
			still_run = 0;
		} else {
			still_run++;
			active_run = 0;
		}

		if (state == ACTIVITY_CANDIDATE) {
			if (cls == TRACKER_WINDOW_STILL) {
				LOG_INF("[STATE] ROOST (false wake: no sustained activity)");
				state = ACTIVITY_ROOST;
				roost_since_ms = k_uptime_get();
			} else if (active_run >= CONFIG_TRACKER_ACCEL_WAKE_CONFIRM_WINDOWS) {
				int64_t now_ms = k_uptime_get();

				state = ACTIVITY_AWAKE;
				still_run = 0;
				LOG_INF("[STATE] AWAKE (movement confirmed)");

				if ((now_ms - last_wake_fix_ms) >=
				    (int64_t)CONFIG_TRACKER_ACCEL_MIN_WAKE_INTERVAL_S * 1000LL) {
					last_wake_fix_ms = now_ms;
					run_gps_and_upload_cycle("motion-wake");
					last_moving_fix_ms = k_uptime_get();
				} else {
					LOG_INF("Motion-wake fix suppressed (min interval %d s)",
						CONFIG_TRACKER_ACCEL_MIN_WAKE_INTERVAL_S);
				}
			}
		} else {
			/* ACTIVITY_AWAKE: trigger fix on confirmed still/stop, or periodically while moving. */
			if (still_run >= CONFIG_TRACKER_ACCEL_SLEEP_CONFIRM_WINDOWS) {
				LOG_INF("[STATE] STILL CONFIRMED -> acquiring resting GPS fix");
				run_gps_and_upload_cycle("still-stop");
				state = ACTIVITY_ROOST;
				roost_since_ms = k_uptime_get();
				immobile_handled = false;
			} else if (CONFIG_TRACKER_MOVING_FIX_INTERVAL_S > 0 &&
				   (k_uptime_get() - last_moving_fix_ms) >=
				   (int64_t)CONFIG_TRACKER_MOVING_FIX_INTERVAL_S * 1000LL) {
				run_gps_and_upload_cycle("moving-periodic");
				last_moving_fix_ms = k_uptime_get();
			}
		}
	}

	return 0;
}
