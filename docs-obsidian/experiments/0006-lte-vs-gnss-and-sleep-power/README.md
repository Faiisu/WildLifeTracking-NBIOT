[Back to Experiments Index](../README.md) | [Back to Documentation Hub](../../README.md)

# Experiment 0006: LTE Cell-ID vs GNSS Acquisition & Sleep Power

## Question and Status

- **Status:** **In progress** (preliminary user-reported bench figures, plus measured windows from the ESP32 monitor in [run 001](runs/run-001.md) (sleep, accelerometer) and [run 002](runs/run-002.md) (LTE, GNSS) and [run 003](runs/run-003.md) and [run 004](runs/run-004.md) (System OFF cycle; run 004 repeated on battery after the UART log change) and [run 005](runs/run-005.md) (the same cycle with a `release.conf` build and an on-board event log); the user reported on 2026-12-04 that LTE, GNSS, and accelerometer power tests and position tracking with MQTT delivery are done; controlled repeat runs and standalone `release.conf` J-Link-disconnected sleep measurements pending).
- **Evidence type:** **Preliminary user-reported bench observations** (summary averages; raw CSV traces, supply voltage, instrument model, and repeat-run standard deviation not yet archived) + **derived arithmetic** ($E = P \times t$).
- **Date:** 2026-11-25, Asia/Bangkok (UTC+07:00).
- **Question:** How do LTE Cell-ID positioning, GNSS positioning, and sleep modes (`DEACTIVATE_LTE` + System ON Idle vs `sys_poweroff()`) compare in power, duration, and energy per fix on `sparkfun_thing_plus/nrf9160/ns`?
- **Decision supported:** Inform the final tracker positioning strategy (pure LTE vs pure GNSS vs Hybrid) and sleep policy for battery sizing. Supports [ADR 0006](../../adr/0006-unified-telemetry-json-schema.md).

## Spreadsheet

[`measurements.xlsx`](measurements.xlsx) shows runs 001 to 005 in one table, with
formulas over the archived samples in `data/`. The run notes stay authoritative.
Rebuild it with `scripts/build_workbook.py` after adding a run; do not edit it by hand.

## Alternatives & Firmware

| Alternative | Firmware | Behavior |
| :--- | :--- | :--- |
| **Stage 1: LTE Cell-ID** | `myprojects/experiments/sleep_mode_psm` / `myprojects/lte_vs_gnss_compare` | Open LTE → connect (≤ 30 s) → `lte_lc_neighbor_cell_measurement()` → MQTT/TLS publish → `DEACTIVATE_LTE` → Sleep |
| **Stage 2: GNSS (GPS-first)** | `myprojects/experiments/gps_mqtt_tracker` / `myprojects/lte_vs_gnss_compare` | LTE off → Open GNSS → PVT fix (≤ 300 s) → off GNSS → connect LTE → MQTT/TLS publish → `DEACTIVATE_LTE` → Sleep |
| **Sleep Mode 1 (System ON Idle + PSM/Fallback)** | `myprojects/experiments/sleep_mode_psm` | Requests PSM; falls back to `DEACTIVATE_LTE` + System ON Idle when carrier refuses PSM (`active_time = -1 s`). Wakes on 30 s timer or `MODE` button. |
| **Sleep Mode 2 (nRF9160 System OFF)** | `myprojects/experiments/sleep_mode_sys_off` | LTE flow (`CONFIG_SLEEP_APP_CYCLE_TEST=n`, the only flow before 2026-12-04, used in run 001): `lte_lc_power_off()` + `nrf_modem_lib_shutdown()` + `sys_poweroff()`, wakes on `MODE` (`sw0`, `P0.12`). Default since 2026-12-04: a timed awake / System OFF cycle with the modem never started ([[firmware-and-software/sleep-mode-sys-off\|note]]). |

## Observed Hardware / Network Behavior (from J-Link RTT Logs)

- **Carrier / SIM:** AIS Thailand (`MCC=520, MNC=3`, roaming registration, `TAC=950`, `CID=159260272`, `PCI=242`, `RSRP=-75` to `-81 dBm`).
- **LTE re-attach time:** ~2.5 – 3.5 s from `LTE_LC_FUNC_MODE_NORMAL` to `LTE_LC_NW_REG_REGISTERED_ROAMING`.
- **Cell measurement latency:** ~1.4 ms (`LTE_LC_EVT_NEIGHBOR_CELL_MEAS`).
- **MQTT/TLS publish (`test/nrf91`, HiveMQ Cloud `:8883`, QoS 1):** ~3.8 – 4.0 s total (TLS handshake + `CONNACK` + `PUBLISH` + `PUBACK` + disconnect).
- **PSM negotiation:** Network returned `TAU=3600 s, active_time=-1 s` (`Network did not grant PSM`), triggering the firmware's `LTE_LC_FUNC_MODE_DEACTIVATE_LTE` fallback.

