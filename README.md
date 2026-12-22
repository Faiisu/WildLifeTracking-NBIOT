# Cellular NB-IoT / LTE-M Asset Tracker (nRF91 Series)

> A low-power cellular IoT asset tracking system built on the Nordic Semiconductor **nRF9160** SiP using **Zephyr RTOS** and **nRF Connect SDK v3.3.0** (pinned in [`cell-fund.yml`](cell-fund.yml)).

---

## Overview

This repository contains the tracker firmware, a manual state-control power-testing harness, companion host monitoring tools, and Nordic Cellular IoT course exercises. No application is primary yet: apps directly under `myprojects/` are demo (alpha) firmware, and apps under `myprojects/experiments/` are experiments. One experiment ([`myprojects/experiments/gps_mqtt_tracker`](docs-obsidian/firmware-and-software/gps-mqtt-tracker.md)) acquires GNSS fixes (`latitude`, `longitude`, `altitude`, `accuracy`, UTC `time`), buffers fixes in RAM across outages using **Adaptive Stride Sampling** ([ADR 0005](docs-obsidian/adr/0005-adaptive-stride-backlog-retention.md)), and publishes JSON payloads over **LTE-M / NB-IoT** to an **MQTT broker over TLS** (port `8883`, QoS 1).

To reduce power consumption and avoid LTE/GNSS radio contention on shared-antenna hardware, the firmware uses a **GPS-first** sequence: GNSS acquires a fix while LTE is deactivated, then LTE activates to connect and drain the backlog over MQTT before entering **PSM** (or falling back to `LTE_LC_FUNC_MODE_DEACTIVATE_LTE` if PSM is unavailable or times out).

---

## Implemented Features (Code Ground Truth)

* **GNSS Positioning (`tracker_gnss.c`)**: Configures `nrf_modem_gnss` for periodic fixes (`CONFIG_TRACKER_PERIODIC_INTERVAL=300`, `CONFIG_TRACKER_PERIODIC_TIMEOUT=300`), priority mode at startup, optional low-accuracy mode, and PVT/NMEA diagnostics over RTT (`CONFIG_TRACKER_GNSS_DIAGNOSTICS`, set to `y` in `config/tracker.conf`).
* **GPS-First Radio Sequencing (`tracker_modem.c`)**: Deactivates LTE (`LTE_LC_FUNC_MODE_DEACTIVATE_LTE`) during GNSS acquisition and activates `LTE_LC_FUNC_MODE_NORMAL` only when fixes are ready to upload.
* **PSM with Radio-Off Fallback (`tracker_modem.c`)**: Requests 3GPP Power Saving Mode (`TAU=300s`, `active_time=0s`, entry wait `60s`) and deactivates LTE as a fallback if PSM is not granted or times out. (`eDRX` is disabled via `CONFIG_LTE_LC_EDRX_MODULE=n`.)
* **Outage Backlog (`tracker_backlog.c`)**: Retains up to `CONFIG_TRACKER_BACKLOG_CAPACITY` (default `40`) fixes in a static RAM array using adaptive stride sampling, evicting entries only after QoS 1 `PUBACK`.
* **MQTT over TLS (`tracker_mqtt.c`)**: Provisions the local `credentials/ca-cert.pem` into modem security tag `24`, authenticates with optional username/password, uses `CONFIG_MQTT_CLIENT_ID` (`"WLTK01"` by default, or `nrf-<IMEI>` via `AT+CGSN` when empty), and formats JSON payloads with `snprintf`.
* **8-State Manual Power Harness (`gps_mqtt_stateControl`)**: Button-stepped (`MODE` / `sw0`) test firmware isolating `GPS`, `FIX`, `LTE_NO_PSM`, `LTE_PSM`, `MQTT_CONNECT`, `MQTT_SENDING`, `MQTT_DISCONNECT`, and `LOW_POWER`.
* **Companion Host Tools (`monitor-application/`)**:
  * [`gps_monitoring`](docs-obsidian/firmware-and-software/gps-monitoring.md): Node.js + Leaflet live MQTT map dashboard with SQLite storage (`locations.sqlite`) and optional PostgreSQL.
  * [`ESP32-power-monitor`](docs-obsidian/firmware-and-software/esp32-power-monitor.md): MicroPython INA239 dual-channel power monitor + Python serial backend + SQLite (`data/esp32_power_monitor.db`) + browser analysis workspace.

