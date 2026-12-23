---
title: Architectural Decision Records (ADRs)
tags: [adr, architecture, index]
category: adr
updated: 2026-12-22
---

# Architectural Decision Records (ADRs)

Key architectural choices, trade-offs, and implementation status for the Cellular Asset Tracker.

## Index

| ADR | Note | Status | Code Alignment |
| :--- | :--- | :--- | :--- |
| ADR 0001 | [[adr/0001-use-zephyr-native-mqtt\|Use Zephyr Native MQTT Library]] | **Superseded** | All checked-in firmware uses Nordic `mqtt_helper` (`CONFIG_MQTT_HELPER=y`) on NCS v3.3.0. |
| ADR 0002 | [[adr/0002-motion-triggered-gps\|Motion-Triggered GPS (LIS2DH12)]] | **Proposed** | Not in any tracker. Hardware spec & devicetree ready (`accel0`, `P0.29`). Any-motion interrupt exercised only in test firmware [[firmware-and-software/accel-awake-test\|accel_awake_test]]. The sleep prototypes' `CONFIG_SLEEP_APP_MOTION_WAKEUP` (`default n`) cannot work as configured: their `prj.conf` sets `CONFIG_LIS2DH_TRIGGER_NONE=y`, which compiles out `sensor_trigger_set` and the slope attributes. |
| ADR 0003 | [[adr/0003-secure-mqtt-over-tls\|Secure MQTT Over TLS (MQTTS)]] | **Proposed** | Implemented: enabled in every MQTT firmware app (`CONFIG_MQTT_LIB_TLS=y`, port `8883`, `CONFIG_MQTT_HELPER_SEC_TAG=24`). |
| ADR 0004 | [[adr/0004-network-priority-nbiot-ltem\|Network Priority (NB-IoT / LTE-M)]] | **Proposed** | Not implemented as decided. Dual-mode `CONFIG_LTE_NETWORK_MODE_LTE_M_NBIOT=y` / `_GPS=y` is enabled, but no app sets a mode preference, so the SDK default `LTE_MODE_PREFERENCE_LTE_M_PLMN_PRIO` applies (LTE-M first, not NB-IoT). No app requests eDRX. |
| ADR 0005 | [[adr/0005-adaptive-stride-backlog-retention\|Adaptive Stride Backlog Retention]] | **Accepted (Implemented)** | Implemented in [[firmware-and-software/gps-accel-tracker\|gps_accel_tracker]] (40 entries in RAM for System ON Idle, NVS flash for System OFF, QoS 1 `PUBACK` eviction); [[firmware-and-software/lte-still-tracker\|lte_still_tracker]] keeps a 20-entry FIFO RAM backlog. [[firmware-and-software/gps-mqtt-tracker\|gps_mqtt_tracker]] and [[firmware-and-software/lte-mqtt-tracker\|lte_mqtt_tracker]] use System OFF with no backlog. `gps_mqtt_stateControl/src/tracker_backlog.c` is an unbuilt copy. |
| ADR 0006 | [[adr/0006-unified-telemetry-json-schema\|Unified Telemetry JSON Schema]] | **Accepted (Implemented)** | Implemented across all 6 location-publishing firmware apps and [[firmware-and-software/gps-monitoring\|gps_monitoring]] ([[api-contract/mqtt-payload-schema\|Schema]]). |
| ADR 0007 | [[adr/0007-activity-driven-wake-policy\|Activity-Driven Wake Policy]] | **Proposed** (partly superseded by ADR 0008) | No tracker implements it as written ([[adr/0008-lte-primary-activity-tracking\|ADR 0008]] replaces its position source). The `POLICY` dry-run mode of [[firmware-and-software/accel-awake-test\|accel_awake_test]] implements its accelerometer half. Depends on [[experiments/0007-accel-wake-policy/README\|Experiment 0007]]. |
| ADR 0008 | [[adr/0008-lte-primary-activity-tracking\|LTE-Primary Activity-Driven Tracking]] | **Proposed** (partly superseded by ADR 0009) | Partly implemented in [[firmware-and-software/lte-still-tracker\|lte_still_tracker]] (`ROOST`, `TRANSIT`, `LANDED`, `SITE`, GNSS refine and fallback); builds, not run on hardware. `IMMOBILE` is not implemented. |
| ADR 0009 | [[adr/0009-energy-aware-duty-schedule\|Fixed LTE Period with GNSS Only After Long Coverage Loss]] | **Proposed** | Not implemented. [[firmware-and-software/lte-still-tracker\|lte_still_tracker]] still follows ADR 0008 (activity-driven reports, site refine, 30 min no-coverage fallback). Budget in [[experiments/0008-solar-energy-budget-schedule/README\|Experiment 0008]]. |
| ADR 0010 | [[adr/0010-gnss-while-moving-lte-while-still\|GNSS While Moving, LTE While Still]] | **Accepted (Implemented)** (partly superseded by ADR 0011) | Implemented in [[firmware-and-software/gps-accel-tracker\|gps_accel_tracker]]; not run on hardware. |
| ADR 0011 | [[adr/0011-gnss-first-while-still\|GNSS First While Still, LTE Cell Report as Fallback]] | **Accepted (Implemented)** | Implemented in [[firmware-and-software/gps-accel-tracker\|gps_accel_tracker]]; builds, not run on hardware. |

---
Back to [[README|Documentation Hub]]