## Preliminary Bench Results

> [!NOTE]
> Values below are **user-reported bench averages** (not yet backed by archived multi-cycle raw traces). Derived energy uses $E = P \times t$.

| Mode / Stage | Reported Avg Power | Reported Duration | Derived Energy | Notes & Limitations |
| :--- | :---: | :---: | :---: | :--- |
| **GNSS / GPS finding** | ~181 mW | ~5 min (300 s) | ~54,300 mJ (~15.08 mWh) | Cold/challenging acquisition baseline; outdoor Warm/Hot Start or A-GPS not yet measured. Recorded: 183.3 mW over 305 s, 55.9 J ([run 002](runs/run-002.md)) |
| **LTE connect + Cell-ID location** | ~150 mW | ~5 s | ~750 mJ (~0.208 mWh) | Serving cell `MCC=520, MNC=3` (~2.5–3.5 s attach + ~1.4 ms cell meas). Recorded: 70.8-94.3 mW over 11-15 s, about 1.0-1.1 J; 4 Hz undersamples TX peaks ([run 002](runs/run-002.md)) |
| **Sleep (`STATE_SLEEP`, System 1)** | ~23 mW | — | ~23 mJ/s (~6.39 µWh/s) | `DEACTIVATE_LTE` + System ON Idle (`W25Q32JV` DPD, `LIS2DH12` ODR=0); recordings show 23.4-23.7 mW ([run 001](runs/run-001.md)). User reports about 1 mW less with J-Link/USB disconnected and treats both as equal; cause of the floor not identified |
| **System OFF (`sleep_mode_sys_off`)** | ~32 mW (user) | — | ~32 mJ/s | Recorded in the power cycle test: 31.3-32.1 mW (7.60-7.80 mA), higher than System ON sleep; LIS2DH12 FIFO timer wakes work; build and debugger state not recorded ([run 003](runs/run-003.md)); unchanged in [run 004](runs/run-004.md) and, with a known `release.conf` build, in [run 005](runs/run-005.md); the user treats it as a hardware limit ([experiment 0008](../0008-solar-energy-budget-schedule/README.md)) |

### Preliminary Comparison (Derived from Reported Averages)

- Under the observed bench conditions, a ~5 min GNSS search (~15.08 mWh) consumes roughly **72×** the energy of a ~5 s LTE Cell-ID fix (~0.208 mWh). In the recorded windows the ratio is about 53× ([run 002](runs/run-002.md#interpretation)).
- **Trade-off:** LTE Cell-ID saves roughly 50-70× acquisition energy and works indoors, but provides tower-level accuracy (~100 m – 3+ km) via server-side geolocation, whereas GNSS provides 2 – 10 m accuracy offline without a tower database.

## Sleep Floor Follow-up

[Run 001](runs/run-001.md) keeps about 23 mW as the working sleep baseline. At that
level sleep alone costs about 0.55 Wh/day (derived: 23 mW x 24 h). To find the cause,
test in this order, one change at a time:

1. Fully remove battery, USB and J-Link for at least 10 s, then power from the
   battery only and press `MODE`.
2. Repeat with a `release.conf` build of `sleep_mode_psm`.
3. Repeat with `sleep_mode_sys_off`, recording the firmware and connection state.
   First result: [run 003](runs/run-003.md) measured 7.60-7.80 mA in System OFF, more
   than the System ON sleep of run 001, so the floor is not set by the SoC state.
   Build, debugger and `JMP2` state were not recorded; repeat with them recorded.
   [Run 004](runs/run-004.md) repeated it on battery with the same result. The user
   now treats the floor as a hardware limit; the schedule is planned around it in
   [experiment 0008](../0008-solar-energy-budget-schedule/README.md).
   [Run 005](runs/run-005.md) recorded the build and confirmed the System OFF cycles
   with an event log; the floor is the same. A full power-down before the run is
   still not confirmed.

## Next Controlled Runs Needed to Mark `Completed`

1. Flash `myprojects/lte_vs_gnss_compare` built with `release.conf` (`CONFIG_LOG=n`, `CONFIG_USE_SEGGER_RTT=n`, `CONFIG_COMPARE_STATUS_LED=n`).
2. Disconnect J-Link/USB and supply fixed 3.7 V battery/bench power through a µA-capable profiler (e.g., PPK2).
3. Record ≥ 5 matched Stage 1 (LTE) and Stage 2 (GNSS, outdoor clear sky) cycles plus standalone `STATE_SLEEP` and `sleep_mode_sys_off` floor currents; archive raw traces and `data/summary.csv`.