---

## System Architecture

For state diagrams, module ownership, and synchronization details, see [GPS MQTT Tracker: architecture & state machine](docs-obsidian/firmware-and-software/gps-mqtt-tracker.md#architecture--state-machine).

```mermaid
graph LR
    subgraph Hardware ["Hardware Layer"]
        nRF91["nRF9160 SiP<br/>(Feather / Thing Plus)"]
        SIM["NB-IoT / LTE-M SIM"]
        ANT["Shared RF Antenna"]
    end

    subgraph Firmware ["Firmware Layer (gps_mqtt_tracker)"]
        Main["main.c (6-state loop)"]
        GNSS["tracker_gnss"]
        Backlog["tracker_backlog"]
        Modem["tracker_modem"]
        MQTT["tracker_mqtt"]
    end

    subgraph Cloud ["Cloud Infrastructure"]
        Broker["MQTT Broker<br/>(TLS Port 8883)"]
    end

    nRF91 --> Firmware
    SIM --> nRF91
    ANT --> nRF91

    Main --> GNSS
    Main --> Backlog
    Main --> Modem
    Main --> MQTT
    GNSS --> Backlog
    Backlog --> MQTT
    Modem --> MQTT
    MQTT --> Broker

    style nRF91 fill:#61dafb,stroke:#0288d1
    style Broker fill:#ff9800,stroke:#e65100
```

---

## Quick Start

### Prerequisites

* **Nordic nRF Connect SDK (NCS) v3.3.0** (pinned in [`cell-fund.yml`](cell-fund.yml)) and Zephyr `west` toolchain.
* **Board**: SparkFun Thing Plus nRF9160 (`sparkfun_thing_plus/nrf9160/ns`) or Circuit Dojo Feather nRF9160 (`circuitdojo_feather/nrf9160/ns`).
* **Debugger / Logs**: SEGGER J-Link + RTT Viewer (both `gps_mqtt_tracker` and `gps_mqtt_stateControl` disable UART/serial console and log over SEGGER RTT only; `mqtt_connection_test` logs to UART).
* **Active SIM + LTE/GNSS Antennas** and an MQTT broker (e.g. `mosquitto_sub` or [`gps_monitoring`](docs-obsidian/firmware-and-software/gps-monitoring.md)).

### Build & Flash

See [GPS MQTT Tracker: build & local setup](docs-obsidian/firmware-and-software/gps-mqtt-tracker.md#build--local-setup) for local credential/CA setup and build commands, or use [`flash_gps_mqtt_tracker.sh`](flash_gps_mqtt_tracker.sh) to build and program the SparkFun Thing Plus target via `west` and `nrfutil`.

---

## Repository Structure

```text
.
├── CONTEXT.md                        # Domain glossary & implemented vs. planned scope
├── cell-fund.yml                     # West manifest pinning NCS v3.3.0
├── flash_gps_mqtt_tracker.sh         # Build & flash helper for SparkFun Thing Plus nRF9160
│
├── docs-obsidian/                    # Obsidian vault: guides, ADRs, experiments, hardware specs, and lessons
│   ├── AI_CODING_GUIDE.md            # Library catalog & rules for AI coding agents
│   ├── adr/                          # Architectural Decision Records
│   ├── agents/                       # Issue tracker & triage conventions
│   ├── api-contract/                 # MQTT payload schema and broker/API contracts
│   ├── experiments/                  # Experiment plans, templates, runs, and analysis
│   ├── firmware-and-software/        # One note per app under myprojects/
│   ├── hardware/                     # Hardware specs, power design, solar prototype, mass budget
│   └── lessons/                      # Cellular IoT lesson notes (l2 – l8)
│
├── v3.3.3_practices/                 # Course exercise & solution (_sol) apps
│   ├── l2_LTE/
│   ├── l3_nRF_modem_lib/
│   ├── l4_MQTT/
│   ├── l5/
│   ├── l6_GNSS/
│   ├── l7/
│   └── l8_asset_tracking/
│
├── samples/                          # Standalone hardware samples (LIS2DH, sleep, flash, etc.)
│
└── myprojects/                       # Firmware and host apps; catalog: docs-obsidian/firmware-and-software/README.md
    ├── gps_accel_tracker/            # GNSS while moving, GNSS then LTE fallback while still (ADR 0010, 0011)
    ├── lte_mqtt_tracker/             # LTE cell-ID tracker
    ├── lte_vs_gnss_compare/          # Two-stage LTE vs GNSS power comparison
    ├── experiments/                  # Experiments; apps outside this folder are demo (alpha) firmware
    │   ├── gps_mqtt_tracker/             # Periodic GNSS -> backlog -> MQTT/TLS tracker
    │   ├── gps_mqtt_stateControl/        # 8-state MODE-button power-testing harness
    │   ├── sleep_mode_psm/               # Sleep test: System ON idle + PSM
    │   ├── sleep_mode_sys_off/           # Sleep test: System OFF
    │   ├── accel_awake_test/             # LIS2DH12 stream, interrupt, and wake-policy dry run
    │   ├── lte_still_tracker/            # Prototype: LTE-primary, accelerometer-driven tracker (ADR 0008)
    │   └── mqtt_connection_test/         # Standalone LTE + TLS + MQTT connectivity test
    └── monitor-application/
        ├── gps_monitoring/           # Live MQTT map dashboard (Node.js + SQLite + Leaflet)
        └── ESP32-power-monitor/      # INA239 dual-channel power monitor (SQLite + web UI)
```

---

## Documentation Navigation

| What you need | Go to |
| :--- | :--- |
| **Run the GPS MQTT tracker (experiment)** | [GPS MQTT Tracker note](docs-obsidian/firmware-and-software/gps-mqtt-tracker.md) |
| **Understand tracker architecture** | [Architecture & state machine](docs-obsidian/firmware-and-software/gps-mqtt-tracker.md#architecture--state-machine) |
| **Browse tracker functions** | [Key modules](docs-obsidian/firmware-and-software/gps-mqtt-tracker.md#key-modules-src) |
| **Cold-start & external power troubleshooting** | [Power source startup troubleshooting](docs-obsidian/hardware/power-source-startup-troubleshooting.md) |
| **Configure tracker Kconfig options** | [`Kconfig`](myprojects/experiments/gps_mqtt_tracker/Kconfig) |
| **Run the 8-state power test harness** | [GPS MQTT State Control note](docs-obsidian/firmware-and-software/gps-mqtt-state-control.md) & [Experiment 0004](docs-obsidian/experiments/0004-state-control-power/README.md) |
| **Verify MQTT/TLS credentials isolated** | [MQTT Connection Test note](docs-obsidian/firmware-and-software/mqtt-connection-test.md) |
| **View GPS fixes on a live map** | [GPS Monitoring note](docs-obsidian/firmware-and-software/gps-monitoring.md) |
| **Measure power consumption** | [ESP32 Power Monitor note](docs-obsidian/firmware-and-software/esp32-power-monitor.md) |
| **Architectural decisions** | [ADR Records](docs-obsidian/adr/) |
| **Experiments & hardware docs** | [Experiment Index](docs-obsidian/experiments/README.md) & [docs-obsidian/hardware/](docs-obsidian/hardware/) |
| **AI agent coding rules** | [AI_CODING_GUIDE.md](docs-obsidian/AI_CODING_GUIDE.md) |
| **Writing and checking documents** | [AGENTS.md: Documents are a single source of truth](AGENTS.md#documents-are-a-single-source-of-truth) |
| **Domain glossary** | [CONTEXT.md](CONTEXT.md) |

---

## License

* **SPDX-License-Identifier**: `LicenseRef-Nordic-5-Clause`
* Built with **Zephyr RTOS** and **Nordic nRF Connect SDK v3.3.0**.
