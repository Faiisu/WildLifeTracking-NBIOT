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
DAY_S = 86400
J_PER_MWH = 3.6

# Name: (LTE reports per day, GNSS attempts per day). Each GNSS attempt is
# followed by its own LTE report, which is counted in the LTE number.
SCHEDULES = {
    "S0 floor only": (0, 0),
    "S1 LTE every 1 h": (24, 0),
    "S2 LTE every 10 min by day, 1 h at night": (72 + 12, 0),
    "S3 ADR 0008 example day": (48, 2),
    "S4 GNSS every 1 h, 24 h": (24, 24),
    "S5 GNSS every 10 min by day": (72, 72),
}

PANELS_W = (1.0, 2.0)
H_EFF = (0.5, 1.0, 2.0)       # effective rated-power hours per day (illustrative)
BATT_V = 3.7                   # LiPo nominal voltage
USABLE = 0.8                   # usable fraction of the rated capacity
NO_HARVEST_H = 18              # hours per day the battery carries the load alone


def mwh(joules):
    return joules / J_PER_MWH


def main():
    floor_j = FLOOR_W * DAY_S
    print(f"floor {FLOOR_W * 1000:.1f} mW -> {mwh(floor_j):.0f} mWh/day")
    print("schedule,lte_per_day,gnss_per_day,radio_mwh,day_mwh,radio_share_pct,"
          + ",".join(f"breakeven_h_{p:g}W" for p in PANELS_W))
    totals = {}
    for name, (lte, gnss) in SCHEDULES.items():
        radio_j = lte * LTE_J + gnss * GNSS_J
        day_j = floor_j + radio_j
        totals[name] = day_j
        breakeven = [day_j / 3600 / p for p in PANELS_W]
        print(f"{name},{lte},{gnss},{mwh(radio_j):.1f},{mwh(day_j):.0f},"
              f"{100 * radio_j / day_j:.1f},"
              + ",".join(f"{h:.2f}" for h in breakeven))

    print("panel_w,h_eff,harvest_mwh_per_day")
    for p in PANELS_W:
        for h in H_EFF:
            print(f"{p:g},{h:g},{p * h * 1000:.0f}")

    print("battery: schedule,autonomy_days,capacity_mah")
    for name in ("S0 floor only", "S3 ADR 0008 example day"):
        day_j = totals[name]
        night_j = day_j * NO_HARVEST_H / 24
        for days in (0, 1, 2, 3):
            need_wh = (night_j + days * day_j) / 3600
            mah = need_wh / BATT_V / USABLE * 1000
            print(f"{name},{days},{mah:.0f}")


if __name__ == "__main__":
    main()
