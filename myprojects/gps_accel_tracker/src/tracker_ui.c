/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 * Copyright (c) 2026 Cellular Asset Tracker Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#if defined(CONFIG_STARTUP_LED)
#include <zephyr/drivers/gpio.h>
#endif
#if IS_ENABLED(CONFIG_ENABLE_LEDS)
#include <dk_buttons_and_leds.h>
#endif

#include "tracker_ui.h"

LOG_MODULE_REGISTER(tracker_ui, LOG_LEVEL_INF);

#if defined(CONFIG_STARTUP_LED)
#define STARTUP_LED_NODE DT_ALIAS(led0)

#if !DT_NODE_HAS_STATUS(STARTUP_LED_NODE, okay)
#error "CONFIG_STARTUP_LED requires a ready led0 devicetree alias"
#endif

static const struct gpio_dt_spec startup_led = GPIO_DT_SPEC_GET(STARTUP_LED_NODE, gpios);
static struct k_work_delayable working_led_work;
static bool working_led_ready;

/* Fast blink that fills RUN_SIGNAL_MS: the "in operation" signal. */
#define RUN_SIGNAL_MS   1000
#define RUN_INTERVAL_MS 100

struct led_pattern {
	unsigned int blinks;
	int interval_ms;
	bool repeat;
};

static const struct led_pattern patterns[] = {
	[TRACKER_UI_IDLE] = { 0 },
	[TRACKER_UI_RUN] = { RUN_SIGNAL_MS / (2 * RUN_INTERVAL_MS), RUN_INTERVAL_MS, false },
	[TRACKER_UI_LTE] = { 2, CONFIG_WORKING_LED_BLINK_INTERVAL_MS, true },
	[TRACKER_UI_GNSS] = { 3, CONFIG_WORKING_LED_BLINK_INTERVAL_MS, true },
	[TRACKER_UI_AWAKE] = { 1, CONFIG_WORKING_LED_BLINK_INTERVAL_MS, true },
};

/* Written by tracker_ui_set_state() only while working_led_work is cancelled. */
static const struct led_pattern *pattern = &patterns[TRACKER_UI_IDLE];
static unsigned int completed_blinks;
static bool led_on;

static void working_led_blink_handler(struct k_work *work)
{
	int delay_ms = pattern->interval_ms;
	int err;

	ARG_UNUSED(work);

	led_on = !led_on;
	err = gpio_pin_set_dt(&startup_led, led_on);
	if (err != 0) {
		LOG_ERR("Failed to update status LED: %d", err);
		return;
	}

	if (!led_on && ++completed_blinks == pattern->blinks) {
		if (!pattern->repeat) {
			return;
		}
		completed_blinks = 0;
		delay_ms = CONFIG_WORKING_LED_GROUP_PAUSE_MS;
	}

	err = k_work_reschedule(&working_led_work, K_MSEC(delay_ms));
	if (err < 0) {
		LOG_ERR("Failed to reschedule status LED: %d", err);
	}
}

static void working_led_show(enum tracker_ui_state state)
{
	struct k_work_sync sync;
	int err;

	if (pattern == &patterns[state] && pattern->repeat) {
		return;
	}

	(void)k_work_cancel_delayable_sync(&working_led_work, &sync);
	pattern = &patterns[state];
	completed_blinks = 0;
	led_on = false;
	err = gpio_pin_set_dt(&startup_led, 0);
	if (err != 0) {
		LOG_ERR("Failed to turn off status LED: %d", err);
		return;
	}
	if (pattern->blinks == 0U) {
		return;
	}

	err = k_work_reschedule(&working_led_work, K_NO_WAIT);
	if (err < 0) {
		LOG_ERR("Failed to schedule status LED: %d", err);
		return;
	}
	if (!pattern->repeat) {
		/* Let a one-shot signal finish before the radio work starts. */
		k_msleep(2 * pattern->blinks * pattern->interval_ms);
	}
}

static int working_led_start(void)
{
	int err;

	if (!gpio_is_ready_dt(&startup_led)) {
		return -ENODEV;
	}

	err = gpio_pin_configure_dt(&startup_led, GPIO_OUTPUT_INACTIVE);
	if (err != 0) {
		return err;
	}

	k_work_init_delayable(&working_led_work, working_led_blink_handler);
	working_led_ready = true;
	return 0;
}
#endif

int tracker_ui_init(void)
{
#if defined(CONFIG_STARTUP_LED) || defined(CONFIG_ENABLE_LEDS)
	int err;
#endif

#if defined(CONFIG_STARTUP_LED)
	err = working_led_start();
	if (err != 0) {
		return err;
	}
#endif

#if IS_ENABLED(CONFIG_ENABLE_LEDS)
	err = dk_leds_init();
	if (err != 0) {
		LOG_ERR("Failed to initialize DK status LEDs: %d", err);
		return err;
	}
#endif

	return 0;
}

void tracker_ui_set_state(enum tracker_ui_state state)
{
#if defined(CONFIG_STARTUP_LED)
	if (working_led_ready) {
		working_led_show(state);
	}
#endif
#if IS_ENABLED(CONFIG_ENABLE_LEDS)
	(void)dk_set_leds(0);
	switch (state) {
	case TRACKER_UI_GNSS:
		(void)dk_set_led_on(DK_LED2);
		break;
	case TRACKER_UI_LTE:
		(void)dk_set_led_on(DK_LED1);
		break;
	case TRACKER_UI_RUN:
	case TRACKER_UI_AWAKE:
		(void)dk_set_led_on(DK_LED3);
		break;
	case TRACKER_UI_IDLE:
		break;
	}
#else
	ARG_UNUSED(state);
#endif
}
