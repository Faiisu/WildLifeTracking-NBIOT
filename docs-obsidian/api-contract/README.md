---
title: API Contract
tags: [api-contract, mqtt, json, rest, sse, cell-geolocation]
category: api-contract
updated: 2026-12-04
---

# API Contract

Interface contracts between the **nRF9160 tracker firmware**, the **MQTT broker**, the **[[firmware-and-software/gps-monitoring|gps_monitoring]] Node.js backend**, and external **Cell Geolocation APIs**.

## 1. MQTT Transport & Payload Contract

- **Full schema & examples:** [[api-contract/mqtt-payload-schema|Unified MQTT JSON Payload Schema (v1)]]
- **Protocol:** MQTT 3.1.1 over TLS 1.2 (`CONFIG_MQTT_LIB_TLS=y`, port `8883`, modem `sec_tag = 24`)
- **Authentication:** Username + password (git-ignored `config/mqtt-credentials.conf`) + server root CA (`credentials/ca-cert.pem`)
- **Client ID and publish topic per app** (`CONFIG_MQTT_CLIENT_ID` and `CONFIG_MQTT_PUB_TOPIC`; an empty client ID becomes `"nrf-<IMEI>"` via `AT+CGSN`):

| App | Set in | Client ID | Publish topic | QoS |
| :--- | :--- | :--- | :--- | :---: |
| `gps_mqtt_tracker` | `config/mqtt.conf` | `WLTK01` | `test/nrf91` | 1 |
| `gps_mqtt_stateControl` | `config/mqtt.conf` | `WLTK01` | `test/nrf91` | 1 |
| `lte_mqtt_tracker` | `config/mqtt.conf` | empty → `nrf-<IMEI>` | `test/nrf91/cell` | 1 |
| `lte_vs_gnss_compare` | `prj.conf` | `WLTK01` | `test/nrf91` | 1 |
| `sleep_mode_psm` | `prj.conf` | `WLTK01` | `test/nrf91` | 1 |
| `sleep_mode_sys_off` (LTE flow only, `CONFIG_SLEEP_APP_CYCLE_TEST=n`) | `prj.conf` | `WLTK01` | `test/nrf91` | 1 |
| `lte_still_tracker` | `prj.conf` | empty → `nrf-<IMEI>` | `test/nrf91` | 1 |
| `mqtt_connection_test` | `config/mqtt.conf` (`CONFIG_MQTT_TEST_*`) | `mqtt-connection-test` | `test/nrf91` (static string, not the schema) | 0 |

- **QoS 1:** a backlog entry is evicted only after `PUBACK`.
- **Monitor subscription:** [[firmware-and-software/gps-monitoring|gps_monitoring]] subscribes by default to exactly `test/nrf91` (`DEFAULT_CONFIG.topic` in `server.js`; changeable in its settings). With that default it does not receive `lte_mqtt_tracker` reports, which go to `test/nrf91/cell`.

## 2. Monitor Backend HTTP & SSE API (`gps_monitoring/server.js`)

| Method | Endpoint | Purpose |
| :--- | :--- | :--- |
| `GET` | `/api/status` | Current MQTT state, redacted broker config, provider status, latest telemetry summary. |
| `GET` | `/api/locations` | Location history: the most recent `limit` rows (default `500`, maximum `5000`) of the in-memory history, which is loaded from SQLite at startup. Each row has `id`, `lat`, `lon`, `alt`, `acc`, `deviceTime`, `receivedAt`, `topic`, `deviceId`, `source`. No cell metadata is stored. LTE-resolved rows have `alt: 0`, and their `deviceTime` is the time of resolution. |
| `PUT` | `/api/config` | Saves MQTT config to `data/mqtt-config.json` and PostgreSQL config to `data/postgres-config.json`; when the body has `cellGeoProvider`, also saves Cell Geolocation config to `data/cell-geo-config.json`. Then reconnects. |
| `POST` | `/api/test/mqtt` | Tests MQTT connectivity without replacing active session. |
| `POST` | `/api/test/postgres` | Tests optional PostgreSQL connection. |
| `POST` | `/api/test/cell-geo` | Tests configured Cell Geolocation provider (`cell-geolocation.js`). |
| `POST` | `/api/connect` | Connects live MQTT subscriber. |
| `POST` | `/api/disconnect` | Disconnects live MQTT subscriber. |
| `POST` | `/api/locations/clear` | Clears stored SQLite location history. |
| `GET` | `/api/events` | Server-Sent Events (SSE) stream pushing live fixes and status updates to Leaflet UI. |

## 3. Cell Geolocation Resolution Contract

- **`gnss != null`** (`source: "gnss"` or `"hybrid"`) → plot `gnss` directly (**0** Cell Geolocation API calls).
- **`gnss == null && lte != null`** (`source: "lte"`) → resolve `lte` (`mcc`, `mnc`, `tac`, `cid`, `rsrp`, `ncells`) via `cell-geolocation.js`.
- **`gnss == null && lte == null`** → the message is ignored and counted as invalid.
- **Providers** (`CELL_GEO_PROVIDERS`): `none`, `unwiredlabs`, `google`, `nrfcloud`, `opencellid_local` (an OpenCelliD export as a local CSV or SQLite file; serving cell only).
- **Neighbour cells:** the Google and UnwiredLabs resolvers send only neighbour cells that have a `cid`. Firmware `ncells` entries have `earfcn`, `pci`, `rsrp`, `rsrq` and no `cid`, so with current firmware only the nRF Cloud resolver uses neighbour cells (as `nmr`, by `earfcn` and `pci`); the others resolve from the serving cell alone.

## 4. Proposed extensions (not implemented)

[[adr/0007-activity-driven-wake-policy|ADR 0007]] would add activity state, site events, and immobile alerts to the payload. The field names and schema are **not defined**; a follow-up ADR extending [[adr/0006-unified-telemetry-json-schema|ADR 0006]] must specify them first. Clustering of positions across devices (candidate carcass sites, unusual gatherings) would be a responsibility of [[firmware-and-software/gps-monitoring|gps_monitoring]], not of the firmware.

---
Back to [[README|Documentation Hub]]
