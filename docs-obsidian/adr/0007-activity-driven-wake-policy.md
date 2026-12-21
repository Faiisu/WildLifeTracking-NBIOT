# ADR 0007: Activity-Driven Wake Policy for a Vulture Tracker

## Status
Proposed. Partly superseded by [ADR 0008](0008-lte-primary-activity-tracking.md), which makes
LTE the primary position source and replaces the GNSS cadence of `TRANSIT` below.
Nothing in this ADR is implemented in a tracker or validated. Experiment 0007 has one
user-reported bench run of the classifier and no recorded data (no RTT log was captured). The accelerometer half
(window classifier, hysteresis, immobile flag) exists only as the `POLICY` dry-run mode of
`myprojects/experiments/accel_awake_test`, which logs decisions and drives no radio. All thresholds,
intervals, and behavioral assumptions are **planned** values that must be
validated by [Experiment 0007](../experiments/0007-accel-wake-policy/README.md)
and reviewed by the biologists who own the study.

## Context
The tracker will be mounted on a vulture. Battery is the binding constraint, so
the device must sleep by default and spend GNSS and LTE energy only when the
resulting data is valuable. The data is valuable because a continuously tracked
vulture reveals:

1. **Carcass locations.** A vulture that lands and stays on the ground in
   daytime marks a candidate carcass site.
2. **Anomalies derived from carcass sites.** Many vultures converging on one
   place, repeated visits, or birds that stop moving at a site can indicate
   disease in livestock or wildlife, poisoning, poaching, or mass mortality.

[ADR 0002](0002-motion-triggered-gps.md) proposes a binary "motion wakes the
GPS" rule. That is too coarse for this use case: a bird in sustained flight, a
bird feeding at a carcass, and a bird perched at night need different fix
cadence and different upload behavior. The wake policy is therefore designed
backwards from the two outputs above.

Current code state: no accelerometer logic is integrated into
`gps_mqtt_tracker` or `gps_mqtt_stateControl`. `sleep_mode_psm` and
`sleep_mode_sys_off` contain an any-motion path (`CONFIG_SLEEP_APP_MOTION_WAKEUP`)
that is disabled by default, has not been verified on hardware, and cannot work as
configured, because their `prj.conf` sets `CONFIG_LIS2DH_TRIGGER_NONE=y`.
`accel_awake_test` exercises the any-motion interrupt on INT1.

## Decision
Adopt an activity-driven schedule in which the firmware decides **how often to
take a fix and when to upload**, and tags events with context. The firmware does
not decide "carcass" or "anomaly"; that is a server decision, because it needs
positions from many devices.

### Signals and where each decision is made

| Question | Signal on the device | Decided by |
| --- | --- | --- |
| Is the bird roosting or perched? | Accelerometer still, low-activity period | Firmware |
| Is it in sustained flight? | Accelerometer activity, confirmed by GNSS speed | Firmware, confirmed by GNSS |
| Did it land and stay in one place? | Activity drop after flight, then fixes within radius R for time T, daytime | Firmware flags, server confirms |
| Is it feeding on the ground? | Accelerometer bursts without displacement | Firmware flag (secondary) |
| Are several birds at the same place and time? | Positions of many devices | Server only |
| Is the bird itself dead or immobile? | No activity and no displacement for a long daytime period | Firmware flag, server alert |

### State model (proposed names, all intervals are Kconfig tunables)

| State | Entry condition | GNSS/LTE policy |
| --- | --- | --- |
| `ROOST` | Accelerometer still (night or low-activity period) | No GNSS. Wake on any-motion interrupt or a long heartbeat timer. Optional rare heartbeat fix. |
| `TRANSIT` | Sustained activity | GNSS at a medium interval. Fixes go to the backlog. Upload in batches. |
| `LANDED_CANDIDATE` | Activity drops after `TRANSIT`, daytime | Short burst of fixes at a tight interval to test whether the position stays within R for T. |
| `SITE_CONFIRMED` | Stayed within R for T | One site event (position, arrival time, dwell so far). Slower fixes while it stays. Dwell update on leaving. |
| `IMMOBILE_ALERT` | No activity and no displacement for a long daytime period | One alert with the last fix, then a slow heartbeat. |

Transitions use hysteresis (N consecutive confirming windows) and a minimum
interval between wakes so that single bumps or gusts cannot drain the battery.

### Wake mechanism
- **Hardware level:** the LIS2DH12 any-motion interrupt on INT1 (`P0.29`)
  wakes the CPU cheaply.
- **Software level:** after wake, classify a short window of acceleration
  magnitude (mean and variance of `|a|` relative to 1 g) as STILL or ACTIVE
  before spending GNSS or LTE energy.

### Reuse of existing mechanisms
- GPS-first radio sequencing is preserved: LTE stays deactivated while GNSS
  acquires.
- The outage backlog and QoS 1 `PUBACK` eviction
  ([ADR 0005](0005-adaptive-stride-backlog-retention.md)) cover weak coverage
  in remote areas.
- The payload extension needed for activity state, site events, and immobile
  alerts is **not** part of this decision. It requires a follow-up ADR that
  extends [ADR 0006](0006-unified-telemetry-json-schema.md); the payload must not
  change silently.

## Consequences
- Fix cadence follows behavior instead of a fixed `CONFIG_TRACKER_PERIODIC_INTERVAL`,
  which can reduce GNSS and LTE energy while the bird roosts. The size of the
  saving is **not measured**.
- Clustering across birds belongs in `gps_monitoring`, not in firmware.
- Risk: soaring flight is smooth, so accelerometer variance may look like STILL
  while the bird is moving. GNSS speed may be needed as a second signal at an
  energy cost.
- Risk: remote areas may have no LTE-M or NB-IoT coverage for long periods; the
  40-entry backlog may be too small for multi-day outages.
- Dwell time T and radius R depend on species and GNSS accuracy. They are inputs
  from the researchers, not engineering guesses.
- Device mass, ethics review, and permits gate any deployment and are outside this
  ADR (see [tracker mass constraint](../hardware/tracker-mass-constraint.md)).

## References
- [Experiment 0007: Accelerometer wake policy](../experiments/0007-accel-wake-policy/README.md)
- [ADR 0002: Motion-Triggered GPS Acquisition](0002-motion-triggered-gps.md)
- [ADR 0005: Adaptive Stride Backlog Retention](0005-adaptive-stride-backlog-retention.md)
- [ADR 0006: Unified Telemetry JSON Schema](0006-unified-telemetry-json-schema.md)
- [LIS2DH12 hardware guide](../hardware/lis2dh12.md)
