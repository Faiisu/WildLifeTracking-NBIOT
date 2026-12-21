/*
 * Copyright (c) 2026 Cellular Asset Tracker Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * LTE-primary, activity-driven tracker (ADR 0008).
 *
 * The LIS2DH12 any-motion interrupt (INT1) is the only motion signal. The CPU
 * stays in System ON idle and wakes on that interrupt or on a timer. LTE cell
 * reports are the primary position source; GNSS is used only to refine a
 * confirmed daytime site and as a fallback without LTE coverage. LTE and GNSS
 * never run at the same time.
 *
 * States:
 *   ROOST   still, no site candidate (boot, or still at night). Heartbeat only.
 *   TRANSIT moving. LTE report on entry and every TRANSIT interval.
 *   LANDED  still after TRANSIT. Landing report sent; waiting for the site
 *           confirmation time.
 *   SITE    still at a confirmed daytime site. Heartbeat only.
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/pm/device.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#include <date_time.h>
#include <modem/lte_lc.h>
#include <modem/nrf_modem_lib.h>
#include <nrf_errno.h>
#include <nrf_modem_gnss.h>

#include "tracker_data.h"
#include "tracker_mqtt.h"

LOG_MODULE_REGISTER(lte_still_tracker, LOG_LEVEL_INF);

#define MS_PER_S            1000LL
#define STILL_MS            (CONFIG_STILL_APP_STILL_SECONDS * MS_PER_S)
#define HOLDOFF_MS          (CONFIG_STILL_APP_MOTION_HOLDOFF_SECONDS * MS_PER_S)
#define TRANSIT_INTERVAL_MS (CONFIG_STILL_APP_TRANSIT_REPORT_INTERVAL_SECONDS * MS_PER_S)
#define SITE_CONFIRM_MS     (CONFIG_STILL_APP_SITE_CONFIRM_SECONDS * MS_PER_S)
#define HEARTBEAT_MS        (CONFIG_STILL_APP_HEARTBEAT_HOURS * 3600LL * MS_PER_S)
#define MIN_REPORT_MS       (CONFIG_STILL_APP_MIN_REPORT_INTERVAL_SECONDS * MS_PER_S)
#define NO_COVERAGE_FIX_MS  (CONFIG_STILL_APP_NO_COVERAGE_FIX_INTERVAL_SECONDS * MS_PER_S)
#define MAX_IDLE_MS         (3600LL * MS_PER_S)
#define NEVER               INT64_MIN

#define MQTT_CONNECT_TIMEOUT    K_SECONDS(15)
#define MQTT_PUBLISH_TIMEOUT    K_SECONDS(15)
#define MQTT_DISCONNECT_TIMEOUT K_SECONDS(10)

/* LIS2DH12 CTRL2 bit 0: high-pass filter enabled for the INT1 comparator. */
#define LIS2DH_CTRL2_HPIS1 BIT(0)

enum track_state {
	STATE_ROOST,
	STATE_TRANSIT,
	STATE_LANDED,
	STATE_SITE,
};

struct report_record {
	bool has_gnss;
	bool has_lte;
	struct tracker_gnss_fix gnss;
	struct tracker_cell_report lte;
};

/* ---- Shared state written by callbacks ------------------------------------ */

static K_SEM_DEFINE(motion_sem, 0, 1);
static K_SEM_DEFINE(lte_connected_sem, 0, 1);
static K_SEM_DEFINE(cell_meas_sem, 0, 1);
static K_SEM_DEFINE(gnss_done_sem, 0, 1);

static atomic_t lte_registered;
static atomic_t meas_active;
static atomic_t gnss_wanted;

static struct tracker_cell_report latest_meas;
static int meas_result;

/* Written in the GNSS event handler before gnss_done_sem is given. */
static struct tracker_gnss_fix gnss_fix_out;
static float gnss_speed_out;
static int gnss_result;

/* ---- Main-thread state ------------------------------------------------------ */

static const struct device *const accel = DEVICE_DT_GET(DT_ALIAS(accel0));

