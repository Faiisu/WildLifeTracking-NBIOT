/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 * Copyright (c) 2026 Cellular Asset Tracker Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <modem/lte_lc.h>
#include <nrf_errno.h>
#include <nrf_modem_gnss.h>

#include "tracker_gnss.h"
#include "tracker_status.h"

LOG_MODULE_REGISTER(tracker_gnss, LOG_LEVEL_INF);

K_MSGQ_DEFINE(gnss_pvt_queue, sizeof(struct nrf_modem_gnss_pvt_data_frame), 2, 4);
#if defined(CONFIG_TRACKER_GNSS_DIAGNOSTICS)
K_MSGQ_DEFINE(gnss_nmea_queue, sizeof(struct nrf_modem_gnss_nmea_data_frame), 20, 4);

static void print_gnss_status(const struct nrf_modem_gnss_pvt_data_frame *pvt)
{
	uint8_t tracked = 0;
	uint8_t in_fix = 0;
	struct nrf_modem_gnss_nmea_data_frame nmea;

	for (int i = 0; i < NRF_MODEM_GNSS_MAX_SATELLITES; i++) {
		if (pvt->sv[i].sv == 0) {
			continue;
		}
		tracked++;
		if ((pvt->sv[i].flags & NRF_MODEM_GNSS_SV_FLAG_USED_IN_FIX) != 0) {
			in_fix++;
		}
	}

	LOG_INF("GNSS search: tracking=%u using=%u flags=0x%02x", tracked, in_fix, pvt->flags);
	while (k_msgq_get(&gnss_nmea_queue, &nmea, K_NO_WAIT) == 0) {
		LOG_RAW("%s", nmea.nmea_str);
	}
}
#endif

static void gnss_event_handler(int event)
{
	struct nrf_modem_gnss_pvt_data_frame pvt;
	int err;

	switch (event) {
	case NRF_MODEM_GNSS_EVT_PVT:
		err = nrf_modem_gnss_read(&pvt, sizeof(pvt), NRF_MODEM_GNSS_DATA_PVT);
		if (err != 0) {
			LOG_ERR("Failed to read GNSS PVT data: %d", err);
			break;
		}
		/*
		 * Drop the oldest frame when full: the waiting thread may be busy
		 * in should_abort(), and the newest frame can hold the only fix.
		 */
		while (k_msgq_put(&gnss_pvt_queue, &pvt, K_NO_WAIT) != 0) {
			struct nrf_modem_gnss_pvt_data_frame oldest;

			(void)k_msgq_get(&gnss_pvt_queue, &oldest, K_NO_WAIT);
		}
		break;

	case NRF_MODEM_GNSS_EVT_FIX:
		tracker_status_set("GNSS FIX EVENT");
		break;

#if defined(CONFIG_TRACKER_GNSS_DIAGNOSTICS)
	case NRF_MODEM_GNSS_EVT_NMEA: {
		struct nrf_modem_gnss_nmea_data_frame nmea;

		err = nrf_modem_gnss_read(&nmea, sizeof(nmea), NRF_MODEM_GNSS_DATA_NMEA);
		if (err == 0) {
			(void)k_msgq_put(&gnss_nmea_queue, &nmea, K_NO_WAIT);
		}
		break;
	}
#endif

	case NRF_MODEM_GNSS_EVT_BLOCKED:
		tracker_status_set("GNSS BLOCKED");
		LOG_WRN("GNSS blocked by LTE activity");
		break;
	case NRF_MODEM_GNSS_EVT_UNBLOCKED:
		tracker_status_set("GNSS UNBLOCKED");
		break;
	case NRF_MODEM_GNSS_EVT_SLEEP_AFTER_TIMEOUT:
		tracker_status_set("GNSS SLEEP AFTER TIMEOUT");
		break;
	default:
		break;
	}
}

