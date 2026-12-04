[Back to project README](../../../README.md) | [Experiment index](../README.md)

# Experiment 0008: Solar energy budget and duty schedule with a fixed sleep floor

## Question and status

- Status: In progress. The budget is calculated; the harvest on a bird is not measured.
- Evidence type: **Derived arithmetic** from measured inputs (experiment 0006) and
  **Illustrative** solar and battery assumptions. No result on this page comes from a
  solar or battery measurement.
- Owner and dates: Not assigned. Calculated 2026-12-04 (Asia/Bangkok, UTC+07:00).
- Question: The board draws about 35 mW in every sleep state, and the user treats
  that as a hardware limit. With the planned 6 V 1 W or 2 W panel, a CN3791 MPPT
  charger, and a 3.7 V LiPo, how many LTE reports and GNSS fixes per day can the
  tracker afford, and how should they be scheduled?
- Decision supported: [ADR 0009](../../adr/0009-energy-aware-duty-schedule.md) (Proposed).

## Inputs

| Input | Planning value | Source and evidence type |
| --- | --- | --- |
| Sleep floor at the battery terminal | 35 mW (recorded: 31.3 mW) | Measured 31.29 mW in System OFF in [run 003](../0006-lte-vs-gnss-and-sleep-power/runs/run-003.md) and [run 004](../0006-lte-vs-gnss-and-sleep-power/runs/run-004.md); the user reported about 35 mW. 35 mW is used as a margin. |
| One LTE report (connect, cell measurement, MQTT publish) | 1.1 J | Measured 1.03-1.06 J per window in [run 002](../0006-lte-vs-gnss-and-sleep-power/runs/run-002.md). The whole window, floor included, is counted as extra; 4 Hz sampling undersamples TX peaks. |
| One GNSS attempt that runs to the 300 s timeout | 56 J | Measured 55.9 J over 305 s in [run 002](../0006-lte-vs-gnss-and-sleep-power/runs/run-002.md). Worst case: a warm or hot start that fixes sooner is not measured. |
| Panel | 1 W or 2 W rated, 6 V | Planned on the [[Project-board.canvas\|project board]]; not selected or tested ([[hardware/solar-panel-shortlist\|solar notes]]). |
| Effective rated-power hours per day, `H_eff` | 0.5, 1, 2 h (scenarios) | **Illustrative.** Folds irradiance, tilt and orientation on the bird, feather and body shade, panel temperature, and CN3791 and charge losses into one factor. Thailand receives about 18-19 MJ/m²/day (5.0-5.3 kWh/m², about 5 peak-sun-hours) on a horizontal surface over most of the country ([Solar power in Thailand](https://en.wikipedia.org/wiki/Solar_power_in_Thailand), secondary source). A bird-mounted panel gets an unknown fraction of that. |
| Battery | 3.7 V nominal, 80 % usable | **Illustrative.** Pack not selected. |
| Hours per day the battery carries the load alone | 18 h | **Illustrative**: little harvest before about 09:00 and after about 15:00 on a bird. |

## Method

`scripts/budget.py` computes, for each schedule:

```text
E_day        = P_floor * 24 h + n_lte * E_lte + n_gnss * E_gnss
H_breakeven  = E_day / P_panel                      (rated-power hours per day)
C_battery    = (E_day * 18/24 + N_days * E_day) / (3.7 V * 0.8)
```

All energies are at the battery terminal, where the ESP32 monitor measures, so the
TPS63031 losses are already inside the measured values. Rerun with the recorded
floor: `python3 docs-obsidian/experiments/0008-solar-energy-budget-schedule/scripts/budget.py 31.3`.

## Results (derived, 35 mW floor)

Each GNSS attempt to the timeout costs as much as 27 minutes of floor. Each LTE
report costs as much as 31 seconds of floor.

| Schedule | LTE/day | GNSS/day | Radio (mWh/day) | Total (mWh/day) | Radio share | Break-even `H_eff`, 1 W | Break-even `H_eff`, 2 W |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| S0: floor only | 0 | 0 | 0 | 840 | 0 % | 0.84 h | 0.42 h |
| S1: LTE every 1 h | 24 | 0 | 7.3 | 847 | 0.9 % | 0.85 h | 0.42 h |
| S2: LTE every 10 min by day, every 1 h at night | 84 | 0 | 25.7 | 866 | 3.0 % | 0.87 h | 0.43 h |
| S3: ADR 0008 example day (6 h transit at 10 min, 4 landing/departure reports, 2 site fixes) | 48 | 2 | 45.8 | 886 | 5.2 % | 0.89 h | 0.44 h |
| S4: GNSS every 1 h, day and night | 24 | 24 | 381 | 1,221 | 31 % | 1.22 h | 0.61 h |
| S5: GNSS every 10 min by day | 72 | 72 | 1,142 | 1,982 | 58 % | 1.98 h | 0.99 h |

Harvest per day for the illustrative `H_eff`: 1 W panel 500 / 1,000 / 2,000 mWh;
2 W panel 1,000 / 2,000 / 4,000 mWh (for 0.5 / 1 / 2 h).

Battery for schedule S3 (floor only needs about 5 % less):

| Days without harvest, after the night | Capacity (mAh) |
| ---: | ---: |
| 0 (one night only) | 224 |
| 1 | 524 |
| 2 | 823 |
| 3 | 1,122 |

## Conclusion and limitations

- **The floor sets the budget.** 840 mWh/day is spent before any radio work. A
  schedule built around LTE (S1-S3) adds only 1-5 %, so the LTE report interval is
  not where energy is saved.
- **GNSS is the only firmware lever.** Each attempt to the 300 s timeout adds 15.6 mWh.
  Hourly GNSS (S4) adds 45 % to the floor-only day.
- **Low-battery modes cannot save much.** With every radio off, the battery still
  drains at the floor. A 1,000 mAh pack lasts about 85 h (3.5 days) on the floor alone.
  Only cutting the 3.3 V rail with the power latch (`P0.31`) goes below the floor, and
  waking from it needs an external circuit ([[hardware/README|hardware note]], section 2).
- **System OFF has no energy benefit on this board.** It was not lower than System ON
  sleep ([run 003](../0006-lte-vs-gnss-and-sleep-power/runs/run-003.md#interpretation)),
  and it loses RAM and the timer. The schedule
  should use System ON idle with a timer, as ADR 0008 already does.
- **Energy-neutral operation needs** `H_eff` of at least about 0.9 h with a 1 W panel or
  0.45 h with a 2 W panel. Whether a panel on a vulture's back reaches that is not
  known; it must be measured.
- Not checked here: the real harvest, the CN3791 efficiency at these currents, the pack
  capacity and its temperature behavior, warm and hot start GNSS times, LTE energy at a
  sampling rate that resolves TX peaks, and the mass of the panel and pack against the
  [[hardware/tracker-mass-constraint|240 g budget]].

## Follow-up

1. Measure `H_eff`: log the CN3791 output current (or the battery current with the
   board running) over several days with the panel in a bird-like position.
2. Measure the GNSS time to fix and energy when ephemeris is fresh (warm and hot
   start). A short fix changes the GNSS cost in this budget.
3. Read battery voltage on the board's `vbatt` divider (devicetree: ADC channel 7,
   enabled by `P0.25`; not verified on hardware) to drive the battery tiers in
   ADR 0009.

## See also

- [Experiment index](../README.md)
- [[experiments/0006-lte-vs-gnss-and-sleep-power/README|Experiment 0006]] (measured inputs)
- [[adr/0008-lte-primary-activity-tracking|ADR 0008]]
