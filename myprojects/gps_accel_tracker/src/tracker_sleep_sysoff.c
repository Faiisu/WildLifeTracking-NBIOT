/*
 * Copyright (c) 2026 Cellular Asset Tracker Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * Sleep backend 2: nRF9160 System OFF (sys_poweroff()).
 * Shuts down the modem cleanly, arms LIS2DH12 any-motion on INT1 (P0.29) and
 * optional MODE button (sw0, P0.12), suspends console UART if active, and
 * powers off the SoC. Unsent GPS fixes survive cold boots in NVS flash.
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/logging/log_ctrl.h>
#include <zephyr/pm/device.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/poweroff.h>

#include "tracker_accel.h"
#include "tracker_modem.h"
#include "tracker_sleep.h"

LOG_MODULE_REGISTER(tracker_sleep_sysoff, LOG_LEVEL_INF);

#define BUTTON_DEBOUNCE_MS 300
/* Longest wait for MODE to be released before sleeping without it. */
#define BUTTON_RELEASE_TIMEOUT_MS 5000
/* Attempts to arm the motion wake before reporting a failure to main(). */
#define MOTION_ARM_ATTEMPTS 3

static atomic_t button_pending;

#if defined(CONFIG_TRACKER_BUTTON_WAKEUP) && DT_NODE_HAS_STATUS(DT_ALIAS(sw0), okay)
static const struct gpio_dt_spec wake_button = GPIO_DT_SPEC_GET(DT_ALIAS(sw0), gpios);
static struct gpio_callback wake_button_cb;
static int64_t last_button_ms;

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
	atomic_set(&button_pending, 1);
}

static bool init_button_and_check_pressed(void)
{
	bool pressed = false;
	int err;

	if (!gpio_is_ready_dt(&wake_button)) {
		LOG_WRN("Wake button sw0 GPIO not ready");
		return false;
	}

	err = gpio_pin_configure_dt(&wake_button, GPIO_INPUT);
	if (err != 0) {
		LOG_WRN("Failed to configure sw0 as input: %d", err);
		return false;
	}

	pressed = (gpio_pin_get_dt(&wake_button) > 0);

	err = gpio_pin_interrupt_configure_dt(&wake_button, GPIO_INT_EDGE_TO_ACTIVE);
	if (err == 0) {
		gpio_init_callback(&wake_button_cb, mode_button_isr, BIT(wake_button.pin));
		(void)gpio_add_callback(wake_button.port, &wake_button_cb);
	}

	return pressed;
}

/*
 * Prepare sw0 as a wake source. Returns -EBUSY when MODE is still held after
 * the bounded wait: a stuck button must not keep the tracker awake, and arming
 * it would wake the board at once. Level sense is enabled later, by the caller.
 */
static int prepare_button_wakeup(void)
{
	const int64_t deadline = k_uptime_get() + BUTTON_RELEASE_TIMEOUT_MS;
	int err;

	if (!gpio_is_ready_dt(&wake_button)) {
		LOG_ERR("Wake button sw0 GPIO not ready");
		return -ENODEV;
	}

	(void)gpio_remove_callback(wake_button.port, &wake_button_cb);
	err = gpio_pin_configure_dt(&wake_button, GPIO_INPUT);
	if (err != 0) {
		LOG_ERR("Failed to configure sw0 as input: %d", err);
		return err;
	}

	/* Drop the runtime edge interrupt; a held button is then left disabled. */
	err = gpio_pin_interrupt_configure_dt(&wake_button, GPIO_INT_DISABLE);
	if (err != 0) {
		LOG_ERR("Failed to disable the sw0 edge interrupt: %d", err);
		return err;
	}

	while (gpio_pin_get_dt(&wake_button) > 0) {
		if (k_uptime_get() >= deadline) {
			return -EBUSY;
		}
		k_msleep(100);
	}

	return 0;
}

static int enable_button_sense(void)
{
	return gpio_pin_interrupt_configure_dt(&wake_button, GPIO_INT_LEVEL_ACTIVE);
}
#else
static bool init_button_and_check_pressed(void)
{
	return false;
}

static int prepare_button_wakeup(void)
{
	return -ENOTSUP;
}

static int enable_button_sense(void)
{
	return -ENOTSUP;
}
#endif

