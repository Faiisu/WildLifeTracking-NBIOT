#!/usr/bin/env python3
"""Print current and power statistics for fixed time windows of the ESP32 monitor database.

Usage: window_stats.py <esp32_power_monitor.db | trace.csv> [sleep|active]
  sleep   (default) the sleep and accelerometer windows of run 001
  active  the annotated LTE and GNSS windows of 2026-11-25, run 002
Window times are Asia/Bangkok (UTC+07:00). The database is opened read-only.
Energy is the trapezoidal integral of current * voltage over the samples in the window.
"""
import statistics
import sys

from cycle_stats import load_rows, to_ns

SLEEP_WINDOWS = [
    ("sleep_mode_psm, annotated 'deep sleep'", "2026-11-25 19:46:43", "2026-11-25 19:47:01"),
    ("sleep after the annotated LTE stage", "2026-11-25 20:36:50", "2026-11-25 20:41:30"),
    ("accel_awake_test, before release build", "2026-11-30 16:14:07", "2026-11-30 16:25:21"),
    ("accel_awake_test, after release build", "2026-11-30 17:08:45", "2026-11-30 17:10:16"),
    ("accel_awake_test, after release build", "2026-11-30 17:10:37", "2026-11-30 17:12:51"),
]
# Annotation text in quotes, as stored in the database's annotations table.
ACTIVE_WINDOWS = [
    ("'wake up, connect LTE, get location(LTE), sending (MQTT)'", "2026-11-25 19:47:02", "2026-11-25 19:47:17"),
    ("'GPS - not founded yet'", "2026-11-25 20:00:30", "2026-11-25 20:01:02"),
    ("'location tracking - GPS'", "2026-11-25 20:30:29", "2026-11-25 20:35:34"),
    ("'Location tracking - LTE'", "2026-11-25 20:36:34", "2026-11-25 20:36:45"),
]
WINDOW_SETS = {"sleep": SLEEP_WINDOWS, "active": ACTIVE_WINDOWS}


def main():
    windows = WINDOW_SETS[sys.argv[2] if len(sys.argv) > 2 else "sleep"]
    print("window,start,end,samples,mean_ma,stdev_ma,max_ma,mean_v,mean_mw,energy_mj")
    for name, start, end in windows:
        rows = load_rows(sys.argv[1], to_ns(start), to_ns(end))
        if not rows:
            sys.exit(f"no samples in window: {name} {start}")
        current = [r[1] for r in rows]
        volts = statistics.mean(r[2] for r in rows)
        power = statistics.mean(r[1] * r[2] for r in rows)
        energy = sum((a[1] * a[2] + b[1] * b[2]) / 2 * (b[0] - a[0]) / 1e9 for a, b in zip(rows, rows[1:]))
        print(f'"{name}",{start},{end},{len(rows)},{statistics.mean(current):.3f},'
              f"{statistics.pstdev(current):.3f},{max(current):.3f},{volts:.3f},{power:.2f},{energy:.1f}")


if __name__ == "__main__":
    main()