static enum track_state state = STATE_ROOST;
static bool mqtt_ready;

static bool motion_armed;
static int64_t rearm_at_ms;
static int64_t quiet_since_ms;
static int64_t last_irq_ms = NEVER;
static uint32_t motion_windows;

static int64_t site_confirm_at_ms;
static int64_t last_report_ms = NEVER;
static int64_t last_fallback_fix_ms = NEVER;
static bool report_pending;
static const char *report_reason;
static int64_t report_due_ms;

static struct report_record backlog[CONFIG_STILL_APP_BACKLOG_SIZE];
static uint32_t backlog_head;
static uint32_t backlog_count;

#if DT_NODE_HAS_STATUS(DT_ALIAS(led0), okay) && defined(CONFIG_STILL_APP_STATUS_LED)
static const struct gpio_dt_spec status_led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);
static bool status_led_ready;
#endif

/* ---- Helpers ---------------------------------------------------------------- */

static const char *state_name(enum track_state s)
{
	switch (s) {
	case STATE_ROOST:
		return "ROOST";
	case STATE_TRANSIT:
		return "TRANSIT";
	case STATE_LANDED:
		return "LANDED";
	case STATE_SITE:
		return "SITE";
	default:
		return "?";
	}
}

static void enter_state(enum track_state next, const char *why)
{
	if (next == state) {
		return;
	}
	LOG_INF("[STATE] %s -> %s (%s)", state_name(state), state_name(next), why);
	state = next;
}

static void status_led_init(void)
{
#if DT_NODE_HAS_STATUS(DT_ALIAS(led0), okay) && defined(CONFIG_STILL_APP_STATUS_LED)
	if (!gpio_is_ready_dt(&status_led)) {
		LOG_WRN("Status LED GPIO not ready");
		return;
	}
	if (gpio_pin_configure_dt(&status_led, GPIO_OUTPUT_INACTIVE) != 0) {
		LOG_WRN("Failed to configure status LED");
		return;
	}
	status_led_ready = true;
#endif
}

static void status_led_set(bool on)
{
#if DT_NODE_HAS_STATUS(DT_ALIAS(led0), okay) && defined(CONFIG_STILL_APP_STATUS_LED)
	if (status_led_ready) {
		(void)gpio_pin_set_dt(&status_led, on ? 1 : 0);
	}
#else
	ARG_UNUSED(on);
#endif
}

static void suspend_external_flash(void)
{
#if DT_NODE_HAS_STATUS(DT_NODELABEL(w25q32jv), okay) && \
	defined(CONFIG_PM_DEVICE) && defined(CONFIG_SPI_NOR)
	const struct device *flash_dev = DEVICE_DT_GET(DT_NODELABEL(w25q32jv));

	if (!device_is_ready(flash_dev)) {
		LOG_WRN("External flash w25q32jv not ready; skipping suspend");
		return;
	}

	int err = pm_device_action_run(flash_dev, PM_DEVICE_ACTION_SUSPEND);

	if (err != 0 && err != -EALREADY) {
		LOG_WRN("Failed to suspend external flash: %d", err);
	}
#endif
}

/* Unknown time counts as daytime so that no landing is skipped. */
static bool is_daytime(void)
{
	int64_t unix_ms;
	int64_t local_s;
	int hour;

	if (date_time_now(&unix_ms) != 0) {
		return true;
	}

	local_s = unix_ms / MS_PER_S + (int64_t)CONFIG_STILL_APP_UTC_OFFSET_HOURS * 3600;
	hour = (int)((local_s / 3600) % 24);
	if (hour < 0) {
		hour += 24;
	}

	if (CONFIG_STILL_APP_DAY_START_HOUR <= CONFIG_STILL_APP_DAY_END_HOUR) {
		return hour >= CONFIG_STILL_APP_DAY_START_HOUR &&
		       hour < CONFIG_STILL_APP_DAY_END_HOUR;
	}
	return hour >= CONFIG_STILL_APP_DAY_START_HOUR ||
	       hour < CONFIG_STILL_APP_DAY_END_HOUR;
}

