/*
 * Copyright (c) 2026 Cellular Asset Tracker Project
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/logging/log_ctrl.h>
#include <zephyr/pm/device.h>
#include <zephyr/sys/poweroff.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/sys/util.h>

#include "tracker_power.h"

LOG_MODULE_REGISTER(tracker_power, LOG_LEVEL_INF);

/*
 * LIS2DH12 registers used directly over I2C for the System OFF wake timer.
 * The Zephyr lis2dh driver does not expose the FIFO and resets CTRL1..CTRL6 at
 * boot, so this module drives the sensor directly over I2C.
 */
#define LIS2DH12_REG_WHO_AM_I     0x0F
#define LIS2DH12_WHO_AM_I_VAL     0x33
#define LIS2DH12_REG_CTRL0        0x1E
#define LIS2DH12_REG_CTRL1        0x20
#define LIS2DH12_REG_CTRL3        0x22
#define LIS2DH12_REG_CTRL5        0x24
#define LIS2DH12_REG_CTRL6        0x25
#define LIS2DH12_REG_FIFO_CTRL    0x2E
#define LIS2DH12_REG_INT1_CFG     0x30
#define LIS2DH12_REG_INT2_CFG     0x34
#define LIS2DH12_REG_CLICK_CFG    0x38
#define LIS2DH12_REG_CLICK_THS    0x3A
#define LIS2DH12_REG_TIME_LATENCY 0x3C
#define LIS2DH12_REG_TIME_WINDOW  0x3D

/* CTRL0: default bit 4 (0x10) plus SDO_PU_DISC (bit 7) to avoid pull-up leakage. */
#define LIS2DH12_CTRL0_SDO_PU_DISC 0x90
/* CTRL1: power-down (ODR=0). */
#define LIS2DH12_CTRL1_POWER_DOWN  0x00
/* CTRL1: ODR 1 Hz (0001), low-power mode (LPen), X/Y/Z enabled. */
#define LIS2DH12_CTRL1_1HZ_LP_XYZ  0x1F
/* CTRL3: I1_WTM routes the FIFO watermark to INT1. */
#define LIS2DH12_CTRL3_I1_WTM      BIT(2)
/* CTRL5: FIFO_EN. */
#define LIS2DH12_CTRL5_FIFO_EN     BIT(6)
/* FIFO_CTRL: FM = 00 bypass (empties the FIFO), 01 FIFO mode; FTH in [4:0]. */
#define LIS2DH12_FIFO_BYPASS       0x00
#define LIS2DH12_FIFO_MODE         0x40

/*
 * Multi-hop sleep state retained across nRF9160 System OFF in unused LIS2DH12
 * click registers (click detection is kept disabled via CLICK_CFG=0 and
 * CTRL3=I1_WTM). Magic keeps bit 7 clear (LIR_Click=0).
 */
#define SLEEP_HOP_MAGIC            0x5A
#define LIS2DH12_MIN_SLEEP_SECONDS 2U
#define LIS2DH12_MAX_SLEEP_SECONDS 32U
#define LIS2DH12_HOP_CHUNK_SECONDS 30U

/* Attempts to start the wake timer before falling back to System ON sleep. */
#define TIMER_ARM_ATTEMPTS         3
/* Longest wait for MODE to be released before sleeping without it. */
#define BUTTON_RELEASE_TIMEOUT_MS  5000

static const struct i2c_dt_spec accel_i2c = I2C_DT_SPEC_GET(DT_ALIAS(accel0));
static const struct gpio_dt_spec accel_irq = GPIO_DT_SPEC_GET(DT_ALIAS(accel0), irq_gpios);

#if defined(CONFIG_TRACKER_BUTTON_WAKEUP) && DT_NODE_HAS_STATUS(DT_ALIAS(sw0), okay)
static const struct gpio_dt_spec wake_button = GPIO_DT_SPEC_GET(DT_ALIAS(sw0), gpios);
#endif

