# Unified Tracker MQTT Payload Schema (v1)

This document defines the unified JSON payload standard shared by **LTE Cell-ID** and **GNSS** positioning reports so downstream MQTT subscribers, databases, and map frontends can parse all messages with a single schema.

## Top-Level Structure

| Field | Type | Description |
| :--- | :--- | :--- |
| `device_id` | `string` | Tracker MQTT client ID (e.g., `"WLTK01"` or `"nrf-<IMEI>"`). |
| `uptime_ms` | `integer` | Device monotonic uptime (`k_uptime_get()`) in milliseconds, counted from the latest boot. The moment it is taken differs per app; see [`uptime_ms` per app](#uptime_ms-per-app). |
| `source` | `string` | Which positioning subsystems are populated: `"lte"`, `"gnss"`, or `"hybrid"`. The schema allows `"hybrid"`, but no firmware sends it today (see [Implementations](#implementations)). `gps_mqtt_stateControl` sends `"gnss"` with both objects `null` when it has no fix. |
| `gnss` | `object \| null` | GNSS PVT fix object, or `null` when only LTE data is reported. |
| `lte` | `object \| null` | LTE serving and neighbor cell object, or `null` when only GNSS data is reported. |

### `uptime_ms` per app

| App | When `uptime_ms` is taken |
| :--- | :--- |
| `gps_mqtt_tracker` | When a valid GNSS PVT fix is acquired. Every cycle starts from a System OFF cold boot. |
| `gps_accel_tracker` | GNSS fix: when the fix is acquired. Cell report: when the cell measurement result arrives. |
| `gps_mqtt_stateControl` | When the app enters the `FIX` state, with or without a fix. |
| `lte_mqtt_tracker`, `sleep_mode_psm`, `sleep_mode_sys_off` | When the neighbour cell measurement result arrives. In `lte_mqtt_tracker` and `sleep_mode_sys_off` every cycle starts from a cold boot. |
| `lte_vs_gnss_compare` | LTE publishes: when the cell measurement result arrives. GNSS-only publishes: when the payload is formatted, just before publishing (not the fix time; use `gnss.time` for that). |
| `lte_still_tracker` | The same as `lte_vs_gnss_compare`. A GNSS fix sent later from the RAM backlog gets the uptime of that later publish. |

## `gnss` Object (or `null`)

| Field | Type | Units / Notes |
| :--- | :--- | :--- |
| `lat` | `number` | Latitude in decimal degrees (`%.6f`). |
| `lon` | `number` | Longitude in decimal degrees (`%.6f`). |
| `alt` | `number` | Altitude above sea level in meters (`%.1f`). |
| `acc` | `number` | Estimated horizontal accuracy radius in meters (`%.1f`). |
| `time` | `string` | UTC fix timestamp in ISO-8601 format (`YYYY-MM-DDTHH:MM:SSZ`). |

## `lte` Object (or `null`)

| Field | Type | Units / Notes |
| :--- | :--- | :--- |
| `mcc` | `integer` | Mobile Country Code (e.g., `520` for Thailand). |
| `mnc` | `integer` | Mobile Network Code (e.g., `3` for AIS). |
| `tac` | `integer \| null` | Tracking Area Code (`null` if unavailable). |
| `cid` | `integer` | Serving E-UTRAN Cell ID. |
| `earfcn` | `integer` | E-UTRA Absolute Radio Frequency Channel Number. |
| `pci` | `integer` | Physical Cell ID. |
| `rsrp` | `integer \| null` | Reference Signal Received Power in dBm (`null` if invalid). |
| `rsrq` | `integer \| null` | Reference Signal Received Quality index (`null` if invalid). |
| `ncells` | `array` | Neighbor cell list (`earfcn`, `pci`, `rsrp`, `rsrq`); empty `[]` if none. |

## Examples

### 1. LTE Only (`gnss` is `null`)

```json
{
  "device_id": "WLTK01",
  "uptime_ms": 12637,
  "source": "lte",
  "gnss": null,
  "lte": {
    "mcc": 520,
    "mnc": 3,
    "tac": 950,
    "cid": 159260272,
    "earfcn": 3600,
    "pci": 242,
    "rsrp": -80,
    "rsrq": 12,
    "ncells": [
      { "earfcn": 3600, "pci": 243, "rsrp": -92, "rsrq": 10 }
    ]
  }
}
```

### 2. GNSS Only (`lte` is `null`)

```json
{
  "device_id": "WLTK01",
  "uptime_ms": 48210,
  "source": "gnss",
  "gnss": {
    "lat": 13.756331,
    "lon": 100.501765,
    "alt": 12.5,
    "acc": 3.2,
    "time": "2026-11-25T13:30:00Z"
  },
  "lte": null
}
```

### 3. Hybrid (Both `gnss` and `lte` populated)

The schema and `gps_monitoring` accept this form, but no firmware publishes it today.

```json
{
  "device_id": "WLTK01",
  "uptime_ms": 51400,
  "source": "hybrid",
  "gnss": {
    "lat": 13.756331,
    "lon": 100.501765,
    "alt": 12.5,
    "acc": 3.2,
    "time": "2026-11-25T13:30:00Z"
  },
  "lte": {
    "mcc": 520,
    "mnc": 3,
    "tac": 950,
    "cid": 159260272,
    "earfcn": 3600,
    "pci": 242,
    "rsrp": -78,
    "rsrq": 11,
    "ncells": []
  }
}
```

## Backend Resolution Rule

1. If `gnss != null`, plot `gnss.lat`, `gnss.lon`, and `gnss.acc` directly.
2. Otherwise, if `lte != null`, resolve `lte` via a Cell Geolocation provider to obtain `lat`, `lon`, and `accuracy`. The providers, and which of them use the neighbour cells in `ncells`, are listed in the [[api-contract/README#3. Cell Geolocation Resolution Contract|API Contract]].
3. If both `gnss` and `lte` are `null`, `gps_monitoring` ignores the message as invalid. `gps_mqtt_stateControl` publishes exactly this form (`"source":"gnss","gnss":null,"lte":null`) when it has no fix, so those reports never reach the map.

## Implementations

- **Firmware publishers** (no app publishes `"hybrid"` today):
  - [`myprojects/experiments/gps_mqtt_tracker/src/tracker_mqtt.c`](../../myprojects/experiments/gps_mqtt_tracker/src/tracker_mqtt.c) (`source: "gnss"`, `lte: null`)
  - [`myprojects/experiments/gps_mqtt_stateControl/src/tracker_mqtt.c`](../../myprojects/experiments/gps_mqtt_stateControl/src/tracker_mqtt.c) (`source: "gnss"`, `lte: null`; with no fix, `source: "gnss"` and both `gnss` and `lte` `null`)
  - [`myprojects/lte_mqtt_tracker/src/tracker_mqtt.c`](../../myprojects/lte_mqtt_tracker/src/tracker_mqtt.c) (`source: "lte"`, `gnss: null`)
  - [`myprojects/experiments/sleep_mode_psm/src/tracker_mqtt.c`](../../myprojects/experiments/sleep_mode_psm/src/tracker_mqtt.c) (`source: "lte"`, `gnss: null`)
  - [`myprojects/experiments/sleep_mode_sys_off/src/tracker_mqtt.c`](../../myprojects/experiments/sleep_mode_sys_off/src/tracker_mqtt.c) (`source: "lte"`, `gnss: null`)
  - [`myprojects/experiments/lte_still_tracker/src/tracker_mqtt.c`](../../myprojects/experiments/lte_still_tracker/src/tracker_mqtt.c) (`source: "lte"` for cell reports, `"gnss"` for the site refine and no-coverage fallback fixes; one of the two per call)
  - [`myprojects/lte_vs_gnss_compare/src/tracker_mqtt.c`](../../myprojects/lte_vs_gnss_compare/src/tracker_mqtt.c) (`source: "lte"` from stage 1, `"gnss"` from stage 2; the formatter can emit `"hybrid"`, but `main.c` passes only one of `gnss` and `lte` per call)
  - [`myprojects/gps_accel_tracker/src/tracker_mqtt.c`](../../myprojects/gps_accel_tracker/src/tracker_mqtt.c) (`source: "gnss"` for stored fixes, `"lte"` for cell reports while still; one of the two per message)
- **Software (MQTT subscriber & map UI):**
  - [`myprojects/monitor-application/gps_monitoring/server.js`](../../myprojects/monitor-application/gps_monitoring/server.js), [`src/payload.js`](../../myprojects/monitor-application/gps_monitoring/src/payload.js), & [`src/cell-geolocation.js`](../../myprojects/monitor-application/gps_monitoring/src/cell-geolocation.js) (supports unified `gnss`/`lte`/`hybrid` + backward-compatible legacy flat payloads)