/* ---- Backlog (RAM ring, oldest dropped when full) --------------------------- */

static void backlog_push(const struct report_record *rec)
{
	uint32_t tail;

	if (backlog_count == ARRAY_SIZE(backlog)) {
		LOG_WRN("Backlog full; dropping the oldest report");
		backlog_head = (backlog_head + 1) % ARRAY_SIZE(backlog);
		backlog_count--;
	}

	tail = (backlog_head + backlog_count) % ARRAY_SIZE(backlog);
	backlog[tail] = *rec;
	backlog_count++;
	LOG_INF("Report stored in backlog (%u/%u)", backlog_count,
		(uint32_t)ARRAY_SIZE(backlog));
}

static const struct report_record *backlog_peek(void)
{
	return (backlog_count == 0) ? NULL : &backlog[backlog_head];
}

static void backlog_pop(void)
{
	if (backlog_count > 0) {
		backlog_head = (backlog_head + 1) % ARRAY_SIZE(backlog);
		backlog_count--;
	}
}

/* ---- Accelerometer ------------------------------------------------------------ */

static void motion_handler(const struct device *dev, const struct sensor_trigger *trig)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(trig);

	k_sem_give(&motion_sem);
}

static const struct sensor_trigger motion_trig = {
	.type = SENSOR_TRIG_DELTA,
	.chan = SENSOR_CHAN_ACCEL_XYZ,
};

static int accel_configure(void)
{
	struct sensor_value val;
	int err;

	if (!device_is_ready(accel)) {
		LOG_ERR("Accelerometer accel0 is not ready");
		return -ENODEV;
	}

	sensor_g_to_ms2(CONFIG_STILL_APP_RANGE_G, &val);
	err = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_FULL_SCALE, &val);
	if (err != 0) {
		LOG_ERR("Setting range +/-%d g failed: %d", CONFIG_STILL_APP_RANGE_G, err);
		return err;
	}

	val.val1 = CONFIG_STILL_APP_ODR_HZ;
	val.val2 = 0;
	err = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_SAMPLING_FREQUENCY,
			      &val);
	if (err != 0) {
		LOG_ERR("Setting ODR %d Hz failed: %d", CONFIG_STILL_APP_ODR_HZ, err);
		return err;
	}

	/* Without the INT1 high-pass filter, gravity holds the comparator high. */
	val.val1 = LIS2DH_CTRL2_HPIS1;
	val.val2 = 0;
	err = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_CONFIGURATION, &val);
	if (err != 0) {
		LOG_ERR("Enabling INT1 high-pass filter failed: %d", err);
		return err;
	}

	val.val1 = CONFIG_STILL_APP_MOTION_THRESHOLD_MS2;
	val.val2 = 0;
	err = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_SLOPE_TH, &val);
	if (err != 0) {
		LOG_ERR("Setting slope threshold failed: %d", err);
		return err;
	}

	val.val1 = CONFIG_STILL_APP_MOTION_DURATION_SAMPLES;
	val.val2 = 0;
	err = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_SLOPE_DUR, &val);
	if (err != 0) {
		LOG_ERR("Setting slope duration failed: %d", err);
		return err;
	}

	LOG_INF("LIS2DH12: +/-%d g, %d Hz, threshold %d m/s^2, duration %d",
		CONFIG_STILL_APP_RANGE_G, CONFIG_STILL_APP_ODR_HZ,
		CONFIG_STILL_APP_MOTION_THRESHOLD_MS2,
		CONFIG_STILL_APP_MOTION_DURATION_SAMPLES);

	/* Let the high-pass filter settle on gravity before arming. */
	k_msleep(1000);
	return 0;
}

/* Arming also reads INT1_SRC in the driver, which clears a latched interrupt. */
static int motion_arm(bool arm)
{
	int err = sensor_trigger_set(accel, &motion_trig, arm ? motion_handler : NULL);

	if (err != 0) {
		LOG_ERR("%s any-motion trigger failed: %d", arm ? "Arming" : "Disarming", err);
		return err;
	}
	motion_armed = arm;
	return 0;
}

