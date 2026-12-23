---
title: GPS Monitoring Web Application
tags: [software, nodejs, mqtt, sqlite, leaflet, cell-geolocation]
category: software
app_path: myprojects/monitor-application/gps_monitoring
status: active
updated: 2026-12-14
---

# GPS Monitoring (`myprojects/monitor-application/gps_monitoring/`)

Local Node.js web application for subscribing to multi-device tracker MQTT payloads, resolving LTE Cell-IDs to coordinates, inspecting live raw MQTT telemetry and parse/geolocation errors, storing location and LTE cell history in SQLite (and optional PostgreSQL), and plotting live routes on a Leaflet map.

## Architecture

```mermaid
flowchart LR
    Tracker["nRF9160 Trackers"] -->|"Unified JSON (MQTTS :8883)"| Broker["MQTT Broker"]
    Broker -->|"Subscribe (default test/nrf91/#)"| Service["LocationService (src/telemetry-service.js)"]
    Service -->|"gnss == null && lte != null"| Geo["CellGeolocator (src/cell-geolocation.js)"]
    Geo -->|"lat, lon, acc + lte metadata"| Service
    Service --> DB[("SQLite / PostgreSQL (src/storage.js)")]
    Service -->|"SSE /api/events + /api/messages"| UI["Multi-Device Map & Live Inspector (public/js/)"]
```

### Module Layout

- `server.js` — CLI entrypoint and public API exports
- `src/config.js` — Config defaults (`test/nrf91/#`), validation, atomic persistence, secret redaction
- `src/payload.js` — Unified Schema v1 + legacy flat GNSS/LTE parser and raw inspector preview extractor
- `src/cell-geolocation.js` — `CellGeolocator` and `LocalOpenCellIdStore` (`unwiredlabs`, `google`, `nrfcloud`, `opencellid_local`)
- `src/storage.js` — `SqliteLocationStore` (auto-migrates `data/locations.sqlite` to persist `uptime_ms` and `lte_json`) and optional `PostgresLocationStore`
- `src/telemetry-service.js` — `LocationService` managing MQTT lifecycle, Live Raw MQTT & Error Inspector ring buffer (200 entries), and SSE broadcasts
- `src/http-server.js` — HTTP router and static asset / Leaflet vendor server
- `public/js/` — Modular browser UI (`main.js`, `map-controller.js`, `panels.js`, `settings.js`, `format.js`) with multi-device coloring/filtering, LTE cell telemetry bar, and Live MQTT Inspector tab

## Unified Payload Support & Resolution Rule

Supports the **Unified Tracker MQTT Payload Schema (v1)** ([[api-contract/mqtt-payload-schema|MQTT Payload Schema]]) plus backward compatibility with legacy flat GNSS (`{"lat":...}`) and legacy flat LTE (`{"mcc":...}`) payloads:
- **`gnss != null`** (`source: "gnss"` or `"hybrid"`) → plots `gnss.lat`, `gnss.lon`, `gnss.acc` directly with **0** Cell Geolocation calls.
- **`gnss == null && lte != null`** (`source: "lte"`) → resolves via `src/cell-geolocation.js` with the configured provider and retains serving/neighbor cell metadata (`lte`) on the stored fix. See the [[api-contract/README#3. Cell Geolocation Resolution Contract|API Contract]] for provider details.
- **Live Raw MQTT & Error Inspector:** every incoming MQTT message (plotted, invalid JSON, or unresolved LTE report) is streamed to the Live MQTT tab with its error detail, parsed LTE cell chips, and expandable raw JSON.
- **Default subscription:** see the [[api-contract/README#1. MQTT Transport & Payload Contract|API Contract]] for the default wildcard topic (`test/nrf91/#`). Existing local `data/mqtt-config.json` files keep their saved topic until changed in Connections.

## Quick Start & Tests

```bash
cd myprojects/monitor-application/gps_monitoring
npm install
npm test      # 2026-12-14: 10 tests, 10 pass, 0 fail (Node v22.22.3)
npm start     # http://127.0.0.1:13000
```

> [!info]
> Broker settings are saved locally in git-ignored `data/mqtt-config.json` and passwords are never returned to the browser. See [[api-contract/README|API Contract]] for all REST and SSE endpoints.

## Related Notes
- [[api-contract/README|API Contract]]
- [[api-contract/mqtt-payload-schema|Unified MQTT Payload Schema]]
- [[firmware-and-software/README|Firmware and Software Catalog]]