static int accel_write(uint8_t reg, uint8_t val)
{
	int err = i2c_reg_write_byte_dt(&accel_i2c, reg, val);

	if (err != 0) {
		LOG_ERR("LIS2DH12 write 0x%02x=0x%02x failed: %d", reg, val, err);
	}
	return err;
}

static int accel_read(uint8_t reg, uint8_t *val)
{
	int err = i2c_reg_read_byte_dt(&accel_i2c, reg, val);

	if (err != 0) {
		LOG_ERR("LIS2DH12 read 0x%02x failed: %d", reg, err);
	}
	return err;
}

static int accel_verify_ready(void)
{
	uint8_t who = 0;
	int err;

	/* AN5005: LIS2DH12 requires 5 ms after power-on reset before I2C access. */
	if (k_uptime_get() < 10) {
		k_sleep(K_MSEC(5));
	}

	if (!i2c_is_ready_dt(&accel_i2c) || !gpio_is_ready_dt(&accel_irq)) {
		LOG_ERR("LIS2DH12 I2C bus or IRQ GPIO not ready");
		return -ENODEV;
	}

	err = accel_read(LIS2DH12_REG_WHO_AM_I, &who);
	if (err != 0 || who != LIS2DH12_WHO_AM_I_VAL) {
		LOG_ERR("LIS2DH12 not found (err %d, WHO_AM_I 0x%02x)", err, who);
		return (err != 0) ? err : -ENODEV;
	}

	return 0;
}

/*
 * Pick a FIFO chunk in [2, 32] seconds so any total sleep >= 2 s splits cleanly
 * without leaving a 1-second remainder (e.g. 60 s -> 30 s + 30 s).
 */
static uint8_t next_fifo_chunk_seconds(uint16_t remaining_s)
{
	if (remaining_s <= LIS2DH12_MAX_SLEEP_SECONDS) {
		return (remaining_s < LIS2DH12_MIN_SLEEP_SECONDS) ?
			LIS2DH12_MIN_SLEEP_SECONDS : (uint8_t)remaining_s;
	}
	if (remaining_s <= (LIS2DH12_HOP_CHUNK_SECONDS + LIS2DH12_MAX_SLEEP_SECONDS)) {
		return (uint8_t)(remaining_s / 2U);
	}
	return LIS2DH12_HOP_CHUNK_SECONDS;
}

static int accel_write_remaining_sleep(uint16_t remaining_s)
{
	uint8_t magic = (remaining_s > 0U) ? SLEEP_HOP_MAGIC : 0x00U;
	int err;

	err = accel_write(LIS2DH12_REG_CLICK_CFG, 0x00);
	err = err ? err : accel_write(LIS2DH12_REG_CLICK_THS, magic);
	err = err ? err : accel_write(LIS2DH12_REG_TIME_LATENCY, (uint8_t)(remaining_s >> 8));
	err = err ? err : accel_write(LIS2DH12_REG_TIME_WINDOW, (uint8_t)(remaining_s & 0xFFU));
	return err;
}

static int accel_read_remaining_sleep(uint16_t *remaining_s)
{
	uint8_t magic = 0;
	uint8_t hi = 0;
	uint8_t lo = 0;
	int err;

	err = accel_read(LIS2DH12_REG_CLICK_THS, &magic);
	if (err != 0) {
		return err;
	}
	if (magic != SLEEP_HOP_MAGIC) {
		*remaining_s = 0U;
		return 0;
	}

	err = accel_read(LIS2DH12_REG_TIME_LATENCY, &hi);
	err = err ? err : accel_read(LIS2DH12_REG_TIME_WINDOW, &lo);
	if (err != 0) {
		return err;
	}

	*remaining_s = ((uint16_t)hi << 8) | lo;
	return 0;
}

