/*
 * Copyright (c) 2026 Cellular Asset Tracker Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

#include "tracker_accel.h"

LOG_MODULE_REGISTER(tracker_accel, LOG_LEVEL_INF);

#define UMS2_PER_G         9806650LL
/* LIS2DH12 CTRL2 bit 0: route internal high-pass filter to INT1 comparator. */
#define LIS2DH_CTRL2_HPIS1 BIT(0)
/* Registers read back to confirm that any-motion is routed to INT1. */
#define LIS2DH_REG_CTRL3    0x22
#define LIS2DH_CTRL3_I1_IA1 BIT(6)
#define LIS2DH_REG_INT1_CFG 0x30
#define LIS2DH_INT1_CFG_XYZ_HIGH (BIT(1) | BIT(3) | BIT(5))

BUILD_ASSERT(CONFIG_TRACKER_ACCEL_IDLE_VAR_MG2 < CONFIG_TRACKER_ACCEL_ACTIVE_VAR_MG2,
	     "Idle variance must be below active variance");

static const struct device *const accel = DEVICE_DT_GET(DT_ALIAS(accel0));
static const struct i2c_dt_spec accel_i2c = I2C_DT_SPEC_GET(DT_ALIAS(accel0));
static const struct gpio_dt_spec accel_irq = GPIO_DT_SPEC_GET(DT_ALIAS(accel0), irq_gpios);

static const struct sensor_trigger motion_trig = {
	.type = SENSOR_TRIG_DELTA,
	.chan = SENSOR_CHAN_ACCEL_XYZ,
};

static tracker_motion_cb_t user_motion_cb;
static atomic_t motion_armed;
static bool hpf_settled;
static int64_t accel_configured_ms;

static uint32_t isqrt_u32(uint32_t value)
{
	uint32_t result = 0;
	uint32_t bit = 1UL << 30;

	while (bit > value) {
		bit >>= 2;
	}
	while (bit != 0U) {
		if (value >= result + bit) {
			value -= result + bit;
			result = (result >> 1) + bit;
		} else {
			result >>= 1;
		}
		bit >>= 2;
	}

	return result;
}

static int32_t value_to_mg(const struct sensor_value *val)
{
	int64_t ums2 = (int64_t)val->val1 * 1000000LL + val->val2;

	return (int32_t)((ums2 * 1000LL) / UMS2_PER_G);
}

static int read_accel_mag_mg(uint32_t *mag_out)
{
	struct sensor_value raw[3];
	int32_t x, y, z;
	int err = sensor_sample_fetch(accel);

	if (err == -EBADMSG) {
		/* Sample overrun: sample data is still valid. */
		err = 0;
	}
	if (err != 0) {
		return err;
	}

	err = sensor_channel_get(accel, SENSOR_CHAN_ACCEL_XYZ, raw);
	if (err != 0) {
		return err;
	}

	x = value_to_mg(&raw[0]);
	y = value_to_mg(&raw[1]);
	z = value_to_mg(&raw[2]);
	*mag_out = isqrt_u32((uint32_t)(x * x) + (uint32_t)(y * y) + (uint32_t)(z * z));
	return 0;
}

static void motion_trigger_handler(const struct device *dev, const struct sensor_trigger *trig)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(trig);

	if (user_motion_cb != NULL) {
		user_motion_cb();
	}
}

static void wait_for_hpf_settle(void)
{
	if (hpf_settled) {
		return;
	}

	int64_t elapsed = k_uptime_get() - accel_configured_ms;

	if (elapsed < 1000) {
		k_msleep((int32_t)(1000 - elapsed));
	}
	hpf_settled = true;
}

