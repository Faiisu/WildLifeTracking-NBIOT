# ADR 0010: GNSS While Moving, LTE While Still

## Status
Accepted (2026-12-21), set by the user. Implemented in
[[firmware-and-software/gps-accel-tracker|gps_accel_tracker]]; not run on hardware.

**Still-state position source superseded by [ADR 0011](0011-gnss-first-while-still.md)** (2026-12-22).

Supersedes the schedule of [ADR 0009](0009-energy-aware-duty-schedule.md) (fixed LTE
period, GNSS only after coverage loss) and the LTE-first position source of
[ADR 0008](0008-lte-primary-activity-tracking.md).

## Context
The user's reasoning, not yet measured:

- A flying bird is high, with an open sky for GNSS and sun on the solar panel, so
  this is the best time to spend energy on accurate positions.
- A still bird may be under a tree or on the ground, where GNSS is slow or fails.
  A cell report still gives a coarse position there.

## Decision
- **Moving:** GNSS fixes only. Each fix goes to the backlog of
  [ADR 0005](0005-adaptive-stride-backlog-retention.md). LTE stays off.
- **Still:** LTE only. Send one cell report, then the stored GNSS track. Repeat the
  report on a timer while the bird stays still.
- **Landing during a GNSS search** ends that search.
- The LIS2DH12 window classifier decides between moving and still.
- LTE and GNSS never run at the same time.

## Consequences
- The GNSS track arrives after the bird stops, not live. On a long flight the
  backlog thins the track by its adaptive stride.
- **Open risk: soaring can look still.** The classifier measures vibration, not
  travel, and gliding is smooth ([ADR 0007](0007-activity-driven-wake-policy.md)).
  A glide longer than the still-confirmation time switches the tracker to LTE in
  flight. GNSS speed could veto that; it is not implemented.
- A bird feeding on the ground is active, so it is treated as moving.
- If a stop has no LTE coverage, the cell report is lost, but the GNSS track stays
  in the backlog for the next attempt.
- With the System OFF backend there is no timer, so a still bird reports once only.

## Verification needed
1. Classifier output in flapping, soaring, perching, and feeding.
2. GNSS time to fix while moving, and LTE success while still, on hardware.