static void accel_disarm_and_power_down(void)
{
	int err = accel_verify_ready();

	if (err != 0) {
		return;
	}

	(void)accel_write(LIS2DH12_REG_CTRL0, LIS2DH12_CTRL0_SDO_PU_DISC);
	(void)accel_write(LIS2DH12_REG_INT1_CFG, 0x00);
	(void)accel_write(LIS2DH12_REG_INT2_CFG, 0x00);
	(void)accel_write(LIS2DH12_REG_CTRL3, 0x00);
	(void)accel_write(LIS2DH12_REG_CTRL5, 0x00);
	(void)accel_write(LIS2DH12_REG_CTRL6, 0x00);
	(void)accel_write(LIS2DH12_REG_FIFO_CTRL, LIS2DH12_FIFO_BYPASS);
	(void)accel_write(LIS2DH12_REG_CTRL1, LIS2DH12_CTRL1_POWER_DOWN);
	(void)accel_write_remaining_sleep(0U);
}

/*
 * Start the FIFO timer. INT1 level sense is enabled later, by the caller, so a
 * watermark reached before System OFF cannot trap the CPU in the GPIOTE ISR.
 */
static int start_accel_timer(uint16_t total_sleep_seconds)
{
	uint8_t chunk_s = next_fifo_chunk_seconds(total_sleep_seconds);
	uint16_t remaining_after = (total_sleep_seconds > chunk_s) ?
		(total_sleep_seconds - chunk_s) : 0U;
	uint8_t fth = (uint8_t)(chunk_s - 1U);
	int err;

	err = accel_verify_ready();
	if (err != 0) {
		return err;
	}

	/* Store remaining multi-hop seconds, disconnect SDO pull-up, arm 1 Hz FIFO WTM. */
	err = accel_write(LIS2DH12_REG_CTRL0, LIS2DH12_CTRL0_SDO_PU_DISC);
	err = err ? err : accel_write_remaining_sleep(remaining_after);
	err = err ? err : accel_write(LIS2DH12_REG_INT1_CFG, 0x00);
	err = err ? err : accel_write(LIS2DH12_REG_INT2_CFG, 0x00);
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

	LOG_INF("LIS2DH12 timer started on P0.%d: %u s chunk (%u s remaining after hop)",
		accel_irq.pin, chunk_s, remaining_after);
	return 0;
}

static int start_accel_timer_with_retries(uint16_t sleep_seconds)
{
	int err = -EIO;

	for (int attempt = 1; attempt <= TIMER_ARM_ATTEMPTS; attempt++) {
		err = start_accel_timer(sleep_seconds);
		if (err == 0) {
			return 0;
		}

		LOG_ERR("LIS2DH12 timer not started: %d (attempt %d of %d)", err, attempt,
			TIMER_ARM_ATTEMPTS);
		if (attempt < TIMER_ARM_ATTEMPTS) {
			int recover_err = i2c_recover_bus(accel_i2c.bus);

			if (recover_err != 0) {
				LOG_WRN("I2C bus recovery failed: %d", recover_err);
			}
			k_sleep(K_MSEC(50));
		}
	}

	return err;
}

/*
 * Prepare sw0 as a wake source. Returns -EBUSY when MODE is still held after
 * the bounded wait: a stuck button must not keep the tracker awake, and arming
 * it would wake the board at once. Level sense is enabled later, by the caller.
 */
static int prepare_button_wakeup(void)
{
#if defined(CONFIG_TRACKER_BUTTON_WAKEUP) && DT_NODE_HAS_STATUS(DT_ALIAS(sw0), okay)
	const int64_t deadline = k_uptime_get() + BUTTON_RELEASE_TIMEOUT_MS;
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

	while (gpio_pin_get_dt(&wake_button) > 0) {
		if (k_uptime_get() >= deadline) {
			return -EBUSY;
		}
		k_sleep(K_MSEC(100));
	}

	return 0;
#else
	return -ENOTSUP;
#endif
}

