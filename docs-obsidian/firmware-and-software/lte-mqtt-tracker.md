---
title: LTE Cell MQTT Tracker Firmware
tags: [firmware, lte, cell-id, mqtt, system-off, nrf9160]
category: firmware
app_path: myprojects/lte_mqtt_tracker
status: active
updated: 2026-12-24
---

# LTE Cell MQTT Tracker (`myprojects/lte_mqtt_tracker/`)

Cellular asset tracker that uses **LTE serving and neighbor cell measurements** (`lte_lc_neighbor_cell_measurement()`) instead of GNSS, publishes one report over MQTT/TLS, shuts down the modem, and sleeps in **nRF9160 System OFF** (`sys_poweroff()`) between cycles.

## State Machine

```mermaid
stateDiagram-v2
    [*] --> BOOT_CHECK: Cold boot / System OFF wake
    BOOT_CHECK --> SYSTEM_OFF: Intermediate LIS2DH12 timer hop (modem never started)
    BOOT_CHECK --> CONNECT_LTE: Cold boot, MODE button, or final timer hop
    CONNECT_LTE --> MEASURE_CELLS: LTE registered
    CONNECT_LTE --> CONNECT_LTE: Attempt failed, retry after 2 s
    CONNECT_LTE --> SYSTEM_OFF: MAX_ATTEMPTS failed
    MEASURE_CELLS --> CONNECT_MQTT: Serving + neighbor cells measured
    MEASURE_CELLS --> SYSTEM_OFF: Measurement error / timeout
    CONNECT_MQTT --> PUBLISH_REPORT: CONNACK accepted
    CONNECT_MQTT --> DISCONNECT_MQTT: Connect error / timeout
    PUBLISH_REPORT --> DISCONNECT_MQTT: Single report published (QoS 1 PUBACK)
    DISCONNECT_MQTT --> SYSTEM_OFF: Disconnected
    SYSTEM_OFF --> [*]: Modem shutdown + arm LIS2DH12 FIFO timer & MODE -> sys_poweroff()
```

- **System OFF & 1-minute wake timer:** Follows the `sys_poweroff()` pattern from [[firmware-and-software/sleep-mode-sys-off|Sleep Mode 2 (System OFF)]]: external flash (`W25Q32JV`) is placed in Deep Power-Down on boot, the modem is shut down cleanly (`lte_lc_power_off()` then `nrf_modem_lib_shutdown()`), and the **LIS2DH12** is configured directly over I2C (`accel0`, `P0.29`) in 1 Hz low-power FIFO watermark mode as the wake timer. Because the LIS2DH12 FIFO holds at most 32 samples (~32 s), `CONFIG_TRACKER_PERIODIC_INTERVAL` (default `60` s) is split into balanced <=32 s hops (30 s + 30 s for 60 s). The remaining sleep seconds are stored across cold boots in unused LIS2DH12 click registers (`0x3A` magic, `0x3C`/`0x3D` remaining seconds, with click interrupts disabled); intermediate wakes re-arm the next chunk and re-enter System OFF without initializing the modem or LEDs. Pressing **`MODE` (`sw0`, `P0.12`)** (`CONFIG_TRACKER_BUTTON_WAKEUP=y`) wakes immediately and starts an LTE/MQTT cycle. Not yet verified on hardware.
- **Wake failure handling:** The board enters System OFF only with the FIFO timer armed. If the timer cannot be armed after 3 attempts with I2C bus recovery, `tracker_power.c` sleeps in System ON for the same interval and reboots, because `MODE` alone would strand an unattended tracker. If `MODE` is held for more than 5 s when the cycle ends, that sleep uses the timer only. A fatal error also reboots (`CONFIG_RESET_ON_FATAL_ERROR=y`). There is no hardware watchdog. Covered by a host test (`myprojects/experiments/gps_mqtt_tracker/tests/test_tracker_power.py`), not yet verified on hardware.
- **LTE & cell timeouts:** `CONNECT_LTE` waits up to `CONFIG_TRACKER_LTE_CONNECT_TIMEOUT` (default `30` s in `Kconfig` and `config/tracker.conf`) for `CONFIG_TRACKER_LTE_CONNECT_MAX_ATTEMPTS` (default `1`) before entering `SYSTEM_OFF`. `MEASURE_CELLS` waits up to `CONFIG_TRACKER_CELL_MEAS_TIMEOUT` (default `30` s).
- **Backlog:** None. System OFF clears RAM on every cycle, so each wake publishes its current cell report directly.
- **MQTT topic and client ID:** set in `config/mqtt.conf` (`test/nrf91/cell`, IMEI-derived client ID). See the [[api-contract/README#1. MQTT Transport & Payload Contract|API Contract]].
- **MQTT Payload:** Unified schema (`source: "lte"`, `gnss: null`, `lte: { mcc, mnc, tac, cid, earfcn, pci, rsrp, rsrq, ncells }`). See [[api-contract/mqtt-payload-schema|Unified MQTT Payload Schema]].
- **Status LED (`led0`):** 2 blinks = LTE registration, 3 = cell scan, 4 = MQTT upload, off = sleep and intermediate timer hops.

## Build

```bash
west build -p always -b sparkfun_thing_plus/nrf9160/ns \
  myprojects/lte_mqtt_tracker --sysbuild

# Release / low-power measurement build (no RTT logging, no LED)
west build -p always -b sparkfun_thing_plus/nrf9160/ns \
  myprojects/lte_mqtt_tracker --sysbuild -- -DEXTRA_CONF_FILE=release.conf
```

## Related Notes
- [[firmware-and-software/sleep-mode-sys-off|Sleep Mode 2: nRF9160 System OFF]]
- [[api-contract/mqtt-payload-schema|Unified MQTT Payload Schema]]
- [[firmware-and-software/gps-monitoring|GPS Monitoring Web App]]
- [[experiments/0006-lte-vs-gnss-and-sleep-power/README|Experiment 0006: LTE vs GNSS & Sleep Power]]
