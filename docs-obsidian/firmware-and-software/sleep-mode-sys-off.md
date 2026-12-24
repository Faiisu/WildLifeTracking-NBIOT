---
title: Sleep Mode 2 — nRF9160 System OFF
tags: [firmware, sleep-mode, system-off, lte, mqtt, power-testing]
category: firmware
app_path: myprojects/experiments/sleep_mode_sys_off
status: hardware-tested
updated: 2026-12-24
---

# Sleep Mode 2: nRF9160 System OFF (`myprojects/experiments/sleep_mode_sys_off/`)

System 2 deep-sleep firmware entering **nRF9160 System OFF** via `sys_poweroff()` (`CONFIG_POWEROFF=y`). It has two flows, selected by `CONFIG_SLEEP_APP_CYCLE_TEST`:

- **Power cycle test (default since 2026-12-04, `y`):** awake for a fixed time, System OFF for a fixed time, repeated. **Run on hardware on 2026-12-04;** cycle timing and System OFF power are in [experiment 0006, run 003](../experiments/0006-lte-vs-gnss-and-sleep-power/runs/run-003.md); [run 005](../experiments/0006-lte-vs-gnss-and-sleep-power/runs/run-005.md) checks the cycles against the event log.
- **LTE flow (`n`):** one LTE Cell-ID + MQTT upload, then System OFF until `MODE`. This is the flow that was run on hardware.

## Power Cycle Test (`CONFIG_SLEEP_APP_CYCLE_TEST=y`)

1. Cold boot, reset cause logged, external flash put into deep power-down.
2. **Awake:** the CPU runs busy (`k_busy_wait`) for `CONFIG_SLEEP_APP_CYCLE_AWAKE_SECONDS` (default 10) with LED0 on. The modem library is never initialized, so the modem stays off.
3. **Arm the timer:** System OFF on the nRF9160 has no timer wake, only GPIO DETECT and reset. The LIS2DH12 serves as the timer instead, configured over I2C directly (the Zephyr driver does not expose the FIFO): 1 Hz low-power sampling, FIFO mode with the watermark at `CONFIG_SLEEP_APP_CYCLE_SLEEP_SECONDS` samples (default 10, maximum 32), the watermark routed to INT1 (`P0.29`), and motion interrupts off. Switching the FIFO to bypass first empties it and releases INT1. The app checks that INT1 is low, then arms level sense on it. `MODE` (`sw0`) is armed too.
4. **System OFF:** `sys_poweroff()`. When the FIFO passes the watermark, INT1 goes high, the board cold-boots, and step 1 runs again.

The sleep time follows the LIS2DH12 internal oscillator and may differ from the setting by about one sample; measure it from the power trace. The cycle needs the 3.3 V rail, and so the LIS2DH12, to stay powered in System OFF; on the project board it did (run 003). If it does not, the board stays off until `MODE` is pressed.

**Serial log (default build, both flows; `release.conf` turns logging and the UART off):** UART0 at 115200 8N1 (TX `P0.06`, RX `P0.05`) through the USB-C serial bridge, on macOS `/dev/tty.SLAB_USBtoUART`, for example `screen /dev/tty.SLAB_USBtoUART 115200`. RTT is off (`CONFIG_USE_SEGGER_RTT=n`). The log shows a banner, the reset cause, the INT1 level at boot (`high` means the LIS2DH12 timer woke the board; `low` means power-on, reset, or `MODE`), the boot time, one `[CYCLE] awake n/N s` line per second, and `[CYCLE] SYSTEM OFF` with the uptime. The busy loop never yields, so the app processes the deferred log queue itself (`LOG_PROCESS()`) after each line. Before `sys_poweroff()` the app suspends UART0 so its pins stop driving the bridge. The serial port stays open across wakes because the bridge is on the USB side. With USB connected the board runs from VBUS, so the battery-path power monitor does not see the board current; take power figures from the `release.conf` build on battery only, without USB or a debugger (with a debugger attached the nRF9160 only emulates System OFF).

### Event Log in Flash (`CONFIG_SLEEP_APP_EVENT_LOG`, default `y`)

The board records its own cycles, including in the `release.conf` build, so a power trace can be checked against what the firmware did. `src/event_log.c` appends two 16-byte records per cycle to the `nvs_storage` partition (64 KB of internal flash at `0xd8000`):

- `BOOT`: the wake source (`timer`, `MODE`, `power-on`, `reset pin`, `software`, `debugger`, `other`). `timer` means INT1 was already high, sampled before the LIS2DH12 driver resets the sensor.
- `SLEEP`: the uptime just before System OFF and the result of arming the timer (`ok` or a negative errno).

