/*
 * Copyright (c) 2026 Cellular Asset Tracker Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/logging/log_ctrl.h>
#include <zephyr/pm/device.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/poweroff.h>

#include <modem/lte_lc.h>
#include <modem/nrf_modem_lib.h>

#include "event_log.h"
#include "tracker_cell.h"
#include "tracker_mqtt.h"

LOG_MODULE_REGISTER(sleep_mode_sys_off, LOG_LEVEL_INF);

enum app_state {
	STATE_START,
	STATE_CONNECT_LTE,
	STATE_GET_LOCATION,
	STATE_MQTT_SEND,
	STATE_SYSTEM_OFF,
};

static K_SEM_DEFINE(lte_connected_sem, 0, 1);
static K_SEM_DEFINE(cell_meas_sem, 0, 1);

static atomic_t lte_registered;
static atomic_t meas_active;

static struct tracker_cell_report latest_meas;
static int meas_result;
static bool mqtt_ready;

#if DT_NODE_HAS_STATUS(DT_ALIAS(led0), okay) && defined(CONFIG_SLEEP_APP_STATUS_LED)
static const struct gpio_dt_spec status_led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);
static bool status_led_ready;
static bool lte_blink_led_on;
static atomic_t lte_blinking;
static struct k_work_delayable lte_blink_work;

static void lte_blink_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);

	if (!status_led_ready || !atomic_get(&lte_blinking)) {
		return;
	}

	lte_blink_led_on = !lte_blink_led_on;
	(void)gpio_pin_set_dt(&status_led, lte_blink_led_on ? 1 : 0);
	(void)k_work_reschedule(&lte_blink_work,
				K_MSEC(CONFIG_SLEEP_APP_LTE_BLINK_INTERVAL_MS));
}
#endif

#if defined(CONFIG_SLEEP_APP_MOTION_WAKEUP) || defined(CONFIG_SLEEP_APP_CYCLE_TEST)
static const struct gpio_dt_spec accel_irq =
	GPIO_DT_SPEC_GET(DT_ALIAS(accel0), irq_gpios);
#endif

#if defined(CONFIG_SLEEP_APP_BUTTON_WAKEUP) && DT_NODE_HAS_STATUS(DT_ALIAS(sw0), okay)
static const struct gpio_dt_spec wake_button = GPIO_DT_SPEC_GET(DT_ALIAS(sw0), gpios);
#endif

#if defined(CONFIG_SLEEP_APP_CYCLE_TEST)
static bool int1_high_at_boot;

/* Runs before the lis2dh driver, whose init resets the sensor and drops INT1. */
static int latch_int1_at_boot(void)
{
	if (gpio_is_ready_dt(&accel_irq) &&
	    gpio_pin_configure_dt(&accel_irq, GPIO_INPUT) == 0) {
		int1_high_at_boot = gpio_pin_get_dt(&accel_irq) > 0;
	}
	return 0;
}
SYS_INIT(latch_int1_at_boot, POST_KERNEL, 0);
#endif

static uint32_t log_reset_cause(void)
{
	uint32_t reset_cause = 0;
	int err = hwinfo_get_reset_cause(&reset_cause);

	if (err != 0) {
		LOG_WRN("Could not read reset cause: %d", err);
		return 0;
	}

	if (reset_cause & RESET_LOW_POWER_WAKE) {
		LOG_INF("Boot reason: WAKEUP FROM SYSTEM OFF (GPIO DETECT)");
	} else if (reset_cause & RESET_DEBUG) {
		LOG_INF("Boot reason: debugger reset");
	} else if (reset_cause & RESET_PIN) {
		LOG_INF("Boot reason: reset pin");
	} else if (reset_cause & RESET_POR) {
		LOG_INF("Boot reason: power-on reset");
	} else {
		LOG_INF("Boot reason: 0x%08x", reset_cause);
	}

	err = hwinfo_clear_reset_cause();
	if (err != 0) {
		LOG_WRN("Could not clear reset cause: %d", err);
	}

	return reset_cause;
}