/* ---- LTE --------------------------------------------------------------------- */

static int16_t convert_rsrp_dbm(int16_t rsrp_idx)
{
	if (rsrp_idx == LTE_LC_CELL_RSRP_INVALID) {
		return TRACKER_RSRP_DBM_INVALID;
	}
	return (rsrp_idx < 0) ? (rsrp_idx - 140) : (rsrp_idx - 141);
}

static int16_t convert_rsrq(int16_t rsrq_idx)
{
	if (rsrq_idx == LTE_LC_CELL_RSRQ_INVALID) {
		return TRACKER_RSRQ_INVALID;
	}
	return rsrq_idx;
}

static void handle_neighbor_cell_meas(const struct lte_lc_cells_info *cells)
{
	if (!atomic_cas(&meas_active, 1, 0)) {
		return;
	}

	memset(&latest_meas, 0, sizeof(latest_meas));
	if (cells->current_cell.id == LTE_LC_CELL_EUTRAN_ID_INVALID) {
		meas_result = -ENODATA;
		k_sem_give(&cell_meas_sem);
		return;
	}

	latest_meas.uptime_ms = k_uptime_get();
	latest_meas.meas_time_ms = cells->current_cell.measurement_time;
	latest_meas.mcc = cells->current_cell.mcc;
	latest_meas.mnc = cells->current_cell.mnc;
	latest_meas.tac = cells->current_cell.tac;
	latest_meas.cell_id = cells->current_cell.id;
	latest_meas.earfcn = cells->current_cell.earfcn;
	latest_meas.pci = cells->current_cell.phys_cell_id;
	latest_meas.rsrp_dbm = convert_rsrp_dbm(cells->current_cell.rsrp);
	latest_meas.rsrq = convert_rsrq(cells->current_cell.rsrq);

#if CONFIG_TRACKER_MAX_NEIGHBOR_CELLS > 0
	if (cells->neighbor_cells != NULL && cells->ncells_count > 0) {
		uint8_t copy_count = MIN(cells->ncells_count, CONFIG_TRACKER_MAX_NEIGHBOR_CELLS);

		latest_meas.ncell_count = copy_count;
		for (uint8_t i = 0; i < copy_count; i++) {
			latest_meas.ncells[i].earfcn = cells->neighbor_cells[i].earfcn;
			latest_meas.ncells[i].pci = cells->neighbor_cells[i].phys_cell_id;
			latest_meas.ncells[i].rsrp_dbm =
				convert_rsrp_dbm(cells->neighbor_cells[i].rsrp);
			latest_meas.ncells[i].rsrq = convert_rsrq(cells->neighbor_cells[i].rsrq);
		}
	}
#endif

	meas_result = 0;
	k_sem_give(&cell_meas_sem);
}

static void lte_event_handler(const struct lte_lc_evt *const evt)
{
	switch (evt->type) {
	case LTE_LC_EVT_NW_REG_STATUS:
		if (evt->nw_reg_status == LTE_LC_NW_REG_REGISTERED_HOME ||
		    evt->nw_reg_status == LTE_LC_NW_REG_REGISTERED_ROAMING) {
			atomic_set(&lte_registered, 1);
			k_sem_give(&lte_connected_sem);
		} else {
			atomic_clear(&lte_registered);
		}
		break;

	case LTE_LC_EVT_NEIGHBOR_CELL_MEAS:
		handle_neighbor_cell_meas(&evt->cells_info);
		break;

	default:
		break;
	}
}

/* CFUN=4 between jobs: both LTE and GNSS off, without the NVM write of CFUN=0. */
static void radio_offline(void)
{
	int err = lte_lc_func_mode_set(LTE_LC_FUNC_MODE_OFFLINE);

	atomic_clear(&lte_registered);
	if (err != 0) {
		LOG_ERR("Failed to set the modem offline: %d", err);
	}
}