int tracker_gnss_start(void)
{
	uint16_t nmea_mask = 0;
	uint8_t use_case = NRF_MODEM_GNSS_USE_CASE_MULTIPLE_HOT_START;
	int err;

	tracker_status_set("GNSS INIT");

#if defined(CONFIG_TRACKER_GNSS_DIAGNOSTICS)
	nmea_mask = NRF_MODEM_GNSS_NMEA_RMC_MASK |
		NRF_MODEM_GNSS_NMEA_GGA_MASK | NRF_MODEM_GNSS_NMEA_GLL_MASK |
		NRF_MODEM_GNSS_NMEA_GSA_MASK | NRF_MODEM_GNSS_NMEA_GSV_MASK;
#endif

#if defined(CONFIG_GNSS_HIGH_ACCURACY_TIMING_SOURCE)
	err = nrf_modem_gnss_timing_source_set(NRF_MODEM_GNSS_TIMING_SOURCE_TCXO);
	if (err != 0) {
		LOG_ERR("Failed to set TCXO timing source: %d", err);
		return err;
	}
#endif

#if defined(CONFIG_GNSS_LOW_ACCURACY)
	use_case |= NRF_MODEM_GNSS_USE_CASE_LOW_ACCURACY;
#endif

	err = nrf_modem_gnss_use_case_set(use_case);
	if (err != 0) {
		LOG_ERR("Failed to set GNSS use case: %d", err);
		return err;
	}

	err = nrf_modem_gnss_event_handler_set(gnss_event_handler);
	if (err != 0) {
		LOG_ERR("Failed to set GNSS event handler: %d", err);
		return err;
	}

	err = nrf_modem_gnss_nmea_mask_set(nmea_mask);
	if (err != 0) {
		LOG_ERR("Failed to configure GNSS NMEA mask: %d", err);
		return err;
	}

	/* Single-fix mode: activity state machine controls when fixes run. */
	err = nrf_modem_gnss_fix_interval_set(0);
	if (err != 0) {
		LOG_ERR("Failed to set GNSS single-fix interval: %d", err);
		return err;
	}

	err = nrf_modem_gnss_fix_retry_set(CONFIG_TRACKER_GNSS_TIMEOUT_SECONDS);
	if (err != 0) {
		LOG_ERR("Failed to set GNSS fix retry timeout: %d", err);
		return err;
	}

	err = nrf_modem_gnss_start();
	if (err != 0) {
		LOG_ERR("Failed to start GNSS: %d", err);
		return err;
	}

	err = nrf_modem_gnss_prio_mode_enable();
	if (err != 0) {
		LOG_ERR("Failed to enable GNSS priority mode: %d", err);
		return err;
	}

	LOG_INF("GNSS started (single-fix timeout: %ds)", CONFIG_TRACKER_GNSS_TIMEOUT_SECONDS);
	return 0;
}

int tracker_gnss_wait_for_fix(struct nrf_modem_gnss_pvt_data_frame *pvt,
			      bool (*should_abort)(void))
{
	k_timepoint_t deadline;
	int err;

	if (pvt == NULL) {
		return -EINVAL;
	}

	tracker_status_set("GNSS FINDING");
	LOG_INF("Waiting for GNSS fix (up to %d s)...", CONFIG_TRACKER_GNSS_TIMEOUT_SECONDS);
	k_msgq_purge(&gnss_pvt_queue);
	deadline = sys_timepoint_calc(K_SECONDS(CONFIG_TRACKER_GNSS_TIMEOUT_SECONDS));

	do {
		err = k_msgq_get(&gnss_pvt_queue, pvt,
				 should_abort != NULL ? K_NO_WAIT :
				 sys_timepoint_timeout(deadline));
		if (err != 0 && !sys_timepoint_expired(deadline)) {
			if (should_abort != NULL && should_abort()) {
				tracker_status_set("GNSS ABORTED");
				return -ECANCELED;
			}
			pvt->flags = 0;
			continue;
		}
		if (err != 0) {
			tracker_status_set("GNSS FIX TIMEOUT");
			LOG_WRN("No valid GNSS fix within %d s",
				CONFIG_TRACKER_GNSS_TIMEOUT_SECONDS);
			return -ETIMEDOUT;
		}
#if defined(CONFIG_TRACKER_GNSS_DIAGNOSTICS)
		print_gnss_status(pvt);
#endif
	} while ((pvt->flags & NRF_MODEM_GNSS_PVT_FLAG_FIX_VALID) == 0);

	tracker_status_set("GNSS FIX ACQUIRED");
	LOG_INF("GNSS fix: lat=%.6f lon=%.6f alt=%.1f m acc=%.1f m",
		pvt->latitude, pvt->longitude, (double)pvt->altitude, (double)pvt->accuracy);
	return 0;
}

void tracker_gnss_stop(void)
{
	int err = nrf_modem_gnss_stop();

	if (err != 0 && err != -NRF_EPERM) {
		LOG_WRN("nrf_modem_gnss_stop returned: %d", err);
	}

	err = lte_lc_func_mode_set(LTE_LC_FUNC_MODE_DEACTIVATE_GNSS);
	if (err != 0) {
		LOG_WRN("Failed to deactivate GNSS: %d", err);
	} else {
		tracker_status_set("GNSS STOPPED");
	}
}