int tracker_accel_init(tracker_motion_cb_t motion_cb)
{
	struct sensor_value val;
	int err;

	user_motion_cb = motion_cb;
	atomic_clear(&motion_armed);
	hpf_settled = false;

	if (!device_is_ready(accel)) {
		LOG_ERR("Accelerometer accel0 is not ready");
		return -ENODEV;
	}

	sensor_g_to_ms2(CONFIG_TRACKER_ACCEL_RANGE_G, &val);
	err = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_FULL_SCALE, &val);
	if (err != 0) {
		LOG_ERR("Setting range +/-%d g failed: %d", CONFIG_TRACKER_ACCEL_RANGE_G, err);
		return err;
	}

	val.val1 = CONFIG_TRACKER_ACCEL_ODR_HZ;
	val.val2 = 0;
	err = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_SAMPLING_FREQUENCY, &val);
	if (err != 0) {
		LOG_ERR("Setting ODR %d Hz failed: %d", CONFIG_TRACKER_ACCEL_ODR_HZ, err);
		return err;
	}

	/*
	 * Route high-pass filter to INT1 comparator (CTRL2 HPIS1) so gravity
	 * does not hold INT1 active, while keeping XYZ output unfiltered.
	 */
	val.val1 = LIS2DH_CTRL2_HPIS1;
	val.val2 = 0;
	err = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_CONFIGURATION, &val);
	if (err != 0) {
		LOG_ERR("Enabling INT1 high-pass filter failed: %d", err);
		return err;
	}

	val.val1 = CONFIG_TRACKER_ACCEL_MOTION_THRESHOLD_MS2;
	val.val2 = 0;
	err = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_SLOPE_TH, &val);
	if (err != 0) {
		LOG_ERR("Setting slope threshold failed: %d", err);
		return err;
	}

	val.val1 = CONFIG_TRACKER_ACCEL_MOTION_DURATION_SAMPLES;
	val.val2 = 0;
	err = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_SLOPE_DUR, &val);
	if (err != 0) {
		LOG_ERR("Setting slope duration failed: %d", err);
		return err;
	}

	accel_configured_ms = k_uptime_get();
	LOG_INF("LIS2DH12 ready: +/-%d g, %d Hz, any-motion >= %d m/s^2 (%d sample)",
		CONFIG_TRACKER_ACCEL_RANGE_G, CONFIG_TRACKER_ACCEL_ODR_HZ,
		CONFIG_TRACKER_ACCEL_MOTION_THRESHOLD_MS2,
		CONFIG_TRACKER_ACCEL_MOTION_DURATION_SAMPLES);
	return 0;
}

int tracker_accel_arm_motion(bool arm)
{
	int err;

	if ((atomic_get(&motion_armed) != 0) == arm) {
		return 0;
	}

	if (arm) {
		wait_for_hpf_settle();
	}

	err = sensor_trigger_set(accel, &motion_trig, arm ? motion_trigger_handler : NULL);
	if (err != 0) {
		LOG_ERR("%s LIS2DH12 any-motion trigger failed: %d",
			arm ? "Enabling" : "Disabling", err);
		return err;
	}

	atomic_set(&motion_armed, arm ? 1 : 0);
	return 0;
}

int tracker_accel_sample_and_classify(enum tracker_window_class previous,
				      bool (*cancel_fn)(void),
				      enum tracker_window_class *class_out,
				      int64_t *mean_mg_out,
				      int64_t *var_mg2_out)
{
	const int64_t end = k_uptime_get() + CONFIG_TRACKER_ACCEL_WINDOW_MS;
	struct tracker_window_stats stats = { 0 };
	uint32_t mag = 0;
	int64_t mean;
	int64_t var;
	int err;

	while (k_uptime_get() < end) {
		if (cancel_fn != NULL && cancel_fn()) {
			return -ECANCELED;
		}

		err = read_accel_mag_mg(&mag);
		if (err != 0) {
			LOG_ERR("Reading accelerometer failed: %d", err);
			return err;
		}

		stats.n++;
		stats.sum += mag;
		stats.sum_sq += (int64_t)mag * mag;
		k_msleep(MAX(1000 / CONFIG_TRACKER_ACCEL_ODR_HZ, 1));
	}

	if (stats.n == 0U) {
		return -EIO;
	}

	mean = stats.sum / stats.n;
	var = stats.sum_sq / stats.n - mean * mean;
	if (var < 0) {
		var = 0;
	}

	if (mean_mg_out != NULL) {
		*mean_mg_out = mean;
	}
	if (var_mg2_out != NULL) {
		*var_mg2_out = var;
	}

	if (var >= CONFIG_TRACKER_ACCEL_ACTIVE_VAR_MG2) {
		*class_out = TRACKER_WINDOW_ACTIVE;
	} else if (var <= CONFIG_TRACKER_ACCEL_IDLE_VAR_MG2) {
		*class_out = TRACKER_WINDOW_STILL;
	} else {
		*class_out = previous;
	}

	return 0;
}