static int lte_connect(void)
{
	int err;

	k_sem_reset(&lte_connected_sem);
	err = lte_lc_func_mode_set(LTE_LC_FUNC_MODE_NORMAL);
	if (err != 0) {
		LOG_ERR("Failed to activate LTE: %d", err);
		return err;
	}

	err = k_sem_take(&lte_connected_sem,
			 K_SECONDS(CONFIG_STILL_APP_LTE_CONNECT_TIMEOUT_SECONDS));
	if (err != 0) {
		LOG_WRN("LTE not registered within %d s",
			CONFIG_STILL_APP_LTE_CONNECT_TIMEOUT_SECONDS);
		return -ETIMEDOUT;
	}

	LOG_INF("LTE registered");
	return 0;
}

static int lte_measure_cells(struct tracker_cell_report *out)
{
	struct lte_lc_ncellmeas_params params = {
		.search_type = LTE_LC_NEIGHBOR_SEARCH_TYPE_DEFAULT,
	};
	int err;

	k_sem_reset(&cell_meas_sem);
	meas_result = -ENODATA;
	atomic_set(&meas_active, 1);

	err = lte_lc_neighbor_cell_measurement(&params);
	if (err != 0) {
		atomic_clear(&meas_active);
		LOG_ERR("lte_lc_neighbor_cell_measurement failed: %d", err);
		return err;
	}

	err = k_sem_take(&cell_meas_sem, K_SECONDS(CONFIG_STILL_APP_CELL_MEAS_TIMEOUT_SECONDS));
	if (err != 0) {
		if (atomic_cas(&meas_active, 1, 0)) {
			(void)lte_lc_neighbor_cell_measurement_cancel();
			LOG_WRN("Cell measurement timed out");
			return -ETIMEDOUT;
		}
		/* The result arrived between the timeout and the cancel. */
		if (k_sem_take(&cell_meas_sem, K_MSEC(100)) != 0) {
			return -ETIMEDOUT;
		}
	}

	if (meas_result != 0) {
		LOG_WRN("Cell measurement returned no serving cell");
		return meas_result;
	}

	*out = latest_meas;
	LOG_INF("Cell: MCC=%d MNC=%d TAC=%u CID=%u RSRP=%d dBm ncells=%u", out->mcc,
		out->mnc, out->tac, out->cell_id, out->rsrp_dbm, out->ncell_count);
	return 0;
}

/* ---- GNSS -------------------------------------------------------------------- */

/* Runs in interrupt context: no logging of floats, no blocking. */
static void gnss_event_handler(int event)
{
	struct nrf_modem_gnss_pvt_data_frame pvt;

	switch (event) {
	case NRF_MODEM_GNSS_EVT_PVT:
		if (nrf_modem_gnss_read(&pvt, sizeof(pvt), NRF_MODEM_GNSS_DATA_PVT) != 0) {
			return;
		}
		if ((pvt.flags & NRF_MODEM_GNSS_PVT_FLAG_FIX_VALID) != 0 &&
		    atomic_cas(&gnss_wanted, 1, 0)) {
			gnss_fix_out.latitude = pvt.latitude;
			gnss_fix_out.longitude = pvt.longitude;
			gnss_fix_out.altitude = pvt.altitude;
			gnss_fix_out.accuracy = pvt.accuracy;
			gnss_fix_out.datetime = pvt.datetime;
			gnss_speed_out = pvt.speed;
			gnss_result = 0;
			k_sem_give(&gnss_done_sem);
		}
		break;

	case NRF_MODEM_GNSS_EVT_SLEEP_AFTER_TIMEOUT:
		/* Single-fix mode gave up after the fix retry time. */
		if (atomic_cas(&gnss_wanted, 1, 0)) {
			gnss_result = -ETIMEDOUT;
			k_sem_give(&gnss_done_sem);
		}
		break;

	default:
		break;
	}
}

