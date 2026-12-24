#!/usr/bin/env python3
"""Run tracker_power.c on the host and check its System OFF arming decisions.

Both System OFF trackers keep their own copy of the module; each copy is tested.
"""
from pathlib import Path
import subprocess
import tempfile

GPS_APP = Path(__file__).resolve().parents[1]
LTE_APP = GPS_APP.parents[1] / 'lte_mqtt_tracker'

HEADERS = '''
#pragma once
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#define FUNC_NORETURN __attribute__((noreturn))
#define CODE_UNREACHABLE __builtin_unreachable()
#define BIT(n) (1U << (n))
#define IS_ENABLED(x) 0
#define LOG_PROCESS() 0
#define LOG_MODULE_REGISTER(...)
#define LOG_INF(...) ((void)0)
#define LOG_WRN(...) ((void)0)
#define LOG_ERR(...) ((void)0)
#define LOG_LEVEL_INF 0
#define DT_ALIAS(x) x
#define DT_NODELABEL(x) x
#define DT_NODE_HAS_STATUS(x, y) 1
#define DT_HAS_CHOSEN(x) 0
#define K_MSEC(x) (x)
#define K_SECONDS(x) ((x) * 1000LL)
#define RESET_LOW_POWER_WAKE 1U
#define RESET_DEBUG 2U
#define RESET_PIN 4U
#define RESET_POR 8U
#define SYS_REBOOT_COLD 1
#define GPIO_INPUT 1
#define GPIO_INT_LEVEL_ACTIVE 2
struct i2c_dt_spec { const void *bus; };
struct gpio_dt_spec { int pin; };
#define I2C_DT_SPEC_GET(x) { 0 }
#define GPIO_DT_SPEC_GET(node, prop) { node }
#define accel0 29
#define sw0 12
#define irq_gpios 0
#define gpios 0
int i2c_reg_write_byte_dt(const struct i2c_dt_spec *s, uint8_t reg, uint8_t val);
int i2c_reg_read_byte_dt(const struct i2c_dt_spec *s, uint8_t reg, uint8_t *val);
int i2c_recover_bus(const void *bus);
bool i2c_is_ready_dt(const struct i2c_dt_spec *s);
bool gpio_is_ready_dt(const struct gpio_dt_spec *s);
int gpio_pin_configure_dt(const struct gpio_dt_spec *s, int flags);
int gpio_pin_get_dt(const struct gpio_dt_spec *s);
int gpio_pin_interrupt_configure_dt(const struct gpio_dt_spec *s, int flags);
int hwinfo_get_reset_cause(uint32_t *cause);
int hwinfo_clear_reset_cause(void);
int64_t k_uptime_get(void);
void k_sleep(int64_t ms);
unsigned int irq_lock(void);
void irq_unlock(unsigned int key);
FUNC_NORETURN void sys_poweroff(void);
FUNC_NORETURN void sys_reboot(int type);
'''