/*
 * The driver writes the any-motion setup from the system workqueue and only logs
 * a failure there, so read the registers back before relying on the wake.
 */
static int verify_motion_registers(void)
{
	uint8_t ctrl3 = 0;
	uint8_t int1_cfg = 0;
	int err;

	err = i2c_reg_read_byte_dt(&accel_i2c, LIS2DH_REG_CTRL3, &ctrl3);
	if (err == 0) {
		err = i2c_reg_read_byte_dt(&accel_i2c, LIS2DH_REG_INT1_CFG, &int1_cfg);
	}
	if (err != 0) {
		LOG_ERR("Reading the any-motion setup failed: %d", err);
		return err;
	}

	if ((ctrl3 & LIS2DH_CTRL3_I1_IA1) == 0U ||
	    (int1_cfg & LIS2DH_INT1_CFG_XYZ_HIGH) != LIS2DH_INT1_CFG_XYZ_HIGH) {
		LOG_ERR("Any-motion not active (CTRL3 0x%02x, INT1_CFG 0x%02x)", ctrl3, int1_cfg);
		return -EIO;
	}

	return 0;
}

int tracker_accel_prepare_sysoff_wakeup(void)
{
	int err;

	if (!gpio_is_ready_dt(&accel_irq)) {
		LOG_ERR("Accelerometer IRQ GPIO is not ready");
		return -ENODEV;
	}

	/* Ensure HPF has settled and enable the LIS2DH12 any-motion output on INT1. */
	wait_for_hpf_settle();
	user_motion_cb = NULL;
	err = sensor_trigger_set(accel, &motion_trig, motion_trigger_handler);
	if (err != 0) {
		LOG_ERR("Failed to enable LIS2DH12 any-motion trigger: %d", err);
		return err;
	}

	/* Allow the deferred global-workqueue I2C writes to complete. */
	k_msleep(150);
	err = verify_motion_registers();
	if (err != 0) {
		return err;
	}

	err = gpio_pin_configure_dt(&accel_irq, GPIO_INPUT);
	if (err != 0) {
		LOG_ERR("Failed to configure accel IRQ pin as input: %d", err);
		return err;
	}

	/* Wait briefly if the board is still settling so INT1 drops low before arming. */
	for (int retry = 0; retry < 10 && gpio_pin_get_dt(&accel_irq) > 0; retry++) {
		k_msleep(100);
	}
	if (gpio_pin_get_dt(&accel_irq) > 0) {
		LOG_WRN("Accel INT1 still active; System OFF may wake immediately");
	}

	LOG_INF("LIS2DH12 System OFF any-motion wake ready on P0.%d (>= %d m/s^2, dur=%d)",
		accel_irq.pin, CONFIG_TRACKER_ACCEL_MOTION_THRESHOLD_MS2,
		CONFIG_TRACKER_ACCEL_MOTION_DURATION_SAMPLES);
	return 0;
}

int tracker_accel_enable_sysoff_sense(void)
{
	return gpio_pin_interrupt_configure_dt(&accel_irq, GPIO_INT_LEVEL_ACTIVE);
}
