# ADR 0011: GNSS First While Still, LTE Cell Report as Fallback

## Status
Accepted (2026-12-22), set by the user. Implemented in
[[firmware-and-software/gps-accel-tracker|gps_accel_tracker]]; not run on hardware.

Supersedes the still-state position source of
[ADR 0010](0010-gnss-while-moving-lte-while-still.md). The rest of ADR 0010 stands.

## Context
The user wants GNSS to be the primary position source and LTE positioning the
fallback. LTE remains the only uplink, so a stop without coverage keeps the fixes in
the backlog of [ADR 0005](0005-adaptive-stride-backlog-retention.md).

## Decision
- Take a GNSS fix on each new stop, then periodically while the bird stays still.
- Use a shorter GNSS timeout while still than while moving.
- Send a cell report on an LTE cycle unless that cycle already has a new GNSS fix.
- A takeoff during the search ends it and skips the LTE cycle.

The interval and timeout are `CONFIG_TRACKER_STILL_GNSS_INTERVAL_S` and
`CONFIG_TRACKER_STILL_GNSS_TIMEOUT_SECONDS`.

## Consequences
- More energy per stop than ADR 0010, most of it when the sky view is poor and the
  search runs to its timeout. Not measured.
- With the System OFF backend there is one attempt per stop.
- The first LTE report of a stop is delayed by the GNSS search.

## Verification needed
1. Time to fix on a perched tracker, and whether the still timeout is long enough.
2. Takeoff detection during a search.
