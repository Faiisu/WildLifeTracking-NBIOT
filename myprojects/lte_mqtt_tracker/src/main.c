/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <stdbool.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "tracker_cell.h"
#include "tracker_modem.h"
#include "tracker_mqtt.h"
#include "tracker_power.h"
#include "tracker_status.h"
#include "tracker_ui.h"

LOG_MODULE_REGISTER(lte_mqtt_tracker, LOG_LEVEL_INF);

enum tracker_state {
	TRACKER_STATE_CONNECT_LTE,
	TRACKER_STATE_MEASURE_CELLS,
	TRACKER_STATE_CONNECT_MQTT,
	TRACKER_STATE_PUBLISH_REPORT,
	TRACKER_STATE_DISCONNECT_MQTT,
	TRACKER_STATE_SYSTEM_OFF,
};

int main(void)
{
	enum tracker_state state = TRACKER_STATE_CONNECT_LTE;
	struct tracker_cell_report report = {0};
	bool modem_ready = false;
	bool mqtt_ready = false;
	int lte_attempts = 0;
	int err;

	/*
	 * Handle intermediate multi-hop LIS2DH12 timer wakes before initializing
	 * LEDs, modem, or MQTT so intermediate hops stay brief and radio-free.
	 */
	tracker_power_boot_or_continue_sleep();

	tracker_status_set("SYSTEM INIT");
	err = tracker_ui_init();
	if (err != 0) {
		LOG_WRN("Tracker UI initialization failed: %d", err);
	}

	LOG_INF("===============================================");
	LOG_INF("LTE Cell MQTT Asset Tracker (System OFF Mode)");
	LOG_INF("Version: %d.%d.%d | Interval: %d s",
		CONFIG_TRACKER_VERSION_MAJOR,
		CONFIG_TRACKER_VERSION_MINOR,
		CONFIG_TRACKER_VERSION_PATCH,
		CONFIG_TRACKER_PERIODIC_INTERVAL);
	LOG_INF("===============================================");

	/* The modem must be initialized before MQTT, AT, or LTE APIs. */
	err = tracker_modem_init();
	if (err != 0) {
		tracker_status_set("SYSTEM ERROR");
		LOG_ERR("Modem initialization failed: %d; entering System OFF", err);
		state = TRACKER_STATE_SYSTEM_OFF;
	} else {
		modem_ready = true;
		err = tracker_mqtt_init();
		if (err != 0) {
			LOG_WRN("MQTT init failed (%d); upload will be skipped", err);
			mqtt_ready = false;
		} else {
			mqtt_ready = true;
		}
	}

	while (true) {
		switch (state) {
		case TRACKER_STATE_CONNECT_LTE:
			tracker_ui_set_state(TRACKER_UI_LTE);
			err = tracker_modem_connect(K_SECONDS(CONFIG_TRACKER_LTE_CONNECT_TIMEOUT));
			if (err == 0) {
				lte_attempts = 0;
				state = TRACKER_STATE_MEASURE_CELLS;
				break;
			}

			lte_attempts++;
			LOG_ERR("LTE connect failed: %d (attempt %d of %d)", err, lte_attempts,
				CONFIG_TRACKER_LTE_CONNECT_MAX_ATTEMPTS);
			if (lte_attempts < CONFIG_TRACKER_LTE_CONNECT_MAX_ATTEMPTS) {
				k_sleep(K_SECONDS(2));
				break;
			}

			LOG_WRN("No LTE network after %d attempt(s); entering System OFF",
				CONFIG_TRACKER_LTE_CONNECT_MAX_ATTEMPTS);
			state = TRACKER_STATE_SYSTEM_OFF;
			break;

		case TRACKER_STATE_MEASURE_CELLS:
			tracker_ui_set_state(TRACKER_UI_CELL_SCAN);
			err = tracker_modem_measure_cells(
				&report, K_SECONDS(CONFIG_TRACKER_CELL_MEAS_TIMEOUT));
			if (err == 0) {
				state = TRACKER_STATE_CONNECT_MQTT;
			} else {
				LOG_WRN("Cell measurement failed (%d); entering System OFF", err);
				state = TRACKER_STATE_SYSTEM_OFF;
			}
			break;

		case TRACKER_STATE_CONNECT_MQTT:
			if (!mqtt_ready) {
				LOG_WRN("MQTT not initialized (check CA cert/credentials)");
				state = TRACKER_STATE_SYSTEM_OFF;
				break;
			}

			tracker_ui_set_state(TRACKER_UI_MQTT);
			err = tracker_mqtt_connect(K_SECONDS(15));
			state = (err == 0) ? TRACKER_STATE_PUBLISH_REPORT :
				TRACKER_STATE_DISCONNECT_MQTT;
			break;

		case TRACKER_STATE_PUBLISH_REPORT:
			err = tracker_mqtt_publish_cell_report(&report, K_SECONDS(15));
			if (err != 0) {
				LOG_ERR("Cell report delivery failed: %d", err);
			}
			state = TRACKER_STATE_DISCONNECT_MQTT;
			break;

		case TRACKER_STATE_DISCONNECT_MQTT:
			err = tracker_mqtt_disconnect(K_SECONDS(10));
			if (err != 0) {
				LOG_WRN("MQTT disconnect did not complete cleanly: %d", err);
			}
			state = TRACKER_STATE_SYSTEM_OFF;
			break;

		case TRACKER_STATE_SYSTEM_OFF:
			tracker_status_set("SYSTEM OFF");
			tracker_ui_set_state(TRACKER_UI_IDLE);
			if (modem_ready) {
				tracker_modem_shutdown();
				modem_ready = false;
			}

			err = tracker_power_enter_system_off(CONFIG_TRACKER_PERIODIC_INTERVAL);
			if (err != 0) {
				LOG_ERR("System OFF aborted (%d)", err);
				return 0;
			}
			break;
		}
	}

	return 0;
}
