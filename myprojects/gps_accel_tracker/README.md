# GPS Accelerometer MQTT Tracker (`myprojects/gps_accel_tracker/`)

Build, flash, and run instructions. For architecture, state machine, Kconfig reference, and design context, see [docs-obsidian/firmware-and-software/gps-accel-tracker.md](../../docs-obsidian/firmware-and-software/gps-accel-tracker.md).

## Local Credentials Setup

```bash
cp myprojects/gps_accel_tracker/config/mqtt-credentials.conf.example \
   myprojects/gps_accel_tracker/config/mqtt-credentials.conf
# Edit config/mqtt-credentials.conf with your broker hostname, username, password
# Copy your broker root CA certificate to myprojects/gps_accel_tracker/credentials/ca-cert.pem
```

## Build

```bash
# 1. System ON Idle backend (tracker_sleep_idle.c, RAM adaptive-stride backlog)
west build -p always -b sparkfun_thing_plus/nrf9160/ns \
  myprojects/gps_accel_tracker --sysbuild

# 2. System OFF backend (tracker_sleep_sysoff.c, NVS flash adaptive-stride backlog)
west build -p always -b sparkfun_thing_plus/nrf9160/ns \
  myprojects/gps_accel_tracker --sysbuild -- -DEXTRA_CONF_FILE=sysoff.conf

# 3. Low-power measurement builds (disable RTT logging and status LED)
west build -p always -b sparkfun_thing_plus/nrf9160/ns \
  myprojects/gps_accel_tracker --sysbuild -- -DEXTRA_CONF_FILE=release.conf

west build -p always -b sparkfun_thing_plus/nrf9160/ns \
  myprojects/gps_accel_tracker --sysbuild -- -DEXTRA_CONF_FILE="sysoff.conf;release.conf"
```

## Flash and Monitor

```bash
west flash
# RTT logs on channel 0 (default build only; release.conf disables RTT):
/Applications/SEGGER/JLink/JLinkRTTLogger -Device nRF9160_xxAA -If SWD -Speed 4000 -RTTChannel 0 /tmp/gps_accel_rtt.log
```