static void set_clock_from_gnss(const struct tracker_gnss_fix *fix)
{
	struct tm t = {
		.tm_year = fix->datetime.year - 1900,
		.tm_mon = fix->datetime.month - 1,
		.tm_mday = fix->datetime.day,
		.tm_hour = fix->datetime.hour,
		.tm_min = fix->datetime.minute,
		.tm_sec = fix->datetime.seconds,
	};
	int err = date_time_set(&t);

	if (err != 0) {
		LOG_WRN("Could not set the clock from GNSS: %d", err);
	}
}

/*
 * One GNSS single fix with LTE off. Returns 0 with *fix and *speed_ms set,
 * -ETIMEDOUT when no fix arrives in time, or another negative error.
 */
static int gnss_get_fix(struct tracker_gnss_fix *fix, float *speed_ms)
{
	int err;

	LOG_INF("GNSS single fix (timeout %d s)", CONFIG_STILL_APP_GNSS_TIMEOUT_SECONDS);
	radio_offline();

	err = lte_lc_func_mode_set(LTE_LC_FUNC_MODE_ACTIVATE_GNSS);
	if (err != 0) {
		LOG_ERR("Failed to activate GNSS: %d", err);
		return err;
	}

	err = nrf_modem_gnss_use_case_set(NRF_MODEM_GNSS_USE_CASE_MULTIPLE_HOT_START);
	if (err == 0) {
		err = nrf_modem_gnss_fix_interval_set(0);
	}
	if (err == 0) {
		err = nrf_modem_gnss_fix_retry_set(CONFIG_STILL_APP_GNSS_TIMEOUT_SECONDS);
	}
	if (err != 0) {
		LOG_ERR("GNSS configuration failed: %d", err);
		radio_offline();
		return err;
	}

	k_sem_reset(&gnss_done_sem);
	gnss_result = -ETIMEDOUT;
	atomic_set(&gnss_wanted, 1);

	err = nrf_modem_gnss_start();
	if (err != 0) {
		atomic_clear(&gnss_wanted);
		LOG_ERR("nrf_modem_gnss_start failed: %d", err);
		radio_offline();
		return err;
	}

	/* A margin over the modem's own retry time; the event usually ends it first. */
	if (k_sem_take(&gnss_done_sem,
		       K_SECONDS(CONFIG_STILL_APP_GNSS_TIMEOUT_SECONDS + 10)) != 0) {
		atomic_clear(&gnss_wanted);
		gnss_result = -ETIMEDOUT;
	}

	err = nrf_modem_gnss_stop();
	if (err != 0 && err != -NRF_EPERM) {
		LOG_WRN("nrf_modem_gnss_stop returned %d", err);
	}
	radio_offline();

	if (gnss_result != 0) {
		LOG_WRN("No GNSS fix within %d s", CONFIG_STILL_APP_GNSS_TIMEOUT_SECONDS);
		return gnss_result;
	}

	*fix = gnss_fix_out;
	*speed_ms = gnss_speed_out;
	LOG_INF("GNSS fix: lat=%.6f lon=%.6f acc=%.1f m speed=%.1f m/s", fix->latitude,
		fix->longitude, (double)fix->accuracy, (double)*speed_ms);
	set_clock_from_gnss(fix);
	return 0;
}

/* ---- Reporting --------------------------------------------------------------- */

static int publish_record(const struct report_record *rec)
{
	return tracker_mqtt_publish_telemetry(rec->has_gnss ? &rec->gnss : NULL,
					      rec->has_lte ? &rec->lte : NULL,
					      MQTT_PUBLISH_TIMEOUT);
}

/*
 * With LTE registered: publish the fresh record (may be NULL), then the backlog
 * oldest first. Anything not acknowledged stays in, or goes to, the backlog.
 */