static void status_led_init(void)
{
#if DT_NODE_HAS_STATUS(DT_ALIAS(led0), okay) && defined(CONFIG_SLEEP_APP_STATUS_LED)
	if (!gpio_is_ready_dt(&status_led)) {
		LOG_WRN("Status LED GPIO not ready");
		return;
	}

	int err = gpio_pin_configure_dt(&status_led, GPIO_OUTPUT_INACTIVE);
	if (err != 0) {
		LOG_WRN("Failed to configure status LED: %d", err);
		return;
	}

	k_work_init_delayable(&lte_blink_work, lte_blink_work_handler);
	status_led_ready = true;
#endif
}

static void status_led_lte_blink_start(void)
{
#if DT_NODE_HAS_STATUS(DT_ALIAS(led0), okay) && defined(CONFIG_SLEEP_APP_STATUS_LED)
	if (!status_led_ready) {
		return;
	}

	atomic_set(&lte_blinking, 1);
	lte_blink_led_on = true;
	(void)gpio_pin_set_dt(&status_led, 1);
	(void)k_work_reschedule(&lte_blink_work,
				K_MSEC(CONFIG_SLEEP_APP_LTE_BLINK_INTERVAL_MS));
#endif
}

static void status_led_lte_blink_stop(void)
{
#if DT_NODE_HAS_STATUS(DT_ALIAS(led0), okay) && defined(CONFIG_SLEEP_APP_STATUS_LED)
	struct k_work_sync sync;

	if (!status_led_ready) {
		return;
	}

	atomic_clear(&lte_blinking);
	(void)k_work_cancel_delayable_sync(&lte_blink_work, &sync);
	lte_blink_led_on = false;
	(void)gpio_pin_set_dt(&status_led, 0);
#endif
}

#if defined(CONFIG_SLEEP_APP_CYCLE_TEST)
static void status_led_set_solid(bool on)
{
#if DT_NODE_HAS_STATUS(DT_ALIAS(led0), okay) && defined(CONFIG_SLEEP_APP_STATUS_LED)
	if (status_led_ready) {
		(void)gpio_pin_set_dt(&status_led, on ? 1 : 0);
	}
#else
	ARG_UNUSED(on);
#endif
}
#endif

/*
 * Suspend the console UART right before System OFF. Its sleep pinctrl state
 * disconnects TX/RX; a TX pin left driving high would feed current into the
 * USB serial bridge when that bridge is unpowered (battery operation).
 */
static void suspend_console_uart(void)
{
#if DT_HAS_CHOSEN(zephyr_console) && defined(CONFIG_SERIAL) && defined(CONFIG_PM_DEVICE)
	const struct device *uart = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));

	if (device_is_ready(uart)) {
		(void)pm_device_action_run(uart, PM_DEVICE_ACTION_SUSPEND);
	}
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
	} else {
		LOG_INF("External flash suspended (Deep Power-Down)");
	}
#endif
}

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
		LOG_WRN("Cell measurement completed without a valid serving cell");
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
		uint8_t copy_count = cells->ncells_count;

		if (copy_count > CONFIG_TRACKER_MAX_NEIGHBOR_CELLS) {
			copy_count = CONFIG_TRACKER_MAX_NEIGHBOR_CELLS;
		}
		latest_meas.ncell_count = copy_count;
		for (uint8_t i = 0; i < copy_count; i++) {
			latest_meas.ncells[i].earfcn = cells->neighbor_cells[i].earfcn;
			latest_meas.ncells[i].pci = cells->neighbor_cells[i].phys_cell_id;
			latest_meas.ncells[i].rsrp_dbm =
				convert_rsrp_dbm(cells->neighbor_cells[i].rsrp);
			latest_meas.ncells[i].rsrq =
				convert_rsrq(cells->neighbor_cells[i].rsrq);
		}
	}
#endif

	meas_result = 0;
	LOG_INF("Cell location: MCC=%d MNC=%d TAC=%u CID=%u PCI=%u RSRP=%d dBm (ncells=%u)",
		latest_meas.mcc, latest_meas.mnc, latest_meas.tac,
		latest_meas.cell_id, latest_meas.pci, latest_meas.rsrp_dbm,
		latest_meas.ncell_count);
	k_sem_give(&cell_meas_sem);
}

