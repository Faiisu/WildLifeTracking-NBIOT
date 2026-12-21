---
title: GPS Accelerometer MQTT Tracker Firmware
tags: [firmware, gnss, lte, mqtt, accelerometer, lis2dh12, backlog, system-off, nrf9160]
category: firmware
app_path: myprojects/gps_accel_tracker
status: active
updated: 2026-12-14
---

# GPS Accelerometer MQTT Tracker (`myprojects/gps_accel_tracker/`)

Merged firmware combining three subsystems for `sparkfun_thing_plus/nrf9160/ns` and `circuitdojo_feather/nrf9160/ns` (NCS v3.3.0):

1. **Accelerometer wake policy (`tracker_accel.c`)** from [[firmware-and-software/accel-awake-test|accel_awake_test]]: LIS2DH12 any-motion interrupt (`INT1`, `P0.29`, `HPIS1` high-pass filter, 8-bit low-power mode) + 2 s `|a|` variance window classifier (`ROOST` → `CANDIDATE` → `AWAKE`), triggering GPS fixes on both **confirmed movement** and **confirmed stop/still**.
2. **GPS-first GNSS + MQTTS (`tracker_gnss.c`, `tracker_modem.c`, `tracker_mqtt.c`)** from [[firmware-and-software/gps-mqtt-tracker|gps_mqtt_tracker]]: single-fix GNSS PVT with LTE deactivated, clean GNSS stop before LTE upload, TLS CA provisioning (`sec_tag = 24`, port `8883`, QoS 1), unified JSON (`source: "gnss"`, `lte: null`), IMEI-derived `nrf-<IMEI>` client ID, and topic `test/nrf91/gps`.
3. **Outage retention (`tracker_backlog.c`)** from [[adr/0005-adaptive-stride-backlog-retention|ADR 0005]]: 40-entry Adaptive Stride Sampling backlog keeping unsent GNSS fixes evenly spaced across LTE/MQTT outages, evicting entries only after QoS 1 `PUBACK`.

**Hardware status:** builds for `sparkfun_thing_plus/nrf9160/ns` in both sleep modes (System ON Idle and System OFF + NVS). **Not yet tested on hardware.**

## Sleep Backends (Two Separate Files)

Selected at build time via `choice TRACKER_SLEEP_MODE` in `Kconfig`:

| Backend | Source File | Config / Overlay | Backlog Storage | Behavior in `ROOST` |
| :--- | :--- | :--- | :--- | :--- |
| **System ON Idle** *(default)* | `src/tracker_sleep_idle.c` | `CONFIG_TRACKER_SLEEP_SYSTEM_ON_IDLE=y` | RAM (40 entries) | Deactivates LTE & GNSS, arms LIS2DH12 `INT1` + `MODE` (`sw0`), sleeps on `k_sem_take()` with optional immobile timeout (`600` s). |
| **System OFF** | `src/tracker_sleep_sysoff.c` | `-DEXTRA_CONF_FILE=sysoff.conf` (`CONFIG_TRACKER_SLEEP_SYSTEM_OFF=y`) | Internal NVS flash (`storage_partition`, 40 entries) | Shuts down modem (`lte_lc_power_off()` + `nrf_modem_lib_shutdown()`), arms non-latched LIS2DH12 any-motion `INT1` (`P0.29`) + `MODE` (`sw0`), suspends console UART if active, calls `sys_poweroff()`. |

## State Machine

```mermaid
stateDiagram-v2
    [*] --> ROOST: Cold boot (external flash DPD)
    [*] --> CANDIDATE: System OFF wake from LIS2DH12 INT1
    ROOST --> CANDIDATE: Any-motion interrupt (INT1)
    ROOST --> ROOST: MODE button or immobile timeout -> GPS-first fix + backlog upload
    CANDIDATE --> ROOST: STILL window (false wake, zero radio power)
    CANDIDATE --> AWAKE: WAKE_CONFIRM_WINDOWS ACTIVE -> motion-wake GPS fix + upload
    AWAKE --> AWAKE: Periodic moving fix (optional) or MODE button
    AWAKE --> ROOST: SLEEP_CONFIRM_WINDOWS STILL -> still-stop GPS fix + upload -> sleep
```

Inside every GPS + LTE/MQTT cycle:
1. Lazily initialize modem & MQTT on first real fix (false wakes never power up the modem).
2. Deactivate LTE → activate GNSS → single-fix PVT (`CONFIG_TRACKER_GNSS_TIMEOUT_SECONDS=300`) → stop & deactivate GNSS.
3. Add valid fix to `tracker_backlog` immediately (adaptive stride sampling; persisted to NVS in System OFF mode).
4. Activate LTE (`CONFIG_TRACKER_LTE_CONNECT_TIMEOUT=30` s, `CONFIG_TRACKER_LTE_CONNECT_MAX_ATTEMPTS=1`). If LTE is unavailable, fixes remain safely in the backlog and radios turn off.
5. When LTE registers, connect MQTTS, drain all buffered fixes FIFO (evicting each only after QoS 1 `PUBACK`), disconnect, and deactivate radios.

## Build & Setup

See the app [README](../../myprojects/gps_accel_tracker/README.md) for local credentials setup, System ON Idle vs System OFF build commands, `release.conf`, and RTT logging.

## Related Notes
- [[firmware-and-software/gps-mqtt-tracker|GPS MQTT Tracker]]
- [[firmware-and-software/accel-awake-test|Accelerometer Awake Test]]
- [[adr/0005-adaptive-stride-backlog-retention|ADR 0005: Adaptive Stride Backlog Retention]]
- [[api-contract/README|API Contract]]
- [[api-contract/mqtt-payload-schema|Unified MQTT Payload Schema]]