static int mqtt_session(const struct report_record *fresh)
{
	const struct report_record *queued;
	int err;

	if (!mqtt_ready) {
		LOG_ERR("MQTT not initialized (check the CA certificate and credentials)");
		if (fresh != NULL) {
			backlog_push(fresh);
		}
		return -ENOTCONN;
	}

	err = tracker_mqtt_connect(MQTT_CONNECT_TIMEOUT);
	if (err != 0) {
		if (fresh != NULL) {
			backlog_push(fresh);
		}
		(void)tracker_mqtt_disconnect(MQTT_DISCONNECT_TIMEOUT);
		return err;
	}

	if (fresh != NULL) {
		err = publish_record(fresh);
		if (err != 0) {
			backlog_push(fresh);
		}
	}

	while (err == 0 && (queued = backlog_peek()) != NULL) {
		err = publish_record(queued);
		if (err == 0) {
			backlog_pop();
		}
	}

	(void)tracker_mqtt_disconnect(MQTT_DISCONNECT_TIMEOUT);
	return err;
}

/*
 * One LTE report. With gnss == NULL the position is the serving and neighbor
 * cells; otherwise the GNSS fix is sent. Without LTE coverage, a GNSS fallback
 * fix is stored at most every NO_COVERAGE_FIX_INTERVAL.
 */
static int lte_report(const char *reason, const struct tracker_gnss_fix *gnss)
{
	struct report_record rec = { 0 };
	int err;

	LOG_INF("Report (%s) in %s, backlog %u", reason, state_name(state), backlog_count);
	status_led_set(true);
	last_report_ms = k_uptime_get();

	if (gnss != NULL) {
		rec.has_gnss = true;
		rec.gnss = *gnss;
	}

	err = lte_connect();
	if (err != 0) {
		radio_offline();
		if (rec.has_gnss) {
			backlog_push(&rec);
		} else if (last_fallback_fix_ms == NEVER ||
			   k_uptime_get() - last_fallback_fix_ms >= NO_COVERAGE_FIX_MS) {
			float speed;

			last_fallback_fix_ms = k_uptime_get();
			if (gnss_get_fix(&rec.gnss, &speed) == 0) {
				rec.has_gnss = true;
				backlog_push(&rec);
			}
		}
		status_led_set(false);
		return err;
	}

	if (!rec.has_gnss) {
		err = lte_measure_cells(&rec.lte);
		rec.has_lte = (err == 0);
	}

	err = mqtt_session((rec.has_gnss || rec.has_lte) ? &rec : NULL);
	radio_offline();
	status_led_set(false);
	return err;
}

static void schedule_report(const char *reason, int64_t now)
{
	int64_t earliest = (last_report_ms == NEVER) ? now : last_report_ms + MIN_REPORT_MS;

	if (report_pending) {
		return;
	}
	report_pending = true;
	report_reason = reason;
	report_due_ms = MAX(now, earliest);
}

/* ---- Policy -------------------------------------------------------------------- */

static void handle_motion(int64_t now)
{
	if (motion_armed) {
		(void)motion_arm(false);
	}
	rearm_at_ms = now + HOLDOFF_MS;

	/* Interrupts are at least one holdoff apart; within two means consecutive. */
	if (last_irq_ms != NEVER && now - last_irq_ms <= 2 * HOLDOFF_MS) {
		motion_windows++;
	} else {
		motion_windows = 1;
	}
	last_irq_ms = now;

	if (state != STATE_TRANSIT &&
	    motion_windows >= CONFIG_STILL_APP_MOVE_CONFIRM_WINDOWS) {
		enter_state(STATE_TRANSIT, "motion confirmed");
		schedule_report("departure", now);
	}
}

static void confirm_site(void)
{
	struct tracker_gnss_fix fix;
	float speed;

	if (!is_daytime()) {
		enter_state(STATE_ROOST, "still at night");
		return;
	}

	if (!IS_ENABLED(CONFIG_STILL_APP_GNSS_SITE_REFINE)) {
		enter_state(STATE_SITE, "still in daytime");
		return;
	}

	if (gnss_get_fix(&fix, &speed) != 0) {
		/* The landing report already carries the LTE position. */
		enter_state(STATE_SITE, "still in daytime, no GNSS fix");
		return;
	}

	if (speed > (float)CONFIG_STILL_APP_SOAR_SPEED_MS) {
		enter_state(STATE_TRANSIT, "still but moving fast: soaring");
		quiet_since_ms = k_uptime_get();
		(void)lte_report("soaring fix", &fix);
		return;
	}

	enter_state(STATE_SITE, "still in daytime, GNSS refined");
	(void)lte_report("site fix", &fix);
}

