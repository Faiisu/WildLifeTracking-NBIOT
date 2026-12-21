/*
 * Copyright (c) 2026 Cellular Asset Tracker Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * Sleep backend 1: System ON Idle.
 * Radios stay deactivated while the CPU sleeps on a semaphore waiting for a
 * LIS2DH12 any-motion interrupt (INT1, P0.29), MODE button (sw0, P0.12), or
 * the next scheduled LTE report. RAM (and the adaptive-stride backlog) is preserved.
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/pm/device.h>
#include <zephyr/sys/atomic.h>

#include "tracker_accel.h"
#include "tracker_modem.h"
#include "tracker_sleep.h"

LOG_MODULE_REGISTER(tracker_sleep_idle, LOG_LEVEL_INF);

#define BUTTON_DEBOUNCE_MS 300

static K_SEM_DEFINE(wake_sem, 0, 1);
static atomic_t motion_pending;
static atomic_t button_pending;

#if defined(CONFIG_TRACKER_BUTTON_WAKEUP) && DT_NODE_HAS_STATUS(DT_ALIAS(sw0), okay)
static const struct gpio_dt_spec mode_button = GPIO_DT_SPEC_GET(DT_ALIAS(sw0), gpios);
static struct gpio_callback mode_button_cb;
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
	k_sem_give(&wake_sem);
}

static void init_mode_button(void)
{
	int err;

	if (!gpio_is_ready_dt(&mode_button)) {
		LOG_WRN("MODE button sw0 GPIO not ready");
		return;
	}
	err = gpio_pin_configure_dt(&mode_button, GPIO_INPUT);
	if (err != 0) {
		LOG_WRN("Failed to configure sw0 as input: %d", err);
		return;
	}
	err = gpio_pin_interrupt_configure_dt(&mode_button, GPIO_INT_EDGE_TO_ACTIVE);
	if (err != 0) {
		LOG_WRN("Failed to configure sw0 interrupt: %d", err);
		return;
	}
	gpio_init_callback(&mode_button_cb, mode_button_isr, BIT(mode_button.pin));
	err = gpio_add_callback(mode_button.port, &mode_button_cb);
	if (err != 0) {
		LOG_WRN("Failed to add sw0 callback: %d", err);
		return;
	}

	LOG_INF("MODE button sw0 (P0.%d) ready for System ON Idle wake", mode_button.pin);
}
#else
static void init_mode_button(void)
{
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

static void log_reset_cause(void)
{
	uint32_t reset_cause = 0;
	int err = hwinfo_get_reset_cause(&reset_cause);

	if (err != 0) {
		return;
	}

	LOG_INF("Reset cause: 0x%08x (sleep backend: System ON Idle)", reset_cause);
	(void)hwinfo_clear_reset_cause();
}

void tracker_sleep_boot_init(bool *woke_from_motion, bool *woke_from_button)
{
	if (woke_from_motion != NULL) {
		*woke_from_motion = false;
	}
	if (woke_from_button != NULL) {
		*woke_from_button = false;
	}

	suspend_external_flash();
	log_reset_cause();
	init_mode_button();
}

void tracker_sleep_notify_motion(void)
{
	atomic_set(&motion_pending, 1);
	k_sem_give(&wake_sem);
}

bool tracker_sleep_take_button_press(void)
{
	return atomic_cas(&button_pending, 1, 0);
}

int tracker_sleep_roost_wait(k_timeout_t max_wait,
			     bool *woke_from_motion,
			     bool *woke_from_button)
{
	int err;

	if (woke_from_motion != NULL) {
		*woke_from_motion = false;
	}
	if (woke_from_button != NULL) {
		*woke_from_button = false;
	}

	tracker_modem_ensure_radios_off();

	atomic_clear(&motion_pending);
	k_sem_reset(&wake_sem);

	err = tracker_accel_arm_motion(true);
	if (err != 0) {
		LOG_ERR("Failed to arm motion trigger in ROOST: %d", err);
		return err;
	}

	LOG_INF("[ROOST] System ON Idle: waiting for LIS2DH12 motion%s...",
		IS_ENABLED(CONFIG_TRACKER_BUTTON_WAKEUP) ? " or MODE button" : "");

	/* If MODE was already pressed right before sleeping, handle it immediately. */
	if (atomic_cas(&button_pending, 1, 0)) {
		(void)tracker_accel_arm_motion(false);
		if (woke_from_button != NULL) {
			*woke_from_button = true;
		}
		return 0;
	}

	err = k_sem_take(&wake_sem, max_wait);
	(void)tracker_accel_arm_motion(false);

	if (err == -EAGAIN || err == -EBUSY) {
		return -EAGAIN;
	}

	if (atomic_cas(&button_pending, 1, 0)) {
		if (woke_from_button != NULL) {
			*woke_from_button = true;
		}
	}
	if (atomic_cas(&motion_pending, 1, 0)) {
		if (woke_from_motion != NULL) {
			*woke_from_motion = true;
		}
	}

	return 0;
}