static int enable_button_sense(void)
{
#if defined(CONFIG_TRACKER_BUTTON_WAKEUP) && DT_NODE_HAS_STATUS(DT_ALIAS(sw0), okay)
	return gpio_pin_interrupt_configure_dt(&wake_button, GPIO_INT_LEVEL_ACTIVE);
#else
	return -ENOTSUP;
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

/*
 * Suspend the console UART right before System OFF when enabled so TX/RX pins
 * do not drive an unpowered USB serial bridge.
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

static void flush_logs_for_poweroff(void)
{
	if (IS_ENABLED(CONFIG_LOG)) {
		while (LOG_PROCESS()) {
		}
		k_sleep(K_MSEC(100));
	}
}

static uint32_t read_and_log_reset_cause(void)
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

void tracker_power_boot_or_continue_sleep(void)
{
	bool int1_high = false;
	uint32_t reset_cause;

	if (gpio_is_ready_dt(&accel_irq) &&
	    gpio_pin_configure_dt(&accel_irq, GPIO_INPUT) == 0) {
		int1_high = (gpio_pin_get_dt(&accel_irq) > 0);
	}

	suspend_external_flash();
	reset_cause = read_and_log_reset_cause();

	if ((reset_cause & RESET_LOW_POWER_WAKE) != 0U && int1_high) {
		uint16_t remaining_s = 0U;

		if (accel_verify_ready() == 0 &&
		    accel_read_remaining_sleep(&remaining_s) == 0 &&
		    remaining_s > 0U) {
			LOG_INF("System OFF timer hop: %u s remaining; returning to System OFF",
				remaining_s);
			tracker_power_enter_system_off(remaining_s);
		}
	}

	LOG_INF("Wake source: %s",
		((reset_cause & RESET_LOW_POWER_WAKE) != 0U) ?
		(int1_high ? "LIS2DH12 FIFO timer" : "MODE button (sw0)") :
		"cold boot / reset");
	accel_disarm_and_power_down();
}

/* Keep the reporting interval without the wake timer, then start a new cycle. */
static FUNC_NORETURN void sleep_system_on_and_reboot(uint16_t sleep_seconds)
{
	LOG_ERR("Wake timer unavailable; System ON sleep for %u s, then reboot", sleep_seconds);
	k_sleep(K_SECONDS(sleep_seconds));
	flush_logs_for_poweroff();
	sys_reboot(SYS_REBOOT_COLD);
	CODE_UNREACHABLE;
}

FUNC_NORETURN void tracker_power_enter_system_off(uint16_t sleep_seconds)
{
	unsigned int key;
	int btn_err;
	int err;

	/* Wait for MODE first, so that the wait does not use up the FIFO timer. */
	btn_err = prepare_button_wakeup();
	if (btn_err == -EBUSY) {
		LOG_WRN("MODE still held after %d ms; sleeping with the timer only",
			BUTTON_RELEASE_TIMEOUT_MS);
	} else if (btn_err != 0 && btn_err != -ENOTSUP) {
		LOG_ERR("MODE button wake-up not available (%d)", btn_err);
	}

	/* The button alone is not enough: nobody may be there to press it. */
	err = start_accel_timer_with_retries(sleep_seconds);
	if (err != 0) {
		sleep_system_on_and_reboot(sleep_seconds);
	}

	LOG_INF("Entering nRF9160 System OFF for %u s (uptime %lld ms)...",
		sleep_seconds, (long long)k_uptime_get());
	flush_logs_for_poweroff();
	suspend_console_uart();

	/*
	 * Level sense has no ISR that clears its source, so enable it with
	 * interrupts locked. An active pin then wakes the board from System OFF.
	 */
	key = irq_lock();
	err = gpio_pin_interrupt_configure_dt(&accel_irq, GPIO_INT_LEVEL_ACTIVE);
	if (err == 0) {
		if (btn_err == 0) {
			(void)enable_button_sense();
		}
		sys_poweroff();
	}
	irq_unlock(key);

	LOG_ERR("Failed to enable INT1 level sense: %d", err);
	sleep_system_on_and_reboot(sleep_seconds);
}