static void lte_event_handler(const struct lte_lc_evt *const evt)
{
	switch (evt->type) {
	case LTE_LC_EVT_NW_REG_STATUS:
		if (evt->nw_reg_status == LTE_LC_NW_REG_REGISTERED_HOME ||
		    evt->nw_reg_status == LTE_LC_NW_REG_REGISTERED_ROAMING) {
			atomic_set(&lte_registered, 1);
			LOG_INF("LTE registered (%s)",
				evt->nw_reg_status == LTE_LC_NW_REG_REGISTERED_HOME ?
				"home" : "roaming");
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

static int modem_connect_lte(k_timeout_t timeout)
{
	int err;

	k_sem_reset(&lte_connected_sem);
	status_led_lte_blink_start();

	err = lte_lc_func_mode_set(LTE_LC_FUNC_MODE_NORMAL);
	if (err != 0) {
		LOG_ERR("Failed to activate LTE: %d", err);
		status_led_lte_blink_stop();
		return err;
	}

	err = k_sem_take(&lte_connected_sem, timeout);
	status_led_lte_blink_stop();
	if (err != 0) {
		LOG_WRN("LTE not found within %d s",
			CONFIG_SLEEP_APP_LTE_CONNECT_TIMEOUT_SECONDS);
		return -ETIMEDOUT;
	}

	return 0;
}

static int modem_measure_cells(struct tracker_cell_report *out, k_timeout_t timeout)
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

	err = k_sem_take(&cell_meas_sem, timeout);
	if (err != 0) {
		if (atomic_cas(&meas_active, 1, 0)) {
			(void)lte_lc_neighbor_cell_measurement_cancel();
			LOG_WRN("LTE cell measurement timed out");
			return -ETIMEDOUT;
		}
		err = k_sem_take(&cell_meas_sem, K_MSEC(100));
		if (err != 0) {
			return -ETIMEDOUT;
		}
	}

	if (meas_result != 0) {
		return meas_result;
	}

	*out = latest_meas;
	return 0;
}

static void shutdown_modem_cleanly(void)
{
	int err = lte_lc_power_off();

	if (err != 0) {
		LOG_WRN("lte_lc_power_off failed: %d", err);
	}

	err = nrf_modem_lib_shutdown();
	if (err != 0) {
		LOG_WRN("nrf_modem_lib_shutdown failed: %d", err);
	} else {
		LOG_INF("Modem cleanly powered off and shut down");
	}
}

#if defined(CONFIG_SLEEP_APP_MOTION_WAKEUP)
static void accel_dummy_handler(const struct device *dev,
				const struct sensor_trigger *trig)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(trig);
}

static int arm_accel_sys_off_wakeup(void)
{
	const struct device *accel = DEVICE_DT_GET(DT_ALIAS(accel0));
	struct sensor_value slope_th = {
		.val1 = CONFIG_SLEEP_APP_MOTION_THRESHOLD_MS2,
		.val2 = 0,
	};
	struct sensor_value slope_dur = {
		.val1 = CONFIG_SLEEP_APP_MOTION_DURATION_SAMPLES,
		.val2 = 0,
	};
	static const struct sensor_trigger motion_trig = {
		.type = SENSOR_TRIG_DELTA,
		.chan = SENSOR_CHAN_ACCEL_XYZ,
	};
	int err;

	if (!device_is_ready(accel)) {
		LOG_ERR("Accelerometer accel0 is not ready");
		return -ENODEV;
	}

	if (!gpio_is_ready_dt(&accel_irq)) {
		LOG_ERR("Accelerometer IRQ GPIO is not ready");
		return -ENODEV;
	}

	err = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ,
			      SENSOR_ATTR_SLOPE_TH, &slope_th);
	if (err != 0) {
		LOG_ERR("Failed to set LIS2DH slope threshold: %d", err);
		return err;
	}

	err = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ,
			      SENSOR_ATTR_SLOPE_DUR, &slope_dur);
	if (err != 0) {
		LOG_ERR("Failed to set LIS2DH slope duration: %d", err);
		return err;
	}

	err = sensor_trigger_set(accel, &motion_trig, accel_dummy_handler);
	if (err != 0) {
		LOG_ERR("Failed to enable LIS2DH any-motion trigger: %d", err);
		return err;
	}

	/* Wait for deferred LIS2DH I2C register writes to complete. */
	k_sleep(K_MSEC(100));

	err = gpio_pin_configure_dt(&accel_irq, GPIO_INPUT);
	if (err != 0) {
		LOG_ERR("Failed to configure accel IRQ pin as input: %d", err);
		return err;
	}

	if (gpio_pin_get_dt(&accel_irq) > 0) {
		LOG_WRN("Accel IRQ pin is currently active; waiting 150 ms to settle");
		k_sleep(K_MSEC(150));
	}

	err = gpio_pin_interrupt_configure_dt(&accel_irq, GPIO_INT_LEVEL_ACTIVE);
	if (err != 0) {
		LOG_ERR("Failed to arm accel IRQ level sense for System OFF: %d", err);
		return err;
	}

	LOG_INF("LIS2DH12 System OFF wake-up armed on P0.%d (threshold=%d m/s^2, dur=%d)",
		accel_irq.pin,
		CONFIG_SLEEP_APP_MOTION_THRESHOLD_MS2,
		CONFIG_SLEEP_APP_MOTION_DURATION_SAMPLES);

	return 0;
}
#else
static int arm_accel_sys_off_wakeup(void)
{
	const struct device *accel = DEVICE_DT_GET(DT_ALIAS(accel0));

	if (device_is_ready(accel)) {
		struct sensor_value odr = { .val1 = 0, .val2 = 0 };
		int err = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ,
					  SENSOR_ATTR_SAMPLING_FREQUENCY, &odr);
		if (err != 0) {
			LOG_WRN("Failed to power down LIS2DH12: %d", err);
		} else {
			LOG_INF("LIS2DH12 powered down (ODR=0)");
		}
	}

	return 0;
}
#endif

