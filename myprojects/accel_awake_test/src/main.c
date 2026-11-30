/*
 * Copyright (c) 2026 Cellular Asset Tracker Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * Awake-only LIS2DH12 test firmware. No modem, no LTE, no MQTT.
 *
 * Modes (cycled with the MODE button, sw0):
 *   STREAM   - print t_ms,x_mg,y_mg,z_mg,mag_mg as CSV at the configured ODR.
 *   INT_TEST - arm the any-motion interrupt and log each event.
 *   POLICY   - dry run of the wake policy: any-motion interrupt plus a window
 *              classifier. Logs WOULD WAKE / WOULD SLEEP decisions only.
 */

#include <errno.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/printk.h>

LOG_MODULE_REGISTER(accel_awake_test, LOG_LEVEL_INF);

#define BUTTON_DEBOUNCE_MS 300
#define UMS2_PER_G 9806650LL

enum test_mode {
	MODE_STREAM,
	MODE_INT_TEST,
	MODE_POLICY,
	MODE_COUNT,
};

static const char *const mode_names[MODE_COUNT] = { "STREAM", "INT_TEST", "POLICY" };

struct accel_mg {
	int32_t x;
	int32_t y;
	int32_t z;
	uint32_t mag;
};

struct window_stats {
	uint32_t n;
	int64_t sum;
	int64_t sum_sq;
};

enum window_class {
	WINDOW_STILL,
	WINDOW_ACTIVE,
};

BUILD_ASSERT(CONFIG_ACCEL_TEST_IDLE_VAR_MG2 < CONFIG_ACCEL_TEST_ACTIVE_VAR_MG2,
	     "Idle variance must be below active variance");

static const struct device *const accel = DEVICE_DT_GET(DT_ALIAS(accel0));

#if CONFIG_ACCEL_TEST_LED && DT_NODE_HAS_STATUS(DT_ALIAS(led0), okay)
#define HAVE_LED 1
static const struct gpio_dt_spec status_led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);
#endif

#if DT_NODE_HAS_STATUS(DT_ALIAS(sw0), okay)
#define HAVE_BUTTON 1
static const struct gpio_dt_spec mode_button = GPIO_DT_SPEC_GET(DT_ALIAS(sw0), gpios);
static struct gpio_callback mode_button_cb;
#endif

static K_SEM_DEFINE(event_sem, 0, 1);
static atomic_t motion_count;
static atomic_t mode_advance;
static atomic_t motion_armed;
static int64_t last_button_ms;

/* ---- Helpers -------------------------------------------------------------- */

