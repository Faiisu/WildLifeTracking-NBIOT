# accel_awake_test

Awake-only test firmware for the on-board LIS2DH12 accelerometer. It has no
modem, LTE, or MQTT code. It exists to validate the wake policy proposed in
[ADR 0007](../../../docs-obsidian/adr/0007-activity-driven-wake-policy.md) with the
plan in [Experiment 0007](../../../docs-obsidian/experiments/0007-accel-wake-policy/README.md).

**Status:** builds for `sparkfun_thing_plus/nrf9160/ns` on NCS v3.3.0.
Run on hardware by the user (reported 2026-12-04): power measured, state
classification works on the bench
([Experiment 0007, run 001](../../../docs-obsidian/experiments/0007-accel-wake-policy/runs/run-001.md)).
All thresholds are planned defaults, not tuned values.

## Modes

The MODE button (`sw0`) cycles the modes. LED0 blinks 1, 2 or 3 times to show
the selected mode.

| Mode | Blinks | What it does |
| --- | --- | --- |
| `STREAM` | 1 | Prints `t_ms,x_mg,y_mg,z_mg,mag_mg` as CSV at the configured ODR. Use it to record data. |
| `INT_TEST` | 2 | Arms the any-motion interrupt (INT1, P0.29) and logs `MOTION #n` on each event, with one LED0 blink. |
| `POLICY` | 3 | Dry run. After an interrupt, classifies windows of `|a|` as STILL or ACTIVE and logs `WOULD WAKE`, `WOULD SLEEP`, false wakes, and `WOULD FLAG IMMOBILE`. LED0 stays on while "awake". |

`POLICY` covers the accelerometer part of ADR 0007 only. States that need GNSS
(`LANDED_CANDIDATE`, `SITE_CONFIRMED`) are out of scope for this app.

## Build

```sh
west build -p always -b sparkfun_thing_plus/nrf9160/ns myprojects/experiments/accel_awake_test --sysbuild
```

The workspace uses the NCS v3.3.0 toolchain bundle described in
`flash_gps_mqtt_tracker.sh`.

## Configuration

Tunables are in `Kconfig`, with defaults in `prj.conf`: ODR, range, motion
threshold and duration, window length, idle and active variance, confirmation
windows, minimum wake interval, and the immobile timeout.

`prj.conf` uses `CONFIG_LIS2DH_TRIGGER_GLOBAL_THREAD=y`. The driver compiles out
the slope attributes and trigger API under `CONFIG_LIS2DH_TRIGGER_NONE=y`, which
is what `sleep_mode_psm` and `sleep_mode_sys_off` currently use (`sleep_mode_sys_off`
writes the FIFO registers over I2C directly for its wake timer).

## Logic diagram

![Test modes and POLICY wake logic](docs/policy-logic.png)

Source: `docs/policy-logic.html` (exports: `docs/policy-logic.svg`, `docs/policy-logic.png`).

## Reading the output (J-Link RTT)

Both `printk` (the `STREAM` CSV) and `LOG_*` go to RTT channel 0. No UART is
used. The log backend is in drop mode, so the firmware never blocks when no
debugger is attached, but lines can be lost if the RTT buffer overflows.

View live output with the J-Link RTT Viewer (Device `NRF9160_XXAA`, interface
SWD, RTT control block auto-detect), or record to a file:

```sh
JLinkRTTLogger -Device NRF9160_XXAA -If SWD -Speed 4000 -RTTChannel 0 stream.log
```

Log lines start with a timestamp and level (`[00:00:01.234,000] <inf> ...`).
CSV rows start with the uptime in milliseconds, so extract them with:

```sh
grep -E '^[0-9]+,' stream.log > stream.csv
```

Keep the raw file, its checksum, and the effective configuration with the
experiment run record.

## Not verified

- INT1 reaching P0.29 with `anym-on-int1` on real hardware.
- Behavior of the interrupt at different thresholds.
- Anything about real vulture movement.