static int arm_button_sys_off_wakeup(void)
{
#if defined(CONFIG_SLEEP_APP_BUTTON_WAKEUP) && DT_NODE_HAS_STATUS(DT_ALIAS(sw0), okay)
	int err;

	if (!gpio_is_ready_dt(&wake_button)) {
		LOG_ERR("Wake button sw0 GPIO not ready");
		return -ENODEV;
	}

	err = gpio_pin_configure_dt(&wake_button, GPIO_INPUT);
	if (err != 0) {
		LOG_ERR("Failed to configure sw0 as input: %d", err);
		return err;
	}

	/* Wait if MODE button is currently held down so we don't wake immediately. */
	while (gpio_pin_get_dt(&wake_button) > 0) {
		LOG_INF("Waiting for MODE button release...");
		k_sleep(K_MSEC(100));
	}

	err = gpio_pin_interrupt_configure_dt(&wake_button, GPIO_INT_LEVEL_ACTIVE);
	if (err != 0) {
		LOG_ERR("Failed to arm sw0 System OFF wake-up: %d", err);
		return err;
	}

	LOG_INF("MODE button sw0 (P0.%d) System OFF wake-up armed", wake_button.pin);
#endif
	return 0;
}

#if defined(CONFIG_SLEEP_APP_CYCLE_TEST)
/*
 * LIS2DH12 registers for the FIFO-watermark timer. The Zephyr lis2dh driver
 * does not expose the FIFO, so they are written over I2C directly.
 */
#define LIS2DH12_REG_WHO_AM_I  0x0F
#define LIS2DH12_WHO_AM_I_VAL  0x33
#define LIS2DH12_REG_CTRL1     0x20
#define LIS2DH12_REG_CTRL3     0x22
#define LIS2DH12_REG_CTRL5     0x24
#define LIS2DH12_REG_CTRL6     0x25
#define LIS2DH12_REG_FIFO_CTRL 0x2E
#define LIS2DH12_REG_INT1_CFG  0x30

/* CTRL1: ODR 1 Hz (0001), low-power mode (LPen), X/Y/Z enabled. */
#define LIS2DH12_CTRL1_1HZ_LP_XYZ 0x1F
/* CTRL3: I1_WTM routes the FIFO watermark to INT1. */
#define LIS2DH12_CTRL3_I1_WTM     BIT(2)
/* CTRL5: FIFO_EN. */
#define LIS2DH12_CTRL5_FIFO_EN    BIT(6)
/* FIFO_CTRL: FM = 00 bypass (empties the FIFO), 01 FIFO mode; FTH in [4:0]. */
#define LIS2DH12_FIFO_BYPASS      0x00
#define LIS2DH12_FIFO_MODE        0x40

