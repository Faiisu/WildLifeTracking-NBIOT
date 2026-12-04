---
title: GPS Monitoring Web Application
tags: [software, nodejs, mqtt, sqlite, leaflet, cell-geolocation]
category: software
app_path: myprojects/monitor-application/gps_monitoring
status: active
updated: 2026-12-04
---

# GPS Monitoring (`myprojects/monitor-application/gps_monitoring/`)

Local Node.js web application for subscribing to tracker MQTT payloads, resolving LTE Cell-IDs to coordinates, storing location history in SQLite (and optional PostgreSQL), and plotting live positions on a Leaflet map.

## Architecture

```mermaid
flowchart LR
    Tracker["nRF9160 Tracker"] -->|"Unified JSON (MQTTS :8883)"| Broker["MQTT Broker"]
    Broker -->|"Subscribe (default test/nrf91)"| Service["Node.js Service (server.js)"]
    Service -->|"gnss == null && lte != null"| Geo["CellGeolocator (cell-geolocation.js)"]
    Geo -->|"lat, lon, acc"| Service
    Service --> DB[("SQLite / PostgreSQL")]
    DB -->|"SSE /api/events"| UI["Leaflet Map Dashboard"]
```

## Unified Payload Support & Resolution Rule

Supports the **Unified Tracker MQTT Payload Schema (v1)** ([[api-contract/mqtt-payload-schema|MQTT Payload Schema]]) plus backward compatibility with legacy flat GNSS (`{"lat":...}`) and legacy flat LTE (`{"mcc":...}`) payloads:
- **`gnss != null`** (`source: "gnss"` or `"hybrid"`) → plots `gnss.lat`, `gnss.lon`, `gnss.acc` directly with **0** Cell Geolocation calls.
- **`gnss == null && lte != null`** (`source: "lte"`) → resolves via `cell-geolocation.js` with the configured provider. The provider list (OpenCelliD only as a local file, `opencellid_local`), which providers use neighbour cells, and the handling of payloads with neither object are in the [[api-contract/README#3. Cell Geolocation Resolution Contract|API Contract]].
- **Default subscription:** see the [[api-contract/README#1. MQTT Transport & Payload Contract|API Contract]] for the default topic and the publishers it does not receive.
- Persists `device_id` and `source` in SQLite (`data/locations.sqlite`) and renders `GNSS` / `LTE` / `HYBRID` badges in the UI ledger.

## Quick Start & Tests

```bash
cd myprojects/monitor-application/gps_monitoring
npm install
npm test      # 2026-12-04: 18 tests, 18 pass, 0 fail (Node v22.22.3)
npm start     # http://127.0.0.1:13000
```

> [!info]
> Broker settings are saved locally in git-ignored `data/mqtt-config.json` and passwords are never returned to the browser. See [[api-contract/README|API Contract]] for all REST and SSE endpoints.

## Related Notes
- [[api-contract/README|API Contract]]
- [[api-contract/mqtt-payload-schema|Unified MQTT Payload Schema]]
- [[firmware-and-software/README|Firmware and Software Catalog]]
