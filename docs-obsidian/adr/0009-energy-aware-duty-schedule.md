# ADR 0009: Energy-Aware Duty Schedule for a Fixed Sleep Floor

## Status
Proposed (2026-12-04). Not implemented. All times, caps, and voltage thresholds are
**planned** values to be set from measurements.

Extends [ADR 0008](0008-lte-primary-activity-tracking.md): its states, position
sources, and GNSS timeout stay as they are. This ADR adds when GNSS may run, how
many times per day, and how the schedule shrinks with the battery.

## Context
The board draws about 35 mW in every sleep state, System OFF included
([experiment 0006, run 004](../experiments/0006-lte-vs-gnss-and-sleep-power/runs/run-004.md)).
The user treats this as a hardware limit for now. The
[energy budget in experiment 0008](../experiments/0008-solar-energy-budget-schedule/README.md#results-derived-35-mw-floor)
shows three things:

- The floor alone is almost the whole daily budget. An LTE-based schedule like
  ADR 0008 adds only a few percent.
- GNSS is the only radio cost that changes the budget noticeably.
- With all radios off the battery still drains at the floor, so low-battery modes
  save little; only harvest refills the pack.

The planned power path is a 6 V 1 W or 2 W panel, a CN3791 MPPT charger, and a 3.7 V
LiPo ([[hardware/README|hardware note]]). The harvest on a bird is not measured.

## Decision

### Sleep
- Sleep in **System ON idle with a timer**, with the modem offline between jobs, as
  ADR 0008 already does. Do not use System OFF in the tracker: on this board it
  does not lower the floor, and it loses RAM, the backlog, and the timer.

### GNSS window and cap
- GNSS runs only inside a **harvest window, 09:00-15:00 local time** (planned), when the
  panel is most likely charging. This replaces ADR 0008's 06:00-18:00 daytime limit
  for GNSS only; LTE reports keep their ADR 0008 timing.
- A site confirmed outside the window keeps its LTE position. If the board is still in
  `SITE` when the next window opens, the refine runs then.
- The no-coverage GNSS fallback also runs only inside the window.
- A **daily cap** counts every GNSS attempt (site refine and fallback): 4 per day in
  `NORMAL` (planned).

### Battery tiers
The firmware reads the battery voltage through the board's `vbatt` divider before
each radio job, with the radio off, and picks a tier with hysteresis:

| Tier | Enters below (planned) | GNSS | LTE |
| --- | --- | --- | --- |
| `NORMAL` | — | Window only, cap 4/day | ADR 0008 as is |
| `SAVE` | 3.75 V | Window only, cap 1/day, site refine only | Transit report every 30 min instead of 10 min |
| `SURVIVAL` | 3.55 V | None | One heartbeat per day, inside the window |

The thresholds are placeholders. Set them from the selected pack's discharge curve
at the floor current, and leave a margin above the pack's PCM cutoff.

### Hardware sizing
- Size the battery for at least two days without harvest after one night (the
  capacity table in experiment 0008, before temperature derating).
- Prefer the 2 W panel unless the measured harvest of the 1 W panel reaches the
  break-even in experiment 0008 with margin, and check either against the
  [[hardware/tracker-mass-constraint|240 g mass budget]].

## Consequences
- Fewer GNSS fixes, and none at night or in the early morning. A carcass site found
  late in the day gets its refine the next day, or not at all if the bird leaves.
- The schedule protects the pack only a little: in `SURVIVAL` the battery still
  drains at the floor. Running out of energy is left to the PCM cutoff.
- **Restart after a cutoff is not verified.** The TPS63031 power latch needs `MODE`
  on a battery boot ([[hardware/README|hardware note]]). If the board does not
  restart by itself when the charger revives the pack, a field unit stays off.
  This must be tested before deployment, and may need a hardware change.
- The floor, not the schedule, decides whether the tracker is energy-neutral. If
  the floor is lowered later (board change or the power latch with an external wake
  circuit), revisit the caps and tiers.

## Verification needed
1. Harvest of the chosen panel in a bird-like position, over several days
   (experiment 0008, follow-up 1).
2. The `vbatt` divider reading against a meter (devicetree only, not verified).
3. Restart after a PCM cutoff and recharge, without pressing `MODE`.
4. Warm and hot start GNSS time to fix, which may allow a higher cap.

## Related
- [[experiments/0008-solar-energy-budget-schedule/README|Experiment 0008]]
- [[adr/0008-lte-primary-activity-tracking|ADR 0008]]
- [[firmware-and-software/lte-still-tracker|lte_still_tracker]] (the firmware this schedule would change)