static const struct i2c_dt_spec accel_i2c = I2C_DT_SPEC_GET(DT_ALIAS(accel0));

static int accel_write(uint8_t reg, uint8_t val)
{
	int err = i2c_reg_write_byte_dt(&accel_i2c, reg, val);

	if (err != 0) {
		LOG_ERR("LIS2DH12 write 0x%02x=0x%02x failed: %d", reg, val, err);
	}
	return err;
}

/*
 * Arm the LIS2DH12 as the System OFF wake timer: sample at 1 Hz into an empty
 * FIFO and assert INT1 when the content exceeds the watermark (FTH), that is
 * after SLEEP_APP_CYCLE_SLEEP_SECONDS samples. INT1 stays high (level) until
 * the FIFO is emptied, which the next arm does.
 */
static int arm_accel_timer_wakeup(void)
{
	const uint8_t fth = CONFIG_SLEEP_APP_CYCLE_SLEEP_SECONDS - 1;
	uint8_t who = 0;
	int err;

	if (!i2c_is_ready_dt(&accel_i2c) || !gpio_is_ready_dt(&accel_irq)) {
		LOG_ERR("LIS2DH12 I2C bus or IRQ GPIO not ready");
		return -ENODEV;
	}

	err = i2c_reg_read_byte_dt(&accel_i2c, LIS2DH12_REG_WHO_AM_I, &who);
	if (err != 0 || who != LIS2DH12_WHO_AM_I_VAL) {
		LOG_ERR("LIS2DH12 not found (err %d, WHO_AM_I 0x%02x)", err, who);
		return (err != 0) ? err : -ENODEV;
	}

	/* No motion interrupts, active-high INT1, watermark on INT1, FIFO on. */
	err = accel_write(LIS2DH12_REG_INT1_CFG, 0x00);
	err = err ? err : accel_write(LIS2DH12_REG_CTRL6, 0x00);
	err = err ? err : accel_write(LIS2DH12_REG_CTRL3, LIS2DH12_CTRL3_I1_WTM);
	err = err ? err : accel_write(LIS2DH12_REG_CTRL5, LIS2DH12_CTRL5_FIFO_EN);
	err = err ? err : accel_write(LIS2DH12_REG_CTRL1, LIS2DH12_CTRL1_1HZ_LP_XYZ);
	/* Bypass mode empties the FIFO and releases INT1; FIFO mode restarts it. */
	err = err ? err : accel_write(LIS2DH12_REG_FIFO_CTRL, LIS2DH12_FIFO_BYPASS);
	err = err ? err : accel_write(LIS2DH12_REG_FIFO_CTRL, LIS2DH12_FIFO_MODE | fth);
	if (err != 0) {
		return err;
	}

	err = gpio_pin_configure_dt(&accel_irq, GPIO_INPUT);
	if (err != 0) {
		LOG_ERR("Failed to configure accel IRQ pin as input: %d", err);
		return err;
	}

	if (gpio_pin_get_dt(&accel_irq) > 0) {
		LOG_ERR("INT1 still high after emptying the FIFO; it would wake at once");
		return -EBUSY;
	}

	err = gpio_pin_interrupt_configure_dt(&accel_irq, GPIO_INT_LEVEL_ACTIVE);
	if (err != 0) {
		LOG_ERR("Failed to arm INT1 level sense for System OFF: %d", err);
		return err;
	}

	LOG_INF("LIS2DH12 timer armed: wake on P0.%d after %d samples at 1 Hz",
		accel_irq.pin, CONFIG_SLEEP_APP_CYCLE_SLEEP_SECONDS);
	return 0;
}

/*
 * Power-measurement cycle: CPU busy for the awake time with the modem never
 * started, then System OFF until the LIS2DH12 timer (or MODE) wakes the board
 * with a cold boot, which runs this again.
 */
