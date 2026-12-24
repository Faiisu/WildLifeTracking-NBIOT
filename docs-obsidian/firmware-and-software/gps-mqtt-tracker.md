---
title: GPS MQTT Tracker Firmware
tags: [firmware, gnss, lte, mqtt, system-off, nrf9160]
category: firmware
app_path: myprojects/experiments/gps_mqtt_tracker
status: active
updated: 2026-12-24
---

# GPS MQTT Tracker (`myprojects/experiments/gps_mqtt_tracker/`)

Experimental GNSS-to-MQTT/TLS asset tracker running on `sparkfun_thing_plus/nrf9160/ns` and `circuitdojo_feather/nrf9160/ns` (NCS v3.3.0). It acquires a single GNSS fix (GPS-first), publishes over MQTT/TLS, shuts down the modem, and sleeps in **nRF9160 System OFF** (`sys_poweroff()`) between cycles, matching the wake schedule of [[firmware-and-software/lte-mqtt-tracker|LTE Cell MQTT Tracker]].

## Architecture & State Machine

```mermaid
stateDiagram-v2
    [*] --> BOOT_CHECK: Cold boot / System OFF wake
    BOOT_CHECK --> SYSTEM_OFF: Intermediate LIS2DH12 timer hop (modem & GNSS never started)
    BOOT_CHECK --> WAIT_FOR_GNSS: Cold boot, MODE button, or final timer hop
    WAIT_FOR_GNSS --> CONNECT_LTE: Valid PVT fix (GNSS stopped & deactivated)
    WAIT_FOR_GNSS --> SYSTEM_OFF: GNSS timeout / error (GNSS stopped)
    CONNECT_LTE --> CONNECT_MQTT: LTE registered
    CONNECT_LTE --> CONNECT_LTE: Attempt failed, retry after 2 s
    CONNECT_LTE --> SYSTEM_OFF: MAX_ATTEMPTS failed
    CONNECT_MQTT --> PUBLISH_REPORT: CONNACK accepted
    CONNECT_MQTT --> DISCONNECT_MQTT: Connect failed
    PUBLISH_REPORT --> DISCONNECT_MQTT: Single fix published (QoS 1 PUBACK)
    DISCONNECT_MQTT --> SYSTEM_OFF: Disconnected
    SYSTEM_OFF --> [*]: Modem shutdown + arm LIS2DH12 FIFO timer & MODE -> sys_poweroff()
```

## Key Modules (`src/`)

| File | Responsibility |
| :--- | :--- |
| `main.c` | Single-cycle GPS-first state machine (`BOOT_CHECK` → `WAIT_FOR_GNSS` → `CONNECT_LTE` → `CONNECT_MQTT` → `PUBLISH_REPORT` → `DISCONNECT_MQTT` → `SYSTEM_OFF`). |
| `tracker_power.c` | External flash (`W25Q32JV`) Deep Power-Down, `hwinfo` reset-cause check, direct-I2C LIS2DH12 1 Hz FIFO watermark multi-hop timer (default `60` s = `30 s + 30 s`), `MODE` (`sw0`, `P0.12`) wake-up, and `sys_poweroff()`. |
| `tracker_gnss.c` | Single-fix GNSS PVT acquisition (`fix_interval = 0`, timeout `CONFIG_TRACKER_PERIODIC_TIMEOUT = 300` s), stale frame purge, `FIX_VALID` check, and clean `nrf_modem_gnss_stop()` + `DEACTIVATE_GNSS`. |
| `tracker_modem.c` | GPS-first radio sequencing (`DEACTIVATE_LTE` + `ACTIVATE_GNSS` at init, `NORMAL` for upload after GNSS stops), and clean modem shutdown (`lte_lc_power_off()` + `nrf_modem_lib_shutdown()`). |
| `tracker_location.h` | Compact `struct tracker_location_fix` passed from GNSS to MQTT. |
| `tracker_mqtt.c` | TLS CA provisioning (`sec_tag = 24`), `mqtt_helper` client, QoS 1 `PUBACK` wait, Newlib-Nano-safe 64-bit `uptime_ms` formatting, and unified JSON output ([[api-contract/mqtt-payload-schema|MQTT Payload Schema]]). |
| `tracker_ui.c` | Blink-group indicator on `led0` (2 blinks = GNSS, 3 = LTE, 4 = MQTT, synchronous off on idle / System OFF). |
| `circuitdojo_gnss.c` | Drives `P0.13` low at boot for SparkFun/Circuit Dojo GNSS antenna power. |

- **System OFF & wake schedule:** Same LIS2DH12 multi-hop FIFO timer and wake failure handling as [[firmware-and-software/lte-mqtt-tracker|LTE Cell MQTT Tracker]] (`CONFIG_TRACKER_PERIODIC_INTERVAL=60`, `CONFIG_TRACKER_BUTTON_WAKEUP=y`, `CONFIG_TRACKER_LTE_CONNECT_TIMEOUT=30`, `CONFIG_TRACKER_LTE_CONNECT_MAX_ATTEMPTS=1`). Not yet verified on hardware.
- **Backlog:** None. System OFF clears RAM on every cycle, so each wake publishes its current GNSS fix directly.

## MQTT Payload

Publishes the unified schema (`source: "gnss"`, `lte: null`) to `test/nrf91/gps` with an IMEI-derived client ID (`nrf-<IMEI>`). See [[api-contract/mqtt-payload-schema|Unified MQTT Payload Schema]] and [[api-contract/README#1. MQTT Transport & Payload Contract|API Contract]].

## Build & Local Setup

```bash
cp myprojects/experiments/gps_mqtt_tracker/config/mqtt-credentials.conf.example \
   myprojects/experiments/gps_mqtt_tracker/config/mqtt-credentials.conf
# Place broker root CA at myprojects/experiments/gps_mqtt_tracker/credentials/ca-cert.pem

west build -p always -b sparkfun_thing_plus/nrf9160/ns \
  myprojects/experiments/gps_mqtt_tracker --sysbuild

# Release / low-power measurement build (no RTT logging, no LED)
west build -p always -b sparkfun_thing_plus/nrf9160/ns \
  myprojects/experiments/gps_mqtt_tracker --sysbuild -- -DEXTRA_CONF_FILE=release.conf
```

## Related Notes
- [[firmware-and-software/lte-mqtt-tracker|LTE Cell MQTT Tracker]]
- [[firmware-and-software/sleep-mode-sys-off|Sleep Mode 2: nRF9160 System OFF]]
- [[firmware-and-software/README|Firmware and Software Catalog]]
- [[hardware/power-source-startup-troubleshooting|External Power & Power-Latch]]
- [[adr/0006-unified-telemetry-json-schema|ADR 0006: Unified Telemetry JSON]]
