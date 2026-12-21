# ADR 0008: LTE-Primary Activity-Driven Tracking

## Status
**LTE-first position source superseded by [ADR 0010](0010-gnss-while-moving-lte-while-still.md)** (2026-12-21).

Proposed (2026-12-04). Partly implemented in
[[firmware-and-software/lte-still-tracker|lte_still_tracker]], which builds but has not
run on hardware. All thresholds and intervals are **planned**, untuned values.

**Partly superseded by [ADR 0009](0009-energy-aware-duty-schedule.md)** (2026-12-04):
the report timing (a fixed 10 min LTE period) and the GNSS use (no site refine; GNSS
only after 3 hours without LTE). The rest of this ADR still applies.

This ADR supersedes two parts of [ADR 0007](0007-activity-driven-wake-policy.md):
the GNSS fix cadence in `TRANSIT`, and the GNSS-first choice of position source.
The goals, the server-side decisions, and the open risks of ADR 0007 still apply.

## Context
ADR 0007 spends GNSS energy in every state that needs a position. In
[experiment 0006, run 002](../experiments/0006-lte-vs-gnss-and-sleep-power/runs/run-002.md),
one LTE report cost far less energy than one GNSS tracking window. Cell positions
are coarse, but only one output needs a precise position: the candidate carcass
site. The server already resolves cell reports to positions
([API contract, section 3](../api-contract/README.md#3-cell-geolocation-resolution-contract)),
so the firmware does not need to.

## Decision

### Position source
- **LTE cell reports are the primary position source.** The firmware sends the
  serving and neighbor cells in the unified schema of
  [ADR 0006](0006-unified-telemetry-json-schema.md) (`source: "lte"`). It does not
  resolve positions itself.
- **GNSS is secondary** and runs in two cases only:
  1. Once per confirmed daytime site, to refine the carcass position.
  2. As a fallback when LTE registration fails, at a limited rate. The fix waits
     in a RAM backlog until LTE coverage returns.
- **GNSS single-fix timeout: 5 minutes.** A site without a fix in that time
  keeps its LTE position; there is no retry at the same site.
- LTE and GNSS never run at the same time: LTE is off while GNSS acquires.

### States

| State | Entry | Radio policy |
| --- | --- | --- |
| `ROOST` | Boot, or still at night after a landing | No reports except the heartbeat. |
| `TRANSIT` | Motion confirmed over consecutive windows | LTE report on entry and at a fixed interval. |
| `LANDED` | No motion for the still time while in `TRANSIT` | One LTE landing report at once. |
| `SITE` | Still in `LANDED` until the confirmation time, in daytime | One GNSS refine fix, sent at once. Then the heartbeat only. |
| `IMMOBILE` | Still and in daytime for an abnormally long time | One alert. **Not implemented:** the alert needs a payload field, and so a follow-up ADR that extends ADR 0006. |

- A GNSS refine fix with a ground speed above a threshold means the bird was
  soaring rather than still; the device returns to `TRANSIT`.
- A minimum interval between reports delays a report rather than dropping it.
- Daytime comes from network time or the last GNSS fix, with a fixed UTC
  offset. While the time is unknown, every hour counts as daytime, so that no
  landing is skipped.

### Wake mechanism
- The CPU stays in **System ON** idle with a timer, not in System OFF. On the
  nRF9160, System OFF wakes only on a GPIO and loses the clock, which rules out
  the heartbeat, the daytime rule, and the immobile alert.
- The LIS2DH12 any-motion interrupt on INT1 is used as a flag: after it fires it
  stays disarmed for a holdoff period, so flight wakes the CPU at most once per
  holdoff.
- Between jobs the modem is offline (`CFUN=4`), not powered off (`CFUN=0`), to
  avoid a modem NVM write on every report.

### Transport
LTE and GNSS reports go to the one topic that
[[firmware-and-software/gps-monitoring|gps_monitoring]] subscribes to by default,
`test/nrf91` ([API contract](../api-contract/README.md)).

## Consequences
- A wrong "still" decision during soaring costs one LTE report, not one GNSS
  window. The GNSS refine still runs once per false landing that lasts until the
  confirmation time.
- A bird that feeds at a carcass is active, not still, so the device may report
  it as `TRANSIT` and skip the GNSS refine. Feeding detection is not part of this
  decision.
- In areas without LTE-M or NB-IoT coverage the device falls back to GNSS, and its
  energy use approaches that of a GNSS-first design. This is accepted for now.
- The board's sleep floor ([experiment 0006](../experiments/0006-lte-vs-gnss-and-sleep-power/README.md))
  dominates the energy budget. The deep-sleep measurement found the same floor in
  System OFF, and the user treats it as a hardware limit; the schedule that
  follows from it is in [ADR 0009](0009-energy-aware-duty-schedule.md).

## References
- [ADR 0007: Activity-Driven Wake Policy](0007-activity-driven-wake-policy.md)
- [ADR 0006: Unified Telemetry JSON Schema](0006-unified-telemetry-json-schema.md)
- [Experiment 0007: Accelerometer wake policy](../experiments/0007-accel-wake-policy/README.md)
- [[firmware-and-software/lte-still-tracker|lte_still_tracker firmware note]]