/*
 * The busy loop never yields, so the deferred log thread cannot run. Process
 * pending messages in this thread so they reach the UART right away. A no-op when
 * logging is off (release.conf).
 */
static void log_flush_now(void)
{
	while (LOG_PROCESS()) {
	}
}

#if defined(CONFIG_SLEEP_APP_EVENT_LOG)
static enum event_log_wake wake_source(uint32_t reset_cause)
{
	if (reset_cause & RESET_LOW_POWER_WAKE) {
		return int1_high_at_boot ? EVENT_LOG_WAKE_TIMER : EVENT_LOG_WAKE_BUTTON;
	}
	if (reset_cause & RESET_DEBUG) {
		return EVENT_LOG_WAKE_DEBUGGER;
	}
	if (reset_cause & RESET_PIN) {
		return EVENT_LOG_WAKE_RESET_PIN;
	}
	if (reset_cause & RESET_SOFTWARE) {
		return EVENT_LOG_WAKE_SOFTWARE;
	}
	/* The nRF9160 has no power-on flag: RESETREAS reads 0 after a power-on. */
	if (reset_cause == 0U || (reset_cause & RESET_POR)) {
		return EVENT_LOG_WAKE_POWER_ON;
	}
	return EVENT_LOG_WAKE_OTHER;
}
#endif

static void run_cycle_test(uint32_t reset_cause)
{
	int err;

#if defined(CONFIG_SLEEP_APP_EVENT_LOG)
	/* event_log.c logs its own errors; a failed log must not stop the cycle. */
	if (event_log_init() == 0) {
		(void)event_log_add(EVENT_LOG_BOOT, wake_source(reset_cause), 0);
	}
#else
	ARG_UNUSED(reset_cause);
#endif

	/* INT1 still high at boot means the LIS2DH12 FIFO timer woke the board. */
	LOG_INF("[CYCLE] INT1 (P0.%d) at boot: %s", accel_irq.pin,
		int1_high_at_boot ? "high -> woken by the LIS2DH12 timer" :
		"low -> power-on, reset, or MODE");

	LOG_INF("[CYCLE] AWAKE %d s (CPU busy, modem off), boot took %lld ms",
		CONFIG_SLEEP_APP_CYCLE_AWAKE_SECONDS, k_uptime_get());
	log_flush_now();

	status_led_set_solid(true);
	for (int i = 1; i <= CONFIG_SLEEP_APP_CYCLE_AWAKE_SECONDS; i++) {
		k_busy_wait(USEC_PER_SEC);
		LOG_INF("[CYCLE] awake %d/%d s", i, CONFIG_SLEEP_APP_CYCLE_AWAKE_SECONDS);
		log_flush_now();
	}
	status_led_set_solid(false);

	err = arm_accel_timer_wakeup();
	if (err != 0) {
		LOG_ERR("LIS2DH12 timer not armed (%d); only MODE can wake the board", err);
	}
#if defined(CONFIG_SLEEP_APP_EVENT_LOG)
	(void)event_log_add(EVENT_LOG_SLEEP, EVENT_LOG_WAKE_OTHER, err);
#endif

	err = arm_button_sys_off_wakeup();
	if (err != 0) {
		LOG_ERR("MODE button wake-up not armed (%d)", err);
	}

	LOG_INF("[CYCLE] SYSTEM OFF %d s (uptime %lld ms)",
		CONFIG_SLEEP_APP_CYCLE_SLEEP_SECONDS, k_uptime_get());
	log_flush_now();
	/* Let the UART backend finish sending before power-off. */
	k_sleep(K_MSEC(150));
	suspend_console_uart();
	sys_poweroff();
}
#endif /* CONFIG_SLEEP_APP_CYCLE_TEST */