static uint32_t isqrt_u32(uint32_t value)
{
	uint32_t result = 0;
	uint32_t bit = 1UL << 30;

	while (bit > value) {
		bit >>= 2;
	}
	while (bit != 0) {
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

static void led_set(bool on)
{
#ifdef HAVE_LED
	int err = gpio_pin_set_dt(&status_led, on ? 1 : 0);

	if (err != 0) {
		LOG_WRN("LED set failed: %d", err);
	}
#else
	ARG_UNUSED(on);
#endif
}

static void led_blink(int count, int on_ms, int off_ms)
{
	for (int i = 0; i < count; i++) {
		led_set(true);
		k_msleep(on_ms);
		led_set(false);
		k_msleep(off_ms);
	}
}

static bool mode_change_pending(void)
{
	return atomic_get(&mode_advance) != 0;
}

/* ---- Sensor access -------------------------------------------------------- */

static int read_accel_mg(struct accel_mg *out)
{
	struct sensor_value raw[3];
	int err = sensor_sample_fetch(accel);

	if (err == -EBADMSG) {
		/* Sample overrun: the data is still valid, only a sample was skipped. */
		err = 0;
	}
	if (err != 0) {
		return err;
	}

	err = sensor_channel_get(accel, SENSOR_CHAN_ACCEL_XYZ, raw);
	if (err != 0) {
		return err;
	}

	out->x = value_to_mg(&raw[0]);
	out->y = value_to_mg(&raw[1]);
	out->z = value_to_mg(&raw[2]);
	out->mag = isqrt_u32((uint32_t)(out->x * out->x) + (uint32_t)(out->y * out->y) +
			     (uint32_t)(out->z * out->z));

	return 0;
}

static void motion_handler(const struct device *dev, const struct sensor_trigger *trig)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(trig);

	atomic_inc(&motion_count);
	k_sem_give(&event_sem);
}

static const struct sensor_trigger motion_trig = {
	.type = SENSOR_TRIG_DELTA,
	.chan = SENSOR_CHAN_ACCEL_XYZ,
};

/* LIS2DH12 CTRL2 bit 0: high-pass filter enabled for the INT1 comparator. */
#define LIS2DH_CTRL2_HPIS1 BIT(0)

static int accel_configure(void)
{
	struct sensor_value val;
	int err;

	if (!device_is_ready(accel)) {
		LOG_ERR("Accelerometer accel0 is not ready");
		return -ENODEV;
	}

	sensor_g_to_ms2(CONFIG_ACCEL_TEST_RANGE_G, &val);
	err = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_FULL_SCALE, &val);
	if (err != 0) {
		LOG_ERR("Setting range +/-%d g failed: %d", CONFIG_ACCEL_TEST_RANGE_G, err);
		return err;
	}

	val.val1 = CONFIG_ACCEL_TEST_ODR_HZ;
	val.val2 = 0;
	err = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_SAMPLING_FREQUENCY, &val);
	if (err != 0) {
		LOG_ERR("Setting ODR %d Hz failed: %d", CONFIG_ACCEL_TEST_ODR_HZ, err);
		return err;
	}

	/* The any-motion comparator sees raw acceleration, so gravity would hold INT1
	 * high. Route the high-pass filter to INT1 (CTRL2 HPIS1, normal mode, output
	 * data left unfiltered so STREAM still reports the raw value).
	 */
	val.val1 = LIS2DH_CTRL2_HPIS1;
	val.val2 = 0;
	err = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_CONFIGURATION, &val);
	if (err != 0) {
		LOG_ERR("Enabling INT1 high-pass filter failed: %d", err);
		return err;
	}

	val.val1 = CONFIG_ACCEL_TEST_MOTION_THRESHOLD_MS2;
	val.val2 = 0;
	err = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_SLOPE_TH, &val);
	if (err != 0) {
		LOG_ERR("Setting slope threshold failed: %d", err);
		return err;
	}

	val.val1 = CONFIG_ACCEL_TEST_MOTION_DURATION_SAMPLES;
	val.val2 = 0;
	err = sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, SENSOR_ATTR_SLOPE_DUR, &val);
	if (err != 0) {
		LOG_ERR("Setting slope duration failed: %d", err);
		return err;
	}

	LOG_INF("LIS2DH12 ready: range +/-%d g, ODR %d Hz, motion threshold %d m/s^2, "
		"duration %d sample(s)",
		CONFIG_ACCEL_TEST_RANGE_G, CONFIG_ACCEL_TEST_ODR_HZ,
		CONFIG_ACCEL_TEST_MOTION_THRESHOLD_MS2, CONFIG_ACCEL_TEST_MOTION_DURATION_SAMPLES);

	/* Let the high-pass filter settle on gravity before any trigger is armed. */
	k_msleep(1000);

	return 0;
}

static int motion_arm(bool arm)
{
	int err;

	if ((atomic_get(&motion_armed) != 0) == arm) {
		return 0;
	}

	err = sensor_trigger_set(accel, &motion_trig, arm ? motion_handler : NULL);
	if (err != 0) {
		LOG_ERR("%s any-motion trigger failed: %d", arm ? "Enabling" : "Disabling", err);
		return err;
	}
	atomic_set(&motion_armed, arm ? 1 : 0);

	return 0;
}

/* ---- Peripherals ---------------------------------------------------------- */

#ifdef HAVE_BUTTON
static void mode_button_isr(const struct device *dev, struct gpio_callback *cb, uint32_t pins)
{
	int64_t now = k_uptime_get();

	ARG_UNUSED(dev);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);

	if ((now - last_button_ms) < BUTTON_DEBOUNCE_MS) {
		return;
	}
	last_button_ms = now;

	atomic_set(&mode_advance, 1);
	k_sem_give(&event_sem);
}
#endif

static int peripherals_init(void)
{
	int err;

#ifdef HAVE_LED
	if (!gpio_is_ready_dt(&status_led)) {
		LOG_ERR("LED0 GPIO is not ready");
		return -ENODEV;
	}
	err = gpio_pin_configure_dt(&status_led, GPIO_OUTPUT_INACTIVE);
	if (err != 0) {
		LOG_ERR("Configuring LED0 failed: %d", err);
		return err;
	}
#endif

#ifdef HAVE_BUTTON
	if (!gpio_is_ready_dt(&mode_button)) {
		LOG_ERR("MODE button sw0 GPIO is not ready");
		return -ENODEV;
	}
	err = gpio_pin_configure_dt(&mode_button, GPIO_INPUT);
	if (err != 0) {
		LOG_ERR("Configuring sw0 failed: %d", err);
		return err;
	}
	err = gpio_pin_interrupt_configure_dt(&mode_button, GPIO_INT_EDGE_TO_ACTIVE);
	if (err != 0) {
		LOG_ERR("Configuring sw0 interrupt failed: %d", err);
		return err;
	}
	gpio_init_callback(&mode_button_cb, mode_button_isr, BIT(mode_button.pin));
	err = gpio_add_callback(mode_button.port, &mode_button_cb);
	if (err != 0) {
		LOG_ERR("Adding sw0 callback failed: %d", err);
		return err;
	}
#else
	LOG_WRN("No sw0 button on this board; mode cannot be changed at run time");
#endif

	ARG_UNUSED(err);

	return 0;
}

