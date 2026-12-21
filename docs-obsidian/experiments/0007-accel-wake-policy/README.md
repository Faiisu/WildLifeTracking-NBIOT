[Back to project README](../../../README.md) | [Experiment index](../README.md)

# Experiment 0007: Accelerometer wake policy for a vulture tracker

## Question and status

- Status: In progress
- Evidence type: **User-reported** bench run ([run 001](runs/run-001.md)): the user
  reported on 2026-12-04 that state classification from the accelerometer works.
  No RTT log was captured and no data is labeled, so every threshold and rate on this page
  is still **Planned** or **Illustrative** and is not a result.
- Owner and dates: Not assigned. Run 001 reported 2026-12-04.
- Question: Can the LIS2DH12 any-motion interrupt plus a short window classifier
  (STILL versus ACTIVE) separate roosting, flight, and landed-on-ground behavior
  well enough to drive the state model in
  [ADR 0007](../../adr/0007-activity-driven-wake-policy.md)?
- Decision supported: [ADR 0007](../../adr/0007-activity-driven-wake-policy.md)
  (Proposed). Also informs [ADR 0002](../../adr/0002-motion-triggered-gps.md).

## Alternatives

| Alternative | Changed variable | Expected benefit | Trade-off |
| --- | --- | --- | --- |
| A: interrupt only | Wake on any-motion interrupt, no window classifier | Simplest, lowest CPU use | Single bumps and gusts may wake the board |
| B: interrupt + window classifier | Add mean/variance of `|a|` over a window, hysteresis, minimum wake interval | Fewer false wakes | More code and RAM; may misread smooth soaring flight as STILL |
| C: B + GNSS speed check | Confirm flight with a GNSS-derived speed | Handles smooth soaring | Spends GNSS energy before deciding |

## Decision criteria

Provisional, to be fixed with the researchers before collecting evidence:

- Functional: the classifier reports ACTIVE for recorded flight and ground
  activity, STILL for recorded roosting, with a stated false-wake rate.
- Cost: the number of wakes per day stays under a budget derived from the battery
  capacity (budget **to be defined**; none chosen).
- Evidence sufficiency: recordings from more than one session and more than one
  individual or surrogate.

## Method and controls

Planned. Record hardware, firmware commit and dirty changes, NCS version, the
effective `prj.conf` and overlays, range, ODR, and thresholds for every run.

1. Build `myprojects/experiments/accel_awake_test` (no LTE, no MQTT) and flash it.
2. **Interrupt check:** in `INT_TEST` mode, confirm events on tap and shake and
   no events when still. Repeat at several threshold values.
3. **Recording:** in `STREAM` mode, log `t_ms, x, y, z, |a|` (mg) over a J-Link RTT
   capture for each activity: still, handheld walking, hand-flapping, drop and
   hold, and any available surrogate (for example a glider or a captive bird,
   subject to permits).
4. **Dry-run policy:** in `POLICY` mode, record state transitions and the
   `WOULD WAKE` / `WOULD SLEEP` decisions for the same activities.
5. Replay the `STREAM` recordings offline to tune thresholds, and keep the
   tuning script with the run.

Timestamps are device uptime in milliseconds as printed by the firmware; record
how the RTT capture clock was aligned.

## Runs and evidence

- [Run 001](runs/run-001.md): first hardware run of `accel_awake_test`,
  user-reported; no RTT log was captured.

For the next collection session, create `runs/run-002.md` and record the raw-data
path, archive location, SHA-256 checksum, units, and excluded cycles. Capture the
RTT output with `JLinkRTTLogger`
([command](../../firmware-and-software/README.md#4-build--j-link-rtt-quick-reference))
for the whole session, write it into this experiment's `data/` folder instead of
`/tmp`, and note the applied motion with times so the `POLICY` decisions can be
labeled.

## Analysis

Not performed. Planned: per-activity distribution of `|a| - 1 g` variance, and a
confusion table of classifier state versus labeled activity. Report counts, not
only percentages, and name the denominator.

## Results

| Alternative | Metric and units | Successful / attempted cycles | Mean | Variation | Evidence |
| --- | --- | --- | --- | --- | --- |
| A | False wakes per hour | Not measured | Not measured | Not measured | None |
| B | False wakes per hour | Not measured | Not measured | Not measured | None |
| C | False wakes per hour | Not measured | Not measured | Not measured | None |

## Conclusion and limitations

No conclusion. Known limitations of the planned method: bench and surrogate
motion may not resemble real vulture flight; smooth soaring is the main
unverified case; GNSS accuracy and the dwell time and radius for a carcass site
are not set.

## Decision and follow-up

Pending. Follow-ups: payload extension ADR, server-side clustering in
`gps_monitoring`, and a separate plan to port a validated policy into
`gps_mqtt_tracker`.

## See also

- [Experiment index](../README.md)
- [ADR 0007](../../adr/0007-activity-driven-wake-policy.md)
- [LIS2DH12 hardware guide](../../hardware/lis2dh12.md)