static int64_t next_deadline(int64_t now)
{
	int64_t deadline = now + MAX_IDLE_MS;
	int64_t interval = (state == STATE_TRANSIT) ? TRANSIT_INTERVAL_MS : HEARTBEAT_MS;

	if (!motion_armed) {
		deadline = MIN(deadline, rearm_at_ms);
	} else if (state == STATE_TRANSIT) {
		deadline = MIN(deadline, quiet_since_ms + STILL_MS);
	}
	if (state == STATE_LANDED) {
		deadline = MIN(deadline, site_confirm_at_ms);
	}
	if (report_pending) {
		deadline = MIN(deadline, report_due_ms);
	} else if (last_report_ms != NEVER) {
		deadline = MIN(deadline, last_report_ms + interval);
	}
	return deadline;
}

/* Runs at most one action per call so every decision uses a fresh timestamp. */
static void run_due_action(int64_t now)
{
	int64_t interval = (state == STATE_TRANSIT) ? TRANSIT_INTERVAL_MS : HEARTBEAT_MS;

	if (!motion_armed && now >= rearm_at_ms) {
		if (motion_arm(true) == 0) {
			quiet_since_ms = now;
		} else {
			rearm_at_ms = now + HOLDOFF_MS;
		}
		return;
	}

	if (state == STATE_TRANSIT && motion_armed && now - quiet_since_ms >= STILL_MS) {
		enter_state(STATE_LANDED, "no motion");
		site_confirm_at_ms = now + SITE_CONFIRM_MS;
		/* The landing report replaces any pending transit report. */
		report_pending = false;
		schedule_report("landing", now);
		return;
	}

	if (state == STATE_LANDED && now >= site_confirm_at_ms) {
		confirm_site();
		return;
	}

	if (!report_pending && last_report_ms != NEVER && now >= last_report_ms + interval) {
		schedule_report((state == STATE_TRANSIT) ? "transit" : "heartbeat", now);
	}

	if (report_pending && now >= report_due_ms) {
		report_pending = false;
		(void)lte_report(report_reason, NULL);
	}
}

/* ---- Main ---------------------------------------------------------------------- */

int main(void)
{
	int err;

	LOG_INF("=== LTE still tracker (LTE primary, GNSS refine, ADR 0008) ===");
	status_led_init();
	suspend_external_flash();

	err = accel_configure();
	if (err == 0) {
		err = motion_arm(true);
	}
	if (err != 0) {
		LOG_ERR("Accelerometer setup failed (%d); motion cannot be tracked", err);
		return 0;
	}
	quiet_since_ms = k_uptime_get();

	err = nrf_modem_lib_init();
	if (err != 0) {
		LOG_ERR("nrf_modem_lib_init failed: %d", err);
		return 0;
	}
	lte_lc_register_handler(lte_event_handler);

	err = nrf_modem_gnss_event_handler_set(gnss_event_handler);
	if (err != 0) {
		LOG_ERR("nrf_modem_gnss_event_handler_set failed: %d", err);
		return 0;
	}

	/* The CA is written while the modem is still at CFUN=0. */
	err = tracker_mqtt_init();
	mqtt_ready = (err == 0);
	if (!mqtt_ready) {
		LOG_ERR("MQTT init failed (%d); reports go to the backlog only", err);
	}

	/* A boot report gives a first position and the network time. */
	schedule_report("boot", k_uptime_get());

	while (true) {
		int64_t now = k_uptime_get();
		int64_t deadline;

		run_due_action(now);

		now = k_uptime_get();
		deadline = next_deadline(now);
		if (k_sem_take(&motion_sem, K_MSEC(MAX(deadline - now, 0))) == 0) {
			handle_motion(k_uptime_get());
		}
	}

	return 0;
}