The log survives System OFF, power loss, and reflashing an image that does not use that partition for something else. When it is full, the oldest 4 KB (256 records) is erased. There is no wall clock: uptime restarts at every boot and the time spent in System OFF is not recorded, so take sleep duration from the power trace.

Read it over J-Link with the board powered, from the repository root, with `nrfutil` on the `PATH` or passed as `--nrfutil <path>`:

```bash
python3 myprojects/experiments/sleep_mode_sys_off/tools/read_event_log.py --csv log.csv
```

Read after the measurement, not during it: an attached debugger makes System OFF emulated until the board is power-cycled. Reading did not disturb the cycle on the bench (2026-12-24), but halting the CPU with J-Link Commander during the awake phase stopped the cycle until a reset.

Host test, which runs the real writer against the real decoder: `python3 myprojects/experiments/sleep_mode_sys_off/tests/test_event_log.py`.

Setting `CONFIG_SLEEP_APP_CYCLE_TEST=n` without removing the two cycle lines from `prj.conf` gives a harmless Kconfig warning for each.

## LTE Flow (`CONFIG_SLEEP_APP_CYCLE_TEST=n`)

> [!important]
> **System OFF constraints:** All internal timers and RAM contents are cleared on `sys_poweroff()`. Wake-up performs a full cold boot (`RESET_LOW_POWER_WAKE`). In the LTE flow, wake-up is armed on the **`MODE` button (`sw0`, `P0.12`)** with `LIS2DH12` powered down (`ODR=0`). The `LIS2DH12` (`P0.29`) can also wake it: the power cycle test does so ([run 003](../experiments/0006-lte-vs-gnss-and-sleep-power/runs/run-003.md)), which contradicts the earlier assumption that this needs `JMP2 = Always on` (see [[hardware/power-source-startup-troubleshooting|External Power & Power-Latch]]).

### State Flow

```mermaid
stateDiagram-v2
    [*] --> STATE_START: Cold boot / wake from System OFF
    STATE_START --> STATE_CONNECT_LTE
    STATE_CONNECT_LTE --> STATE_GET_LOCATION: LTE registered (<= 30 s)
    STATE_CONNECT_LTE --> STATE_SYSTEM_OFF: Not found in 30 s (direct)
    STATE_GET_LOCATION --> STATE_MQTT_SEND: Cell location OK
    STATE_GET_LOCATION --> STATE_SYSTEM_OFF: Measurement failed
    STATE_MQTT_SEND --> STATE_SYSTEM_OFF: Unified JSON published (QoS 1) & disconnected
    STATE_SYSTEM_OFF --> [*]: Modem shutdown + arm MODE (sw0) -> sys_poweroff()
```

- **At boot:** `suspend_external_flash()` puts the `W25Q32JV` flash into deep power-down once, before modem init.
- **Clean shutdown (`STATE_SYSTEM_OFF`):** `shutdown_modem_cleanly()` (`lte_lc_power_off()` → `nrf_modem_lib_shutdown()`) → `arm_accel_sys_off_wakeup()` (default `CONFIG_SLEEP_APP_MOTION_WAKEUP=n`: `LIS2DH12` ODR=0) → `arm_button_sys_off_wakeup()` (waits for `MODE` release, arms `GPIO_INT_LEVEL_ACTIVE` on `sw0`, `P0.12`) → `sys_poweroff()`.
- **MQTT Payload:** Unified schema (`source: "lte"`, `gnss: null`). See [[api-contract/mqtt-payload-schema|Unified MQTT Payload Schema]].

## Build

```bash
west build -p always -b sparkfun_thing_plus/nrf9160/ns \
  myprojects/experiments/sleep_mode_sys_off --sysbuild

# Release / microamp measurement build
west build -p always -b sparkfun_thing_plus/nrf9160/ns \
  myprojects/experiments/sleep_mode_sys_off --sysbuild -- -DEXTRA_CONF_FILE=release.conf
```

Flash with `west flash --softreset`. On the bench J-Link (2026-12-24) the default pin reset left the CPU halted after flashing, so the cycle did not start until another reset or a power cycle.

## Related Notes
- [[firmware-and-software/sleep-mode-psm|Sleep Mode 1: System ON Idle + PSM]]
- [[hardware/power-source-startup-troubleshooting|External Power & Power-Latch]]
- [[experiments/0006-lte-vs-gnss-and-sleep-power/README|Experiment 0006: LTE vs GNSS & Sleep Power]]
