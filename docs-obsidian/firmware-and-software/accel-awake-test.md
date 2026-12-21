---
title: Accelerometer Awake Test Firmware
tags: [firmware, accelerometer, lis2dh12, wake-policy, test-firmware, nrf9160]
category: firmware
app_path: myprojects/experiments/accel_awake_test
status: active
updated: 2026-12-21
---

# Accelerometer Awake Test (`myprojects/experiments/accel_awake_test/`)

Awake-only test firmware for the on-board **LIS2DH12** accelerometer. It records XYZ data, checks the any-motion interrupt, and runs a dry run of the accelerometer half of the wake policy in [[adr/0007-activity-driven-wake-policy|ADR 0007]]. It has **no modem, LTE, or MQTT code**, publishes nothing, and logs over **SEGGER RTT only** (no UART).

**Hardware status:** builds for `sparkfun_thing_plus/nrf9160/ns` on NCS v3.3.0. Run on hardware by the user (reported 2026-12-04): board power 32.3-32.8 mW while awake, and state classification works on the bench; no logs archived ([Experiment 0007, run 001](../experiments/0007-accel-wake-policy/runs/run-001.md)). All thresholds are planned, untuned defaults.

## Modes

The `MODE` button (`sw0`) cycles the modes at run time. `CONFIG_ACCEL_TEST_DEFAULT_MODE` selects the mode at boot.

| Mode | Value | Purpose |
| :--- | :---: | :--- |
| `STREAM` | 0 | Prints XYZ and magnitude samples as CSV at the configured ODR, for recording data. |
| `INT_TEST` | 1 | Arms the any-motion interrupt on INT1 and logs each event. |
| `POLICY` | 2 | Dry run: classifies windows of `\|a\|` as still or active and logs the wake, sleep, and immobile decisions it would take. Drives no radio. |

Output format, LED patterns, and how to record and extract the CSV are in the app's [README](../../myprojects/experiments/accel_awake_test/README.md).

## Sensor and Pin Configuration

- **INT1 on `P0.29`:** `app.overlay` sets `anym-on-int1` (the SparkFun Thing Plus nRF9160 wires only INT1, `irq-gpios` on `gpio0` pin 29) and `disconnect-sdo-sa0-pull-up`.
- **Low-power 8-bit mode:** `CONFIG_LIS2DH_OPER_MODE_LOW_POWER=y` (lowest sensor current; coarser resolution than the 10-bit normal mode).
- **INT1 high-pass filter:** `CONFIG_LIS2DH_ACCEL_HP_FILTERS=y`, so gravity does not hold the any-motion comparator above the threshold.
- **Trigger mode:** `CONFIG_LIS2DH_TRIGGER_GLOBAL_THREAD=y` (`CONFIG_LIS2DH_TRIGGER_NONE` would compile out the slope attributes and the trigger API).
- **Logging:** `CONFIG_LOG_BACKEND_RTT=y` in drop mode, `CONFIG_SERIAL=n`; TF-M secure UART is disabled because UART1 shares peripheral instance 1 with `i2c1`.

## Key Kconfig Options

Defined in the app's `Kconfig`; `prj.conf` sets the same values as the Kconfig defaults.

| Option | Default | Meaning |
| :--- | :---: | :--- |
| `CONFIG_ACCEL_TEST_DEFAULT_MODE` | `0` (`STREAM`) | Mode at boot (`release.conf`: `1`, `INT_TEST`). |
| `CONFIG_ACCEL_TEST_ODR_HZ` | `10` | Output data rate in Hz. |
| `CONFIG_ACCEL_TEST_RANGE_G` | `4` | Full-scale range in g. |
| `CONFIG_ACCEL_TEST_MOTION_THRESHOLD_MS2` | `3` | Any-motion threshold in m/s^2. |
| `CONFIG_ACCEL_TEST_MOTION_DURATION_SAMPLES` | `1` | Consecutive samples above threshold to assert INT1. |
| `CONFIG_ACCEL_TEST_WINDOW_MS` | `2000` | `POLICY` classifier window length. |
| `CONFIG_ACCEL_TEST_IDLE_VAR_MG2` | `400` | Variance of `\|a\|` at or below which a window is still. |
| `CONFIG_ACCEL_TEST_ACTIVE_VAR_MG2` | `2500` | Variance of `\|a\|` at or above which a window is active. |
| `CONFIG_ACCEL_TEST_WAKE_CONFIRM_WINDOWS` | `2` | Active windows before a wake decision. |
| `CONFIG_ACCEL_TEST_SLEEP_CONFIRM_WINDOWS` | `3` | Still windows before a sleep decision. |
| `CONFIG_ACCEL_TEST_MIN_WAKE_INTERVAL_S` | `30` | Minimum seconds between wake decisions. |
| `CONFIG_ACCEL_TEST_IMMOBILE_SECONDS` | `600` | Seconds without a motion interrupt before an immobile flag (bench-scale value). |
| `CONFIG_ACCEL_TEST_LED` | `y` | Use `led0` for events and the selected mode (`release.conf`: `n`). |

`release.conf` is a power-measurement overlay: it also disables logging and RTT (`CONFIG_LOG=n`, `CONFIG_USE_SEGGER_RTT=n`) and boots into `INT_TEST`, which blocks on a semaphore between interrupts.

## Build

The only board target in `sample.yaml` is `sparkfun_thing_plus/nrf9160/ns`.

```bash
# Development build (RTT logging)
west build -p always -b sparkfun_thing_plus/nrf9160/ns \
  myprojects/experiments/accel_awake_test --sysbuild

# Power-measurement build (no RTT, no LED, boots into INT_TEST)
west build -p always -b sparkfun_thing_plus/nrf9160/ns \
  myprojects/experiments/accel_awake_test --sysbuild -- -DEXTRA_CONF_FILE=release.conf
```

## Related Notes
- [[experiments/0007-accel-wake-policy/README|Experiment 0007]]
- [[adr/0007-activity-driven-wake-policy|ADR 0007]]
- [[hardware/lis2dh12|LIS2DH12 Accelerometer]]
- [[firmware-and-software/README|Firmware and Software Catalog]]
