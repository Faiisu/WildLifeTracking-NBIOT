---
title: GPS Accelerometer MQTT Tracker Firmware
tags: [firmware, gnss, lte, mqtt, accelerometer, lis2dh12, backlog, system-off, nrf9160]
category: firmware
app_path: myprojects/gps_accel_tracker
status: active
updated: 2026-12-24
---

# GPS Accelerometer MQTT Tracker (`myprojects/gps_accel_tracker/`)

Firmware for `sparkfun_thing_plus/nrf9160/ns` and `circuitdojo_feather/nrf9160/ns` (NCS v3.3.0) that uses GNSS while the bird moves, and while it is still tries GNSS first with an LTE cell report as the fallback. The reasons and open risks are in [[adr/0010-gnss-while-moving-lte-while-still|ADR 0010]] and [[adr/0011-gnss-first-while-still|ADR 0011]].

| Module | Role |
| :--- | :--- |
| `tracker_accel.c` | LIS2DH12 any-motion interrupt (`INT1`, `P0.29`) and the `|a|` variance window classifier. |
| `tracker_gnss.c` | Single GNSS fix with LTE off. The wait can be ended early by a landing or a takeoff. |
| `tracker_backlog.c` | Unsent fixes, per [[adr/0005-adaptive-stride-backlog-retention|ADR 0005]]. |
| `tracker_modem.c` | LTE registration, and serving and neighbor cell measurement. |
| `tracker_mqtt.c` | MQTTS publish of cell reports (`source: "lte"`) and fixes (`source: "gnss"`), per the [[api-contract/mqtt-payload-schema|payload schema]]. |

**Hardware status:** builds for `sparkfun_thing_plus/nrf9160/ns` in both sleep modes. **Not yet tested on hardware.**

## State Machine

```mermaid
stateDiagram-v2
    [*] --> ROOST: Cold boot (sleep first, radios off)
    [*] --> CANDIDATE: System OFF wake by motion
    ROOST --> CANDIDATE: Any-motion interrupt
    ROOST --> ROOST: LTE report due
    CANDIDATE --> ROOST: STILL window (false wake, no radio)
    CANDIDATE --> AWAKE: ACTIVE windows confirmed, GNSS fix
    AWAKE --> AWAKE: Periodic GNSS fix, LTE off
    AWAKE --> ROOST: STILL windows confirmed, still GNSS then LTE cycle
    ROOST --> AWAKE: Takeoff during still GNSS search
```

- **GNSS cycle (moving):** LTE off, one fix, store it in the backlog. Classification continues during the search, and a confirmed stop ends it.
- **Cold boot:** no radio cycle. System ON Idle sends its first report after `CONFIG_TRACKER_STILL_LTE_INTERVAL_S`; System OFF powers down at once and reports only after motion or `MODE`.
- **Still GNSS:** just before a due LTE cycle, on each new stop and then at most once per `CONFIG_TRACKER_STILL_GNSS_INTERVAL_S`. A confirmed takeoff ends the search and skips the LTE cycle.
- **LTE cycle (still):** register, measure cells unless this cycle has a new GNSS fix, connect MQTTS, publish the cell report, then publish the backlog oldest first. Each fix is removed only after its QoS 1 `PUBACK`.
- **`MODE` button:** one GNSS cycle without early stop, then one LTE cycle.
- **Accelerometer failure:** if the sensor cannot be initialized, or cannot be armed for System OFF, the tracker waits `CONFIG_TRACKER_RECOVERY_REBOOT_DELAY_S` with the modem off and reboots; it never enters System OFF with `MODE` as the only wake source. System ON Idle keeps running and retries the arming every 5 s. After 10 failed sampling windows in a row the tracker returns to `ROOST`, and from `AWAKE` it also sends a stop report.
- **Other faults:** a fatal error reboots (`CONFIG_RESET_ON_FATAL_ERROR=y`). There is no hardware watchdog.

## Status LED

`led0`, disabled by `release.conf`:

| Signal | Meaning |
| :--- | :--- |
| Continuous fast blink for 1 s | In operation: boot, or woken by motion |
| 1 blink, repeating | Sampling motion (classifying or moving, between fixes) |
| 2 blinks, repeating | LTE cycle in progress |
| 3 blinks, repeating | GNSS is running (moving, still, or `MODE`) |
| Off | Sleeping, or stopped by an error |

## Main Settings

Defaults are in the app `Kconfig` and `config/tracker.conf`. All are untuned.

| Option | Controls |
| :--- | :--- |
| `CONFIG_TRACKER_MOVING_FIX_INTERVAL_S` | GNSS fix interval while moving |
| `CONFIG_TRACKER_STILL_GNSS_INTERVAL_S` | GNSS attempt interval while still (0: once per stop) |
| `CONFIG_TRACKER_STILL_GNSS_TIMEOUT_SECONDS` | GNSS timeout while still |
| `CONFIG_TRACKER_STILL_LTE_INTERVAL_S` | LTE report interval while still (System ON Idle only) |
| `CONFIG_TRACKER_LTE_MIN_INTERVAL_S` | Shortest gap between LTE cycles; an early stop report is delayed (System ON Idle only) |
| `CONFIG_TRACKER_ACCEL_WAKE_CONFIRM_WINDOWS` | Windows needed to confirm movement |
| `CONFIG_TRACKER_ACCEL_SLEEP_CONFIRM_WINDOWS` | Windows needed to confirm a stop |
| `CONFIG_TRACKER_RECOVERY_REBOOT_DELAY_S` | Wait before the reboot when the accelerometer is unavailable |

## Sleep Backends

Selected at build time by `choice TRACKER_SLEEP_MODE`:

| Backend | Source file | Overlay | Backlog | While still |
| :--- | :--- | :--- | :--- | :--- |
| **System ON Idle** *(default)* | `src/tracker_sleep_idle.c` | none | RAM | Wakes on motion, `MODE`, or the next LTE report. |
| **System OFF** | `src/tracker_sleep_sysoff.c` | `sysoff.conf` | NVS flash | Wakes on motion or `MODE` only, so it reports once per stop. |

## Build & Setup

See the app [README](../../myprojects/gps_accel_tracker/README.md) for local credentials setup, System ON Idle vs System OFF build commands, `release.conf`, and RTT logging.

## Related Notes
- [[firmware-and-software/gps-mqtt-tracker|GPS MQTT Tracker]]
- [[firmware-and-software/accel-awake-test|Accelerometer Awake Test]]
- [[adr/0005-adaptive-stride-backlog-retention|ADR 0005: Adaptive Stride Backlog Retention]]
- [[api-contract/README|API Contract]]
- [[api-contract/mqtt-payload-schema|Unified MQTT Payload Schema]]