int main(void)
{
	enum app_state state = STATE_START;
	struct tracker_cell_report cell_report;
	uint32_t reset_cause;
	int err;

	status_led_init();
#if defined(CONFIG_SLEEP_APP_CYCLE_TEST)
	LOG_INF("=== System 2 cycle test: %d s awake (CPU busy) -> %d s System OFF ===",
		CONFIG_SLEEP_APP_CYCLE_AWAKE_SECONDS, CONFIG_SLEEP_APP_CYCLE_SLEEP_SECONDS);
	LOG_INF("Wake source: LIS2DH12 FIFO timer%s",
		IS_ENABLED(CONFIG_SLEEP_APP_BUTTON_WAKEUP) ? " + MODE button (sw0)" : "");
#else
	LOG_INF("=== System 2: LTE(30s) -> Location -> MQTT -> System OFF ===");
	LOG_INF("Wake source: %s%s",
		IS_ENABLED(CONFIG_SLEEP_APP_BUTTON_WAKEUP) ? "MODE button (sw0)" : "",
		IS_ENABLED(CONFIG_SLEEP_APP_MOTION_WAKEUP) ? " + LIS2DH12 motion" : "");
#endif

	reset_cause = log_reset_cause();
	suspend_external_flash();

#if defined(CONFIG_SLEEP_APP_CYCLE_TEST)
	/* The LTE flow below is not used in the power-measurement cycle. */
	run_cycle_test(reset_cause);
	return 0;
#endif

	ARG_UNUSED(reset_cause);

	err = nrf_modem_lib_init();
	if (err != 0) {
		LOG_ERR("nrf_modem_lib_init failed: %d", err);
		return 0;
	}
	lte_lc_register_handler(lte_event_handler);

	err = tracker_mqtt_init();
	if (err != 0) {
		LOG_WRN("MQTT init failed (%d); MQTT sending will be skipped", err);
		mqtt_ready = false;
	} else {
		mqtt_ready = true;
	}

	while (true) {
		switch (state) {
		case STATE_START:
			LOG_INF("[STATE] START");
			state = STATE_CONNECT_LTE;
			break;

		case STATE_CONNECT_LTE:
			LOG_INF("[STATE] LTE (wait up to %d s)",
				CONFIG_SLEEP_APP_LTE_CONNECT_TIMEOUT_SECONDS);
			err = modem_connect_lte(
				K_SECONDS(CONFIG_SLEEP_APP_LTE_CONNECT_TIMEOUT_SECONDS));
			if (err != 0) {
				LOG_WRN("LTE not found -> direct to SYSTEM OFF");
				state = STATE_SYSTEM_OFF;
			} else {
				state = STATE_GET_LOCATION;
			}
			break;

		case STATE_GET_LOCATION:
			LOG_INF("[STATE] GET LOCATION (LTE cell measurement)");
			err = modem_measure_cells(
				&cell_report,
				K_SECONDS(CONFIG_SLEEP_APP_CELL_MEAS_TIMEOUT_SECONDS));
			if (err != 0) {
				LOG_WRN("Get location failed (%d) -> SYSTEM OFF", err);
				state = STATE_SYSTEM_OFF;
			} else {
				state = STATE_MQTT_SEND;
			}
			break;

		case STATE_MQTT_SEND:
			LOG_INF("[STATE] MQTT SENDING");
			if (!mqtt_ready) {
				LOG_WRN("MQTT not initialized (check CA cert/credentials)");
			} else {
				err = tracker_mqtt_connect(K_SECONDS(15));
				if (err == 0) {
					err = tracker_mqtt_publish_cell_report(
						&cell_report, K_SECONDS(15));
					if (err != 0) {
						LOG_ERR("MQTT publish failed: %d", err);
					}
				}
				(void)tracker_mqtt_disconnect(K_SECONDS(10));
			}
			state = STATE_SYSTEM_OFF;
			break;

		case STATE_SYSTEM_OFF:
			LOG_INF("[STATE] SYSTEM OFF");
			shutdown_modem_cleanly();

			err = arm_accel_sys_off_wakeup();
			if (err != 0) {
				LOG_ERR("Failed to prepare accel (%d); aborting System OFF", err);
				return 0;
			}
			err = arm_button_sys_off_wakeup();
			if (err != 0) {
				LOG_ERR("Failed to arm MODE button wake-up (%d); aborting System OFF",
					err);
				return 0;
			}

			LOG_INF("Entering nRF9160 System OFF now (press MODE button to wake)...");
			k_sleep(K_MSEC(150));
			suspend_console_uart();
			sys_poweroff();
			break;
		}
	}

	return 0;
}
