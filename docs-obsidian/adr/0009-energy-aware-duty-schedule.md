# ADR 0009: Fixed LTE Period with GNSS Only After Long Coverage Loss

## Status
**Schedule superseded by [ADR 0010](0010-gnss-while-moving-lte-while-still.md)** (2026-12-21).

Proposed (2026-12-04). Not implemented. The schedule rules below were set by the
user on 2026-12-04; the battery tiers are a planned addition the user has not
confirmed.

Supersedes two parts of [ADR 0008](0008-lte-primary-activity-tracking.md): the
report timing (activity-driven reports become a fixed 10 min LTE period) and the
GNSS use (no site refine; GNSS only after a long loss of LTE coverage). ADR 0008's
position-source principle (LTE first, GNSS second, the firmware sends cells and does
not resolve them), its 5 min GNSS timeout, and its System ON wake mechanism still
apply.

## Context
The board draws about 35 mW in every sleep state, System OFF included
([experiment 0006, run 004](../experiments/0006-lte-vs-gnss-and-sleep-power/runs/run-004.md)).
The user treats this as a hardware limit for now. The
[energy budget in experiment 0008](../experiments/0008-solar-energy-budget-schedule/README.md#results-derived-35-mw-floor)
shows that the floor is almost the whole daily budget, that LTE reports add only a
few percent, and that GNSS and failed LTE attempts are the radio costs that matter.

The planned power path is a 6 V 1 W or 2 W panel, a CN3791 MPPT charger, and a 3.7 V
LiPo ([[hardware/README|hardware note]]). The harvest on a bird is not measured.

## Decision

### Schedule
- **LTE every 10 minutes**, day and night: connect, measure the serving and neighbor
  cells, publish, flush the backlog, and return the modem offline.
- **GNSS only after 3 hours without LTE.** When no LTE attempt has succeeded for
  3 hours, run one GNSS fix (timeout 5 minutes). While coverage stays lost, repeat
  every 3 hours. GNSS has no period of its own when LTE works.
- **Check LTE before every GNSS fix.** The GNSS fix runs only right after an LTE
  attempt has failed. If that attempt succeeds, it is an ordinary LTE report and
  the 3 hour count restarts.
- A GNSS fix waits in the RAM backlog and is sent with the next successful LTE report.
- LTE and GNSS never run at the same time.

### Sleep
- Sleep in **System ON idle with a timer**, with the modem offline between jobs. Do
  not use System OFF: on this board it does not lower the floor, and it loses RAM,
  the backlog, and the timer.

### Battery tiers (planned, not confirmed by the user)
The firmware reads the battery voltage through the board's `vbatt` divider before
each radio job, with the radio off, and picks a tier with hysteresis:

| Tier | Enters below (planned) | LTE | GNSS |
| --- | --- | --- | --- |
| `NORMAL` | — | Every 10 min | After 3 h without LTE, every 3 h |
| `SAVE` | 3.75 V | Every 30 min | After 6 h without LTE, every 6 h |
| `SURVIVAL` | 3.55 V | Once per day | None |

The thresholds are placeholders. Set them from the selected pack's discharge curve
at the floor current, and leave a margin above the pack's PCM cutoff.

### Hardware sizing
- Size the battery for at least two days without harvest after one night, using the
  no-coverage case in experiment 0008, before temperature derating.
- Prefer the 2 W panel unless the measured harvest of the 1 W panel reaches the
  break-even in experiment 0008 with margin, and check either against the
  [[hardware/tracker-mass-constraint|240 g mass budget]].

## Consequences
- Positions come every 10 minutes at cell accuracy. GNSS accuracy is available only
  where LTE is missing, so a carcass site inside LTE coverage gets no GNSS refine.
- **Coverage loss is the expensive case.** Each failed LTE attempt runs to the
  registration timeout, every 10 minutes. In experiment 0008 these attempts cost
  more per hour than the GNSS fixes. The attempt cost is not measured.
- The schedule protects the pack only a little: in `SURVIVAL` the battery still
  drains at the floor. Running out of energy is left to the PCM cutoff.
- **Restart after a cutoff is not verified.** The TPS63031 power latch needs `MODE`
  on a battery boot ([[hardware/README|hardware note]]). If the board does not
  restart by itself when the charger revives the pack, a field unit stays off.
- The fixed period does not use the accelerometer. Whether the LIS2DH12 still
  changes anything (for example skipping reports while still) is **open**.
- The floor, not the schedule, decides whether the tracker is energy-neutral. If
  the floor is lowered later, revisit the period and the tiers.

## Verification needed
1. Energy and duration of one LTE attempt without coverage (experiment 0008,
   follow-up 1).
2. Harvest of the chosen panel in a bird-like position over several days.
3. The `vbatt` divider reading against a meter (devicetree only, not verified).
4. Restart after a PCM cutoff and recharge, without pressing `MODE`.

## Related
- [[experiments/0008-solar-energy-budget-schedule/README|Experiment 0008]]
- [[adr/0008-lte-primary-activity-tracking|ADR 0008]]
- [[firmware-and-software/lte-still-tracker|lte_still_tracker]] (implements ADR 0008, not this ADR)
