# lte_still_tracker

Prototype LTE-primary tracker driven by the LIS2DH12 any-motion interrupt. What it
does and why: the
[firmware note](../../../docs-obsidian/firmware-and-software/lte-still-tracker.md) and
[ADR 0008](../../../docs-obsidian/adr/0008-lte-primary-activity-tracking.md).

**Status:** builds for `sparkfun_thing_plus/nrf9160/ns` on NCS v3.3.0. Not run on
hardware.

## Before building

Both files are git-ignored and must never be committed:

- `credentials/ca-cert.pem`: the broker root CA.
- `config/mqtt-credentials.conf`: `CONFIG_MQTT_BROKER_HOSTNAME`,
  `CONFIG_MQTT_BROKER_USERNAME`, and `CONFIG_MQTT_BROKER_PASSWORD`.

## Build and flash

Use the NCS v3.3.0 toolchain bundle described in `flash_gps_mqtt_tracker.sh`.

```sh
west build -p always -b sparkfun_thing_plus/nrf9160/ns myprojects/experiments/lte_still_tracker --sysbuild
west flash
```

Power-measurement build (no logging, no RTT, LED off):

```sh
west build -p always -b sparkfun_thing_plus/nrf9160/ns myprojects/experiments/lte_still_tracker --sysbuild -- -DEXTRA_CONF_FILE=release.conf
```

## Test

1. Capture the RTT log for the whole run, for example with `JLinkRTTLogger`, and
   keep it with the experiment that uses it.
2. After boot, expect a `boot` report, then `[STATE]` lines as the board is
   moved (`ROOST -> TRANSIT`) and left still (`TRANSIT -> LANDED`, then `SITE` or
   `ROOST` after the confirmation time).
3. Check that the reports arrive on `test/nrf91` in `gps_monitoring`.

Shorter timers for a bench test can go in an extra `.conf` file passed with
`-DEXTRA_CONF_FILE`, for example `CONFIG_STILL_APP_SITE_CONFIRM_SECONDS=60`.
