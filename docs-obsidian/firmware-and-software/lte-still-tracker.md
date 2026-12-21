---
title: LTE Still Tracker Firmware
tags: [firmware, lte, gnss, accelerometer, lis2dh12, wake-policy, prototype, nrf9160]
category: firmware
app_path: myprojects/experiments/lte_still_tracker
status: prototype
updated: 2026-12-21
---

# LTE Still Tracker (`myprojects/experiments/lte_still_tracker/`)

Prototype tracker that implements [[adr/0008-lte-primary-activity-tracking|ADR 0008]]:
the LIS2DH12 any-motion interrupt drives the activity state, LTE cell reports are the
primary position source, and GNSS refines a confirmed daytime site or fills in
without LTE coverage. Reports use the
[[api-contract/mqtt-payload-schema|unified payload schema]] over MQTTS.

**Hardware status:** builds for `sparkfun_thing_plus/nrf9160/ns` on NCS v3.3.0, with
and without `release.conf`. **Not run on hardware.** No state transition, timer,
GNSS fix, LTE report, or power figure of this app has been observed. All
thresholds and intervals are planned, untuned defaults.

## States

| State | Enters when | Does |
| :--- | :--- | :--- |
| `ROOST` | Boot; or still at night when the site would be confirmed | Heartbeat LTE report only. |
| `TRANSIT` | `STILL_APP_MOVE_CONFIRM_WINDOWS` consecutive motion windows in a still state; or a refine fix faster than `STILL_APP_SOAR_SPEED_MS` | "departure" LTE report, then a "transit" report every `STILL_APP_TRANSIT_REPORT_INTERVAL_SECONDS`. |
| `LANDED` | No any-motion interrupt for `STILL_APP_STILL_SECONDS` in `TRANSIT` | "landing" LTE report. Waits `STILL_APP_SITE_CONFIRM_SECONDS`. |
| `SITE` | Still reached the confirmation time in daytime | One GNSS fix ("site fix"), then heartbeat only. Without a fix, keeps the landing LTE position. |

A motion window that does not reach the confirmation count leaves the state as it
is. `IMMOBILE` from ADR 0008 is **not implemented**.

## Motion detection

- The LIS2DH12 runs on its own at `STILL_APP_ODR_HZ` in 8-bit low-power mode, with
  the INT1 high-pass filter (`HPIS1`) and the any-motion comparator on INT1 (`P0.29`).
- An interrupt disarms the trigger for `STILL_APP_MOTION_HOLDOFF_SECONDS`, so
  flight wakes the CPU at most once per holdoff. An interrupt within one holdoff
  after re-arming counts as the next consecutive window.
- `app.overlay` puts `P0.29` in the GPIO `sense-edge-mask`, so the edge is detected
  with PORT/SENSE instead of a GPIOTE IN channel. The current saving is not measured.

## Radio and reporting

- The CPU stays in System ON idle and waits on a semaphore with a timeout. The
  modem stays offline (`CFUN=4`) between jobs.
- An LTE report activates LTE, waits up to `STILL_APP_LTE_CONNECT_TIMEOUT_SECONDS`
  for registration, measures the serving and up to `TRACKER_MAX_NEIGHBOR_CELLS`
  neighbor cells, publishes, flushes the backlog, and returns the modem offline.
- A GNSS fix first sets the modem offline (LTE off), then runs one single fix
  with `nrf_modem_gnss_fix_retry_set(STILL_APP_GNSS_TIMEOUT_SECONDS)`. The fix
  also sets the clock.
- Without LTE registration, a GNSS fallback fix runs at most every
  `STILL_APP_NO_COVERAGE_FIX_INTERVAL_SECONDS`, and the fix goes to the backlog.
- The backlog holds `STILL_APP_BACKLOG_SIZE` reports in RAM, drops the oldest when
  full, and is lost on reset. An entry leaves only after its QoS 1 `PUBACK`.
- Reports closer together than `STILL_APP_MIN_REPORT_INTERVAL_SECONDS` are delayed,
  not dropped. A landing report replaces a pending transit report.
- Daytime is local time between `STILL_APP_DAY_START_HOUR` and
  `STILL_APP_DAY_END_HOUR` at `STILL_APP_UTC_OFFSET_HOURS`. The time comes from the
  modem network time (NCS `date_time` library, no NTP) or the last GNSS fix. Unknown
  time counts as daytime.
