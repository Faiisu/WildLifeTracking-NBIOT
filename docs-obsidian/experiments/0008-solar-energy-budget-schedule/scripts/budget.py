#!/usr/bin/env python3
"""Daily energy budget, solar break-even, and battery size for tracker schedules.

Usage: budget.py [floor_mw]
  floor_mw  sleep floor at the battery terminal; default 35 (planning value).
            The recorded floor is 31.3 mW (experiment 0006 runs 003 and 004).

Every input below is a planning value; the README of experiment 0008 gives the
source of each one. All energies are at the battery terminal, the boundary the
ESP32 monitor measures, so regulator losses are already included.
"""
import sys

FLOOR_W = float(sys.argv[1]) / 1000 if len(sys.argv) > 1 else 0.035
LTE_J = 1.1     # one LTE connect + cell measurement + MQTT publish, whole window
GNSS_J = 56.0   # one GNSS attempt that runs to the 300 s timeout, whole window
# One LTE attempt without coverage runs to the 60 s registration timeout. Not
# measured: bounded by the mean power of the measured LTE window (94.3 mW) and of
# the GNSS window (183.3 mW), both from experiment 0006 run 002.
LTE_TIMEOUT_S = 60
LTE_FAIL_J = {"low": LTE_TIMEOUT_S * 0.0943, "high": LTE_TIMEOUT_S * 0.1833}
DAY_S = 86400
J_PER_MWH = 3.6

# Name: (successful LTE reports, failed LTE attempts, GNSS attempts) per day.
SCHEDULES = {
    "S0 floor only": (0, 0, 0),
    "S1 LTE every 1 h": (24, 0, 0),
    "S2 LTE every 10 min by day, 1 h at night": (72 + 12, 0, 0),
    "S3 ADR 0008 example day": (48, 0, 2),
    "S4 GNSS every 1 h, 24 h": (24, 0, 24),
    "S5 GNSS every 10 min by day": (72, 0, 72),
    # ADR 0009: LTE every 10 min; GNSS only after 3 h without LTE, every 3 h.
    "S6a ADR 0009, LTE coverage all day": (144, 0, 0),
    "S6b ADR 0009, 12 h without coverage": (72, 72, 4),
    "S6c ADR 0009, no coverage all day": (0, 144, 8),
}

PANELS_W = (1.0, 2.0)
H_EFF = (0.5, 1.0, 2.0)       # effective rated-power hours per day (illustrative)
BATT_V = 3.7                   # LiPo nominal voltage
USABLE = 0.8                   # usable fraction of the rated capacity
NO_HARVEST_H = 18              # hours per day the battery carries the load alone


def mwh(joules):
    return joules / J_PER_MWH


def day_energy(ok, fail, gnss, bound):
    radio_j = ok * LTE_J + fail * LTE_FAIL_J[bound] + gnss * GNSS_J
    return radio_j, FLOOR_W * DAY_S + radio_j


def main():
    print(f"floor {FLOOR_W * 1000:.1f} mW -> {mwh(FLOOR_W * DAY_S):.0f} mWh/day; "
          f"failed LTE attempt {LTE_FAIL_J['low']:.1f}-{LTE_FAIL_J['high']:.1f} J")
    print("schedule,bound,lte_ok,lte_fail,gnss,radio_mwh,day_mwh,radio_share_pct,"
          + ",".join(f"breakeven_h_{p:g}W" for p in PANELS_W))
    totals = {}
    for name, (ok, fail, gnss) in SCHEDULES.items():
        for bound in (("low", "high") if fail else ("low",)):
            radio_j, day_j = day_energy(ok, fail, gnss, bound)
            totals[(name, bound)] = day_j
            breakeven = [day_j / 3600 / p for p in PANELS_W]
            label = bound if fail else "-"
            print(f"{name},{label},{ok},{fail},{gnss},{mwh(radio_j):.1f},{mwh(day_j):.0f},"
                  f"{100 * radio_j / day_j:.1f}," + ",".join(f"{h:.2f}" for h in breakeven))

    print("per_hour_mwh: floor,lte_ok_every_10min,lte_fail_every_10min_low,"
          "lte_fail_every_10min_high,gnss_every_3h")
    print(f"{mwh(FLOOR_W * 3600):.1f},{mwh(6 * LTE_J):.2f},{mwh(6 * LTE_FAIL_J['low']):.1f},"
          f"{mwh(6 * LTE_FAIL_J['high']):.1f},{mwh(GNSS_J / 3):.1f}")

    print("panel_w,h_eff,harvest_mwh_per_day")
    for p in PANELS_W:
        for h in H_EFF:
            print(f"{p:g},{h:g},{p * h * 1000:.0f}")

    print("battery: schedule,bound,autonomy_days,capacity_mah")
    for key in (("S0 floor only", "low"), ("S3 ADR 0008 example day", "low"),
                ("S6a ADR 0009, LTE coverage all day", "low"),
                ("S6c ADR 0009, no coverage all day", "high")):
        day_j = totals[key]
        night_j = day_j * NO_HARVEST_H / 24
        for days in (0, 1, 2, 3):
            need_wh = (night_j + days * day_j) / 3600
            print(f"{key[0]},{key[1]},{days},{need_wh / BATT_V / USABLE * 1000:.0f}")


if __name__ == "__main__":
    main()