TEST = r'''
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include "tracker_power.c"

#define CHECK(c) do { if (!(c)) { \
	printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)

enum { NONE, POWEROFF, REBOOT };
static jmp_buf done;
static uint8_t regs[128];
static int64_t now;
static int fail_i2c, recoveries, locked, outcome;
static int fail_sense, sense_unlocked, int1_sense, button_sense, int1_level;
static int64_t button_release_ms;
static uint32_t cause;

int i2c_reg_write_byte_dt(const struct i2c_dt_spec *s, uint8_t r, uint8_t v)
{ (void)s; if (fail_i2c > 0) { fail_i2c--; return -EIO; } regs[r] = v; return 0; }
int i2c_reg_read_byte_dt(const struct i2c_dt_spec *s, uint8_t r, uint8_t *v)
{ (void)s; if (fail_i2c > 0) { fail_i2c--; return -EIO; } *v = regs[r]; return 0; }
int i2c_recover_bus(const void *b) { (void)b; recoveries++; return 0; }
bool i2c_is_ready_dt(const struct i2c_dt_spec *s) { (void)s; return true; }
bool gpio_is_ready_dt(const struct gpio_dt_spec *s) { (void)s; return true; }
int gpio_pin_configure_dt(const struct gpio_dt_spec *s, int f) { (void)s; (void)f; return 0; }
int gpio_pin_get_dt(const struct gpio_dt_spec *s)
{ return s->pin == sw0 ? now < button_release_ms : int1_level; }
int gpio_pin_interrupt_configure_dt(const struct gpio_dt_spec *s, int f)
{
	(void)f;
	if (!locked) { sense_unlocked++; }
	if (s->pin == sw0) { button_sense++; return 0; }
	if (fail_sense) { return -EIO; }
	int1_sense++;
	return 0;
}
int hwinfo_get_reset_cause(uint32_t *c) { *c = cause; return 0; }
int hwinfo_clear_reset_cause(void) { return 0; }
int64_t k_uptime_get(void) { return now; }
void k_sleep(int64_t ms) { now += ms; }
unsigned int irq_lock(void) { locked = 1; return 0; }
void irq_unlock(unsigned int k) { (void)k; locked = 0; }
void sys_poweroff(void) { outcome = POWEROFF; longjmp(done, 1); }
void sys_reboot(int t) { (void)t; outcome = REBOOT; longjmp(done, 1); }

static void reset_mocks(void)
{
	memset(regs, 0, sizeof(regs));
	regs[LIS2DH12_REG_WHO_AM_I] = LIS2DH12_WHO_AM_I_VAL;
	now = 1000;
	fail_i2c = recoveries = locked = outcome = 0;
	fail_sense = sense_unlocked = int1_sense = button_sense = int1_level = 0;
	button_release_ms = 0;
	cause = 0;
}

static void enter(uint16_t seconds)
{ if (setjmp(done) == 0) { tracker_power_enter_system_off(seconds); } }

int main(void)
{
	reset_mocks();
	enter(60);
	CHECK(outcome == POWEROFF && int1_sense == 1 && button_sense == 1);
	CHECK(sense_unlocked == 0);
	CHECK(regs[LIS2DH12_REG_FIFO_CTRL] == (LIS2DH12_FIFO_MODE | 29));
	CHECK(regs[LIS2DH12_REG_TIME_WINDOW] == 30);

	/* One transient I2C error: recover the bus and still use the timer. */
	reset_mocks();
	fail_i2c = 1;
	enter(60);
	CHECK(outcome == POWEROFF && int1_sense == 1 && recoveries == 1);

	/* The timer never arms: MODE alone must not lead to System OFF. */
	reset_mocks();
	fail_i2c = 1000000;
	enter(60);
	CHECK(outcome == REBOOT && button_sense == 0 && now >= 61000);

	/* INT1 stuck high is a failed timer as well. */
	reset_mocks();
	int1_level = 1;
	enter(60);
	CHECK(outcome == REBOOT);

	/* GPIO sense failure: interrupts are unlocked before the fallback sleep. */
	reset_mocks();
	fail_sense = 1;
	enter(60);
	CHECK(outcome == REBOOT && locked == 0);

	/* A short press is waited out; a stuck MODE is left out after 5 s. */
	reset_mocks();
	button_release_ms = 2000;
	enter(60);
	CHECK(outcome == POWEROFF && button_sense == 1);
	reset_mocks();
	button_release_ms = INT64_MAX;
	enter(60);
	CHECK(outcome == POWEROFF && int1_sense == 1 && button_sense == 0 && now < 7000);

	/* An intermediate hop goes straight back to sleep; the last one returns. */
	reset_mocks();
	cause = RESET_LOW_POWER_WAKE;
	regs[LIS2DH12_REG_CLICK_THS] = SLEEP_HOP_MAGIC;
	regs[LIS2DH12_REG_TIME_WINDOW] = 30;
	int1_level = 1;
	if (setjmp(done) == 0) { tracker_power_boot_or_continue_sleep(); }
	CHECK(outcome == REBOOT); /* The mock INT1 never drops. */
	reset_mocks();
	cause = RESET_LOW_POWER_WAKE;
	int1_level = 1;
	if (setjmp(done) == 0) { tracker_power_boot_or_continue_sleep(); }
	CHECK(outcome == NONE);
	return 0;
}
'''

INCLUDES = [
    'device', 'devicetree', 'drivers/gpio', 'drivers/hwinfo', 'drivers/i2c', 'irq',
    'kernel', 'logging/log', 'logging/log_ctrl', 'pm/device', 'sys/poweroff',
    'sys/reboot', 'sys/util', 'toolchain',
]

for app in (GPS_APP, LTE_APP):
    with tempfile.TemporaryDirectory(prefix='tracker-power-test-') as tmp:
        root = Path(tmp)
        (root / 'mock.h').write_text(HEADERS)
        for name in INCLUDES:
            header = root / 'zephyr' / f'{name}.h'
            header.parent.mkdir(parents=True, exist_ok=True)
            header.write_text('#include "mock.h"\n')
        (root / 'test.c').write_text(TEST)
        subprocess.run([
            'cc', '-std=gnu11', '-Wall', '-Wextra', '-Werror',
            '-DCONFIG_TRACKER_BUTTON_WAKEUP=1', '-I', str(root), '-I', str(app / 'src'),
            str(root / 'test.c'), '-o', str(root / 'test'),
        ], check=True)
        subprocess.run([str(root / 'test')], check=True)
    print(f'PASS {app.name}: timer retry, no button-only sleep, stuck MODE, locked arming, hops')