/* ---- Modes ---------------------------------------------------------------- */

static void run_stream(void)
{
	struct accel_mg sample;
	int err;

	printk("t_ms,x_mg,y_mg,z_mg,mag_mg\n");

	while (!mode_change_pending()) {
		err = read_accel_mg(&sample);
		if (err != 0) {
			LOG_ERR("Reading accelerometer failed: %d", err);
			k_msleep(1000);
			continue;
		}

		printk("%u,%d,%d,%d,%u\n", k_uptime_get_32(), sample.x, sample.y, sample.z,
		       sample.mag);
		k_msleep(MAX(1000 / CONFIG_ACCEL_TEST_ODR_HZ, 1));
	}
}

static void run_int_test(void)
{
	uint32_t seen = (uint32_t)atomic_get(&motion_count);
	int64_t last_ms = 0;

	LOG_INF("INT_TEST armed: shake or tap the board; expect one MOTION line per event");

	while (!mode_change_pending()) {
		(void)k_sem_take(&event_sem, K_FOREVER);
		if (mode_change_pending()) {
			break;
		}

		uint32_t now_count = (uint32_t)atomic_get(&motion_count);

		if (now_count != seen) {
			int64_t now_ms = k_uptime_get();

			LOG_INF("MOTION #%u (%u interrupt(s), %lld ms since previous)", now_count,
				now_count - seen, last_ms == 0 ? 0 : now_ms - last_ms);
			seen = now_count;
			last_ms = now_ms;
			led_blink(1, 50, 0);
		}
	}
}

static int classify_window(const struct window_stats *stats, enum window_class previous,
			   int64_t *mean_out, int64_t *var_out)
{
	int64_t mean = stats->sum / stats->n;
	int64_t var = stats->sum_sq / stats->n - mean * mean;

	*mean_out = mean;
	*var_out = var;

	if (var >= CONFIG_ACCEL_TEST_ACTIVE_VAR_MG2) {
		return WINDOW_ACTIVE;
	}
	if (var <= CONFIG_ACCEL_TEST_IDLE_VAR_MG2) {
		return WINDOW_STILL;
	}

	return previous;
}

/* Returns 0 on success, -ECANCELED if the mode changed mid-window. */
static int sample_window(struct window_stats *stats)
{
	const int64_t end = k_uptime_get() + CONFIG_ACCEL_TEST_WINDOW_MS;
	struct accel_mg sample;
	int err;

	*stats = (struct window_stats){ 0 };

	while (k_uptime_get() < end) {
		if (mode_change_pending()) {
			return -ECANCELED;
		}

		err = read_accel_mg(&sample);
		if (err != 0) {
			LOG_ERR("Reading accelerometer failed: %d", err);
			return err;
		}

		stats->n++;
		stats->sum += sample.mag;
		stats->sum_sq += (int64_t)sample.mag * sample.mag;
		k_msleep(MAX(1000 / CONFIG_ACCEL_TEST_ODR_HZ, 1));
	}

	return stats->n == 0 ? -EIO : 0;
}

