# Domain Model and Glossary — Cellular Asset Tracker

This document defines the key domain concepts used across the nRF9160 GPS/MQTT tracker codebase and distinguishes implemented capabilities from planned/proposed features.

## Implemented Concepts (`myprojects/experiments/gps_mqtt_tracker/`)

### 1. Tracker
The primary Zephyr firmware application running on the nRF9160 application core (`src/main.c`). It runs a six-state loop (`WAIT_FOR_GNSS` -> `CONNECT_LTE` -> `CONNECT_MQTT` -> `PUBLISH_BACKLOG` -> `DISCONNECT_MQTT` -> `ENTER_LOW_POWER`) coordinating GNSS, cellular connectivity, backlog retention, and MQTT publishing.

### 2. GNSS (Global Navigation Satellite System)
The positioning receiver inside the nRF9160 modem core (`src/tracker_gnss.c`). It runs periodically (`CONFIG_TRACKER_PERIODIC_INTERVAL`, `CONFIG_TRACKER_PERIODIC_TIMEOUT`), queues PVT frames (`gnss_pvt_queue`), purges stale frames before each wait, and accepts only frames with `NRF_MODEM_GNSS_PVT_FLAG_FIX_VALID`.

### 3. Cellular Link & Power Saving (PSM)
The LTE-M / NB-IoT connection managed via `lte_lc` (`src/tracker_modem.c`). The firmware enables `CONFIG_LTE_LC_PSM_MODULE=y` and disables eDRX (`CONFIG_LTE_LC_EDRX_MODULE=n`). After MQTT disconnect, it waits for `LTE_LC_MODEM_SLEEP_PSM`; if PSM is refused, unavailable, or times out, it falls back to `LTE_LC_FUNC_MODE_DEACTIVATE_LTE`.

### 4. GPS-First Operation
An operating pattern that prevents LTE activity from blocking weak GNSS signals on shared-radio hardware by keeping LTE deactivated during GNSS acquisition and activating `LTE_LC_FUNC_MODE_NORMAL` only when fixes are ready to upload.

### 5. Outage Backlog (Adaptive Stride Sampling)
A fixed-capacity RAM buffer (`CONFIG_TRACKER_BACKLOG_CAPACITY`, default `40`, `src/tracker_backlog.c`) that stores `struct tracker_location_fix` entries before upload is attempted. When full, the sampling stride doubles and existing entries are refiltered so retained points stay evenly spaced across the outage. Entries are removed only after QoS 1 `PUBACK` (see [ADR 0005](docs-obsidian/adr/0005-adaptive-stride-backlog-retention.md)).

### 6. MQTT Publisher (TLS + QoS 1)
The uplink-only MQTT client (`src/tracker_mqtt.c`) using `mqtt_helper` over modem-offloaded sockets (`CONFIG_NET_SOCKETS_OFFLOAD=y`). It provisions `credentials/ca-cert.pem` into modem security tag `24`, authenticates with optional username/password, sets client ID from `CONFIG_MQTT_CLIENT_ID` (`"WLTK01"` by default, or `nrf-<IMEI>` when empty), and publishes JSON payloads in the unified telemetry schema
([ADR 0006](docs-obsidian/adr/0006-unified-telemetry-json-schema.md); fields and examples:
[`mqtt-payload-schema.md`](docs-obsidian/api-contract/mqtt-payload-schema.md)), with `"source":"gnss"` and `"lte":null`.

## Planned / Unimplemented Concepts

### 7. Accelerometer (LIS2DH / LIS2DH12) & Motion Trigger Events
Although the SparkFun Thing Plus nRF9160 and Circuit Dojo Feather board devicetrees include an on-board ST `lis2dh` at `&i2c1` (`0x18`, `irq-gpios` on `gpio0` pin `29`) and standalone examples exist under `samples/accelerometer/` and `samples/tracker/`, **no accelerometer driver or motion wake-up logic is currently integrated into `gps_mqtt_tracker` or `gps_mqtt_stateControl`**. The Zephyr `lis2dh` driver is enabled only in test and prototype firmware: `accel_awake_test` (streaming, any-motion interrupt on INT1, wake-policy dry run), `lte_still_tracker` (any-motion interrupt drives the tracking states of [ADR 0008](docs-obsidian/adr/0008-lte-primary-activity-tracking.md)), `sleep_mode_sys_off` (its default power-measurement cycle uses the LIS2DH12 FIFO watermark on INT1 as the System OFF wake timer), and `sleep_mode_psm` and `lte_vs_gnss_compare`, which use it to keep the sensor powered down. See [ADR 0002](docs-obsidian/adr/0002-motion-triggered-gps.md) and [lis2dh12.md](docs-obsidian/hardware/lis2dh12.md).

### 8. eDRX (extended Discontinuous Reception)
Explicitly disabled in `config/modem.conf` (`CONFIG_LTE_LC_EDRX_MODULE=n`) in both `gps_mqtt_tracker` and `gps_mqtt_stateControl`.

### 9. Activity-Driven Wake Policy (proposed; prototype firmware only)
A proposed schedule in which accelerometer-derived activity decides when the tracker reports a position, instead of a fixed `CONFIG_TRACKER_PERIODIC_INTERVAL`. [ADR 0007](docs-obsidian/adr/0007-activity-driven-wake-policy.md) set the goals; [ADR 0008](docs-obsidian/adr/0008-lte-primary-activity-tracking.md) makes LTE cell reports the primary position source and GNSS a site refine and fallback. `myprojects/experiments/lte_still_tracker` implements ADR 0008 without `IMMOBILE` and has not run on hardware. [ADR 0009](docs-obsidian/adr/0009-energy-aware-duty-schedule.md) (proposed) replaces the activity-driven report timing with a fixed 10 min LTE period and limits GNSS to coverage loss of 3 hours or more. See also [Experiment 0007](docs-obsidian/experiments/0007-accel-wake-policy/README.md).

- **Activity state:** one of `ROOST`, `TRANSIT`, `LANDED`, `SITE`, `IMMOBILE` (names of ADR 0008).
- **Candidate carcass site:** a daytime ground position where a tracked bird stayed within radius R for time T after flight. R and T are not set. Confirmation and multi-bird clustering are server responsibilities.
- **Immobile alert:** no activity and no displacement for a long daytime period, which may indicate that the bird is dead or incapacitated.
