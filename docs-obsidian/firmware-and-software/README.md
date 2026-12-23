---
title: Firmware and Software Catalog
tags: [firmware, software, index, myprojects, nrf9160]
category: firmware-and-software
updated: 2026-12-23
---

# Firmware and Software (`myprojects/`)

Complete catalog of all **nRF Connect SDK v3.3.0** firmware applications and **host monitoring software** under `myprojects/`.

## 1. Firmware Applications (nRF9160 / Zephyr RTOS)

All apps build with `--sysbuild` for `sparkfun_thing_plus/nrf9160/ns`; every app except `accel_awake_test` and `lte_still_tracker` also allows `circuitdojo_feather/nrf9160/ns`. The tracker, compare, and sleep-mode apps log via **SEGGER RTT** (`sleep_mode_sys_off`: UART0 over USB-C instead), connect over **MQTTS `:8883`** (`sec_tag = 24`, QoS 1), and publish the [[api-contract/mqtt-payload-schema|Unified MQTT JSON Payload Schema]] to the topic listed in the [[api-contract/README#1. MQTT Transport & Payload Contract|API Contract]]. `mqtt_connection_test` logs to UART and publishes a static string (QoS 0), not the schema. `accel_awake_test` logs via RTT and has no modem or MQTT code.

| Application | Note | Positioning | Sleep / Wake Policy | Backlog |
| :--- | :--- | :--- | :--- | :---: |
| `gps_mqtt_tracker` | [[firmware-and-software/gps-mqtt-tracker\|GPS MQTT Tracker]] | GNSS (GPS-first) | `sys_poweroff()` every 60 s via LIS2DH12 FIFO hops + `MODE` wake | None |
| `gps_accel_tracker` | [[firmware-and-software/gps-accel-tracker\|GPS Accelerometer MQTT Tracker]] | GNSS while moving; GNSS with LTE cell fallback while still | LIS2DH12 motion classifier (`tracker_sleep_idle.c` / `tracker_sleep_sysoff.c`) | RAM / NVS (40, ADR 0005) |
| `gps_mqtt_stateControl` | [[firmware-and-software/gps-mqtt-state-control\|GPS MQTT State Control]] | GNSS | Manual `MODE` 8-state stepping | Single |
| `lte_mqtt_tracker` | [[firmware-and-software/lte-mqtt-tracker\|LTE Cell MQTT Tracker]] | LTE Cell-ID | `sys_poweroff()` every 60 s via LIS2DH12 FIFO hops + `MODE` wake | None |
| `lte_vs_gnss_compare` | [[firmware-and-software/lte-vs-gnss-compare\|LTE vs GNSS Compare]] | Stage 1 LTE + Stage 2 GNSS | Instant `MODE` abort → Sleep → `MODE` next stage | Single |
| `sleep_mode_psm` | [[firmware-and-software/sleep-mode-psm\|Sleep Mode 1 (PSM)]] | LTE Cell-ID | System ON Idle + PSM/fallback (30 s timer or `MODE`) | Single |
| `sleep_mode_sys_off` | [[firmware-and-software/sleep-mode-sys-off\|Sleep Mode 2 (System OFF)]] | Default: none (power cycle test). Optional: LTE Cell-ID | Default: 10 s CPU busy → 10 s `sys_poweroff()`, woken by the LIS2DH12 FIFO watermark. LTE flow: `MODE` cold-boot wake | None |
| `lte_still_tracker` | [[firmware-and-software/lte-still-tracker\|LTE Still Tracker]] | LTE Cell-ID primary; GNSS site refine and no-coverage fallback | System ON idle + timer; LIS2DH12 any-motion states ([[adr/0008-lte-primary-activity-tracking\|ADR 0008]]) | RAM (20) |
| `mqtt_connection_test` | [[firmware-and-software/mqtt-connection-test\|MQTT Connection Test]] | None (smoke test) | None (UART console) | None |
| `accel_awake_test` | [[firmware-and-software/accel-awake-test\|Accelerometer Awake Test]] | None (accelerometer only, no modem) | None (awake-only; `POLICY` mode logs dry-run wake decisions) | None |

## 2. Host & Monitoring Software (`myprojects/monitor-application/`)

| Application | Note | Stack | Role |
| :--- | :--- | :--- | :--- |
| `gps_monitoring` | [[firmware-and-software/gps-monitoring\|GPS Monitoring]] | Node.js + SQLite + Leaflet | Live MQTT subscriber, Cell Geolocation resolver, map UI |
| `ESP32-power-monitor` | [[firmware-and-software/esp32-power-monitor\|ESP32 Power Monitor]] | MicroPython + Python + SQLite | Dual-channel INA239 serial power profiler & web graph |

## 3. System Data Flow

```mermaid
flowchart LR
    subgraph nRF9160["nRF9160 Firmware (myprojects/)"]
        GNSS["GNSS Receiver"]
        LTE["LTE-M / NB-IoT + Cell Meas"]
        JSON["Unified JSON (snprintf)"]
        GNSS --> JSON
        LTE --> JSON
    end

    JSON -->|"MQTTS :8883 (QoS 1, topic per app)"| Broker["HiveMQ Cloud"]
    Broker -->|"Subscribe (default topic test/nrf91/#)"| Mon["gps_monitoring (Node.js)"]
    Mon -->|"If gnss == null && lte != null"| Geo["Cell Geolocation API"]
    Geo -->|"lat, lon, acc"| Mon
    Mon -->|"SQLite + SSE /api/events"| UI["Leaflet Map Dashboard"]
```

Publish topics per app and the default `gps_monitoring` wildcard subscription are documented in the [[api-contract/README#1. MQTT Transport & Payload Contract|API Contract]].

## 4. Build & J-Link RTT Quick Reference

```bash
# Development build (RTT enabled)
west build -p always -b sparkfun_thing_plus/nrf9160/ns myprojects/<app> --sysbuild

# Release / low-power measurement build (no RTT, no LED)
west build -p always -b sparkfun_thing_plus/nrf9160/ns myprojects/<app> --sysbuild -- -DEXTRA_CONF_FILE=release.conf

# Stream J-Link RTT Channel 0
/Applications/SEGGER/JLink/JLinkRTTLogger -Device nRF9160_xxAA -If SWD -Speed 4000 -RTTChannel 0 /tmp/nrf9160_rtt.log
```

---
Back to [[README|Documentation Hub]]