static void suspend_external_flash(void)
{
#if DT_NODE_HAS_STATUS(DT_NODELABEL(w25q32jv), okay) && \
	defined(CONFIG_PM_DEVICE) && defined(CONFIG_SPI_NOR)
	const struct device *flash_dev = DEVICE_DT_GET(DT_NODELABEL(w25q32jv));

	if (device_is_ready(flash_dev)) {
		int err = pm_device_action_run(flash_dev, PM_DEVICE_ACTION_SUSPEND);

		if (err == 0 || err == -EALREADY) {
			LOG_INF("External flash suspended (Deep Power-Down)");
		} else {
			LOG_WRN("Failed to suspend external flash: %d", err);
		}
	}
#endif
}

static void suspend_console_uart(void)
{
#if DT_HAS_CHOSEN(zephyr_console) && defined(CONFIG_SERIAL) && defined(CONFIG_PM_DEVICE)
	const struct device *uart = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));

	if (device_is_ready(uart)) {
		(void)pm_device_action_run(uart, PM_DEVICE_ACTION_SUSPEND);
	}
#endif
}

static void flush_logs_for_poweroff(void)
{
	if (IS_ENABLED(CONFIG_LOG)) {
		while (LOG_PROCESS()) {
		}
		k_msleep(100);
	}
}

void tracker_sleep_boot_init(bool *woke_from_motion, bool *woke_from_button)
{
	uint32_t reset_cause = 0;
	bool btn_held = init_button_and_check_pressed();
	bool low_power_wake = false;
	int err;

	if (woke_from_motion != NULL) {
		*woke_from_motion = false;
	}
	if (woke_from_button != NULL) {
		*woke_from_button = false;
	}

	suspend_external_flash();

	err = hwinfo_get_reset_cause(&reset_cause);
	if (err == 0) {
		low_power_wake = (reset_cause & RESET_LOW_POWER_WAKE) != 0U;
		if (low_power_wake) {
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
		(void)hwinfo_clear_reset_cause();
	}

	if (low_power_wake) {
		if (btn_held) {
			if (woke_from_button != NULL) {
				*woke_from_button = true;
			}
			LOG_INF("System OFF wake source: MODE button (sw0)");
		} else {
			if (woke_from_motion != NULL) {
				*woke_from_motion = true;
			}
			LOG_INF("System OFF wake source: LIS2DH12 any-motion (INT1)");
		}
	}
}

void tracker_sleep_notify_motion(void)
{
	/* System OFF wakes via GPIO DETECT cold boot, not runtime ISR. */
}

bool tracker_sleep_take_button_press(void)
{
	return atomic_cas(&button_pending, 1, 0);
}

int tracker_sleep_roost_wait(k_timeout_t max_wait,
			     bool *woke_from_motion,
			     bool *woke_from_button)
{
	int accel_err = -EIO;
	int btn_err;
	unsigned int key;

	ARG_UNUSED(max_wait);
	if (woke_from_motion != NULL) {
		*woke_from_motion = false;
	}
	if (woke_from_button != NULL) {
		*woke_from_button = false;
	}

	tracker_modem_shutdown();

	/* Wait for MODE first, so that the motion wake is armed last. */
	btn_err = prepare_button_wakeup();
	if (btn_err == -EBUSY) {
		LOG_WRN("MODE still held after %d ms; sleeping with the motion wake only",
			BUTTON_RELEASE_TIMEOUT_MS);
	} else if (btn_err != 0 && btn_err != -ENOTSUP) {
		LOG_ERR("MODE button wake-up not available (%d)", btn_err);
	}

	for (int attempt = 1; attempt <= MOTION_ARM_ATTEMPTS; attempt++) {
		accel_err = tracker_accel_prepare_sysoff_wakeup();
		if (accel_err == 0) {
			break;
		}
		LOG_ERR("Motion wake not armed: %d (attempt %d of %d)", accel_err, attempt,
			MOTION_ARM_ATTEMPTS);
		k_msleep(100);
	}
	if (accel_err != 0) {
		/* MODE alone is not enough: nobody may be there to press it. */
		return accel_err;
	}

	LOG_INF("[ROOST] Entering nRF9160 System OFF (uptime %lld ms)...",
		(long long)k_uptime_get());
	flush_logs_for_poweroff();
	suspend_console_uart();

	/*
	 * Enable level sense with interrupts locked: the sensor driver can then not
	 * disable it again, and an active pin wakes the board from System OFF.
	 */
	key = irq_lock();
	accel_err = tracker_accel_enable_sysoff_sense();
	if (accel_err == 0) {
		if (btn_err == 0) {
			(void)enable_button_sense();
		}
		sys_poweroff();
	}
	irq_unlock(key);

	LOG_ERR("Failed to enable INT1 level sense: %d", accel_err);
	return accel_err;
}