- Topic `test/nrf91`, QoS 1, client ID from the IMEI
  ([[api-contract/README|API contract]]).

## Key Kconfig Options

Defined in the app's `Kconfig`; `prj.conf` sets the same values as the defaults.

| Option | Default | Meaning |
| :--- | ---: | :--- |
| `STILL_APP_STILL_SECONDS` | 120 | Quiet time after re-arming that counts as still |
| `STILL_APP_MOTION_HOLDOFF_SECONDS` | 30 | Interrupt disarmed after it fires |
| `STILL_APP_MOVE_CONFIRM_WINDOWS` | 2 | Consecutive motion windows that start `TRANSIT` |
| `STILL_APP_TRANSIT_REPORT_INTERVAL_SECONDS` | 600 | LTE report interval while moving |
| `STILL_APP_SITE_CONFIRM_SECONDS` | 900 | Still time after landing before the GNSS refine |
| `STILL_APP_HEARTBEAT_HOURS` | 12 | Report interval while still |
| `STILL_APP_MIN_REPORT_INTERVAL_SECONDS` | 120 | Minimum gap between scheduled reports |
| `STILL_APP_GNSS_SITE_REFINE` | y | GNSS fix at a confirmed daytime site |
| `STILL_APP_GNSS_TIMEOUT_SECONDS` | 300 | GNSS single-fix timeout (decided in ADR 0008) |
| `STILL_APP_SOAR_SPEED_MS` | 3 | Refine-fix speed (m/s) that means soaring |
| `STILL_APP_NO_COVERAGE_FIX_INTERVAL_SECONDS` | 1800 | Minimum gap between GNSS fallback fixes |
| `STILL_APP_BACKLOG_SIZE` | 20 | RAM backlog entries |
| `STILL_APP_UTC_OFFSET_HOURS` | 7 | Local time offset |
| `STILL_APP_DAY_START_HOUR` / `STILL_APP_DAY_END_HOUR` | 6 / 18 | Daytime window |
| `STILL_APP_ODR_HZ` / `STILL_APP_RANGE_G` | 10 / 4 | Accelerometer rate and range |
| `STILL_APP_MOTION_THRESHOLD_MS2` / `STILL_APP_MOTION_DURATION_SAMPLES` | 3 / 1 | Any-motion threshold and duration |
| `STILL_APP_LTE_CONNECT_TIMEOUT_SECONDS` / `STILL_APP_CELL_MEAS_TIMEOUT_SECONDS` | 60 / 30 | LTE timeouts |
| `STILL_APP_STATUS_LED` | y | LED0 on while the radio works (`n` in `release.conf`) |

## Untested and known limits

- Nothing above has run on hardware: state transitions, the holdoff and confirm
  logic, `CFUN=4` switching between LTE and GNSS, network time from the modem, the
  backlog, and MQTT delivery to `gps_monitoring`.
- Power in System ON idle with this app is not measured; the board's sleep floor
  ([[experiments/0006-lte-vs-gnss-and-sleep-power/README|experiment 0006]]) is
  treated as a hardware limit. [[adr/0009-energy-aware-duty-schedule|ADR 0009]]
  replaces this app's report timing and GNSS use with a fixed 10 min LTE period and
  GNSS only after 3 hours without LTE; that change is not implemented.
- A feeding bird is active, not still, so a carcass visit with feeding may stay in
  `TRANSIT` and get no GNSS refine (ADR 0008, Consequences).
- Each false landing during soaring that lasts to the confirmation time costs one
  GNSS fix of up to `STILL_APP_GNSS_TIMEOUT_SECONDS`.
- Motion during a GNSS or LTE job is handled only after the job.

Build, flash, and log capture: the app's [README](../../myprojects/experiments/lte_still_tracker/README.md).

## Related Notes

- [[adr/0008-lte-primary-activity-tracking|ADR 0008: LTE-Primary Activity-Driven Tracking]]
- [[firmware-and-software/accel-awake-test|Accelerometer Awake Test]] (source of the accelerometer setup)
- [[firmware-and-software/lte-vs-gnss-compare|LTE vs GNSS Compare]] (source of the unified telemetry formatter)
- [[hardware/lis2dh12|LIS2DH12 hardware guide]]