static void run_policy(void)
{
	enum {
		ROOST,
		CANDIDATE,
		AWAKE,
	} state = ROOST;
	enum window_class cls = WINDOW_STILL;
	struct window_stats stats;
	uint32_t active_run = 0;
	uint32_t still_run = 0;
	uint32_t wakes = 0;
	uint32_t suppressed = 0;
	uint32_t false_wakes = 0;
	int64_t last_wake_ms = INT64_MIN / 2;
	int64_t roost_since_ms = k_uptime_get();
	bool immobile_flagged = false;
	uint32_t seen = (uint32_t)atomic_get(&motion_count);
	int64_t mean;
	int64_t var;
	int err;

	LOG_INF("POLICY dry run: idle var <= %d mg^2, active var >= %d mg^2, wake after %d "
		"ACTIVE window(s), sleep after %d STILL window(s), window %d ms",
		CONFIG_ACCEL_TEST_IDLE_VAR_MG2, CONFIG_ACCEL_TEST_ACTIVE_VAR_MG2,
		CONFIG_ACCEL_TEST_WAKE_CONFIRM_WINDOWS, CONFIG_ACCEL_TEST_SLEEP_CONFIRM_WINDOWS,
		CONFIG_ACCEL_TEST_WINDOW_MS);
	LOG_INF("[STATE] ROOST (waiting for any-motion interrupt)");

	while (!mode_change_pending()) {
		if (state == ROOST) {
			k_timeout_t wait = K_FOREVER;

			if (!immobile_flagged) {
				int64_t deadline = roost_since_ms +
						   (int64_t)CONFIG_ACCEL_TEST_IMMOBILE_SECONDS * 1000;
				int64_t left = deadline - k_uptime_get();

				wait = left > 0 ? K_MSEC(left) : K_NO_WAIT;
			}

			err = k_sem_take(&event_sem, wait);
			if (mode_change_pending()) {
				break;
			}
			if (err == -EAGAIN || err == -EBUSY) {
				LOG_WRN("WOULD FLAG IMMOBILE: no motion interrupt for %d s",
					CONFIG_ACCEL_TEST_IMMOBILE_SECONDS);
				immobile_flagged = true;
				continue;
			}

			uint32_t now_count = (uint32_t)atomic_get(&motion_count);

			if (now_count == seen) {
				continue;
			}
			seen = now_count;
			immobile_flagged = false;
			active_run = 0;
			still_run = 0;
			state = CANDIDATE;
			LOG_INF("[STATE] CANDIDATE (interrupt #%u, classifying windows)", now_count);
			continue;
		}

		err = sample_window(&stats);
		if (err == -ECANCELED) {
			break;
		}
		if (err != 0) {
			k_msleep(1000);
			continue;
		}

		cls = classify_window(&stats, cls, &mean, &var);
		LOG_INF("window n=%u mean=%d mg var=%d mg^2 -> %s", stats.n, (int)mean, (int)var,
			cls == WINDOW_ACTIVE ? "ACTIVE" : "STILL");

		if (cls == WINDOW_ACTIVE) {
			active_run++;
			still_run = 0;
		} else {
			still_run++;
			active_run = 0;
		}

		if (state == CANDIDATE) {
			if (cls == WINDOW_STILL) {
				false_wakes++;
				LOG_INF("[STATE] ROOST (false wake #%u: interrupt without sustained "
					"activity)", false_wakes);
				state = ROOST;
				roost_since_ms = k_uptime_get();
				(void)k_sem_take(&event_sem, K_NO_WAIT);
				seen = (uint32_t)atomic_get(&motion_count);
			} else if (active_run >= CONFIG_ACCEL_TEST_WAKE_CONFIRM_WINDOWS) {
				int64_t now_ms = k_uptime_get();

				if ((now_ms - last_wake_ms) <
				    (int64_t)CONFIG_ACCEL_TEST_MIN_WAKE_INTERVAL_S * 1000) {
					suppressed++;
					LOG_INF("WOULD WAKE suppressed (min interval %d s, "
						"suppressed=%u)",
						CONFIG_ACCEL_TEST_MIN_WAKE_INTERVAL_S, suppressed);
				} else {
					wakes++;
					last_wake_ms = now_ms;
					LOG_INF("WOULD WAKE #%u (GNSS/LTE would start here)", wakes);
				}
				state = AWAKE;
				still_run = 0;
				led_set(true);
				LOG_INF("[STATE] AWAKE");
			}
		} else if (still_run >= CONFIG_ACCEL_TEST_SLEEP_CONFIRM_WINDOWS) {
			LOG_INF("WOULD SLEEP (wakes=%u suppressed=%u false=%u)", wakes, suppressed,
				false_wakes);
			led_set(false);
			state = ROOST;
			roost_since_ms = k_uptime_get();
			(void)k_sem_take(&event_sem, K_NO_WAIT);
			seen = (uint32_t)atomic_get(&motion_count);
			LOG_INF("[STATE] ROOST (waiting for any-motion interrupt)");
		}
	}

	led_set(false);
}

/* ---- Entry point ---------------------------------------------------------- */

int main(void)
{
	enum test_mode mode = CONFIG_ACCEL_TEST_DEFAULT_MODE;
	int err;

	LOG_INF("Accelerometer awake test (no modem, no LTE, no MQTT)");

	err = peripherals_init();
	if (err != 0) {
		return err;
	}

	err = accel_configure();
	if (err != 0) {
		return err;
	}

	while (true) {
		atomic_set(&mode_advance, 0);
		(void)k_sem_take(&event_sem, K_NO_WAIT);

		LOG_INF("MODE %d/%d: %s", mode + 1, MODE_COUNT, mode_names[mode]);
		led_blink(mode + 1, 100, 150);

		err = motion_arm(mode != MODE_STREAM);
		if (err != 0) {
			LOG_ERR("Cannot enter mode %s; staying idle", mode_names[mode]);
			(void)k_sem_take(&event_sem, K_FOREVER);
			mode = (mode + 1) % MODE_COUNT;
			continue;
		}

		switch (mode) {
		case MODE_STREAM:
			run_stream();
			break;
		case MODE_INT_TEST:
			run_int_test();
			break;
		case MODE_POLICY:
			run_policy();
			break;
		default:
			break;
		}

		mode = (mode + 1) % MODE_COUNT;
	}

	return 0;
}
