/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 * Copyright (c) 2026 Cellular Asset Tracker Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <stdbool.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <modem/lte_lc.h>
#include <modem/nrf_modem_lib.h>

#include "tracker_modem.h"
#include "tracker_status.h"

LOG_MODULE_REGISTER(tracker_modem, LOG_LEVEL_INF);

static K_SEM_DEFINE(lte_connected, 0, 1);
static atomic_t lte_registered;
static bool modem_initialized;

static const char *network_registration_status(enum lte_lc_nw_reg_status status)
{
	switch (status) {
	case LTE_LC_NW_REG_NOT_REGISTERED:
		return "LTE NOT REGISTERED";
	case LTE_LC_NW_REG_REGISTERED_HOME:
		return "LTE REGISTERED HOME";
	case LTE_LC_NW_REG_SEARCHING:
		return "LTE SEARCHING";
	case LTE_LC_NW_REG_REGISTRATION_DENIED:
		return "LTE REGISTRATION DENIED";
	case LTE_LC_NW_REG_UNKNOWN:
		return "LTE REGISTRATION UNKNOWN";
	case LTE_LC_NW_REG_REGISTERED_ROAMING:
		return "LTE REGISTERED ROAMING";
	case LTE_LC_NW_REG_UICC_FAIL:
		return "LTE UICC FAILURE";
	case LTE_LC_NW_REG_NO_SUITABLE_CELL:
		return "LTE NO SUITABLE CELL";
	default:
		return "LTE REGISTRATION OTHER";
	}
}

static void lte_event_handler(const struct lte_lc_evt *const evt)
{
	switch (evt->type) {
	case LTE_LC_EVT_NW_REG_STATUS:
		tracker_status_set(network_registration_status(evt->nw_reg_status));
		if (evt->nw_reg_status == LTE_LC_NW_REG_REGISTERED_HOME ||
		    evt->nw_reg_status == LTE_LC_NW_REG_REGISTERED_ROAMING) {
			atomic_set(&lte_registered, 1);
			LOG_INF("LTE registered (%s)",
				evt->nw_reg_status == LTE_LC_NW_REG_REGISTERED_HOME ?
				"home network" : "roaming");
			k_sem_give(&lte_connected);
		} else {
			atomic_clear(&lte_registered);
		}
		break;
	case LTE_LC_EVT_RRC_UPDATE:
		LOG_INF("RRC mode: %s", evt->rrc_mode == LTE_LC_RRC_MODE_CONNECTED ?
			"connected" : "idle");
		break;
	case LTE_LC_EVT_CELL_UPDATE:
		LOG_INF("LTE cell update: id=%u, TAC=%u", evt->cell.id, evt->cell.tac);
		break;
	default:
		break;
	}
}

int tracker_modem_init(void)
{
	int err;

	if (modem_initialized) {
		return 0;
	}

	tracker_status_set("MODEM LIBRARY INIT");
	LOG_INF("Initializing nRF modem library...");
	err = nrf_modem_lib_init();
	if (err != 0) {
		LOG_ERR("Failed to initialize nRF modem library: %d", err);
		return err;
	}

	lte_lc_register_handler(lte_event_handler);
	atomic_clear(&lte_registered);

	/* Keep LTE and GNSS deactivated until explicitly needed. */
	(void)lte_lc_func_mode_set(LTE_LC_FUNC_MODE_DEACTIVATE_LTE);
	(void)lte_lc_func_mode_set(LTE_LC_FUNC_MODE_DEACTIVATE_GNSS);

	modem_initialized = true;
	tracker_status_set("MODEM READY");
	return 0;
}

bool tracker_modem_is_initialized(void)
{
	return modem_initialized;
}

int tracker_modem_activate_gnss(void)
{
	int err;

	/* Preserve GPS-first sequencing: LTE must be off before activating GNSS. */
	atomic_clear(&lte_registered);
	err = lte_lc_func_mode_set(LTE_LC_FUNC_MODE_DEACTIVATE_LTE);
	if (err != 0) {
		LOG_ERR("Failed to deactivate LTE before GNSS: %d", err);
		return err;
	}

	tracker_status_set("MODEM GNSS ACTIVATE");
	err = lte_lc_func_mode_set(LTE_LC_FUNC_MODE_ACTIVATE_GNSS);
	if (err != 0) {
		LOG_ERR("Failed to activate GNSS: %d", err);
		return err;
	}

	return 0;
}

int tracker_modem_connect(k_timeout_t timeout)
{
	int err;

	if (atomic_get(&lte_registered)) {
		tracker_status_set("LTE CONNECTION RETAINED");
		return 0;
	}

	tracker_status_set("LTE CONNECTION");
	LOG_INF("Activating LTE for location upload...");
	k_sem_reset(&lte_connected);
	err = lte_lc_func_mode_set(LTE_LC_FUNC_MODE_NORMAL);
	if (err != 0) {
		LOG_ERR("Failed to activate LTE: %d", err);
		return err;
	}

	err = k_sem_take(&lte_connected, timeout);
	if (err != 0) {
		tracker_status_set("LTE CONNECTION TIMEOUT");
		LOG_ERR("LTE registration timed out");
		return -ETIMEDOUT;
	}

	return 0;
}

void tracker_modem_ensure_radios_off(void)
{
	if (!modem_initialized) {
		return;
	}

	atomic_clear(&lte_registered);
	(void)lte_lc_func_mode_set(LTE_LC_FUNC_MODE_DEACTIVATE_GNSS);
	(void)lte_lc_func_mode_set(LTE_LC_FUNC_MODE_DEACTIVATE_LTE);
}

void tracker_modem_shutdown(void)
{
	int err;

	if (!modem_initialized) {
		return;
	}

	err = lte_lc_power_off();
	if (err != 0) {
		LOG_WRN("lte_lc_power_off failed: %d", err);
	}

	atomic_clear(&lte_registered);
	modem_initialized = false;

	err = nrf_modem_lib_shutdown();
	if (err != 0) {
		LOG_WRN("nrf_modem_lib_shutdown failed: %d", err);
	} else {
		tracker_status_set("MODEM SHUTDOWN");
		LOG_INF("Modem cleanly powered off and shut down");
	}
}
