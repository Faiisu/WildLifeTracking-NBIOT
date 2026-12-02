#!/usr/bin/env python3
"""Print current and power statistics for fixed time windows of the ESP32 monitor database.

Usage: window_stats.py <esp32_power_monitor.db>
Window times are Asia/Bangkok (UTC+07:00). The database is opened read-only.
"""
import datetime as dt
import sqlite3
import statistics
import sys

TZ = dt.timezone(dt.timedelta(hours=7))
WINDOWS = [
    ("sleep_mode_psm, annotated 'deep sleep'", "2026-11-25 19:46:43", "2026-11-25 19:47:01"),
    ("sleep after the annotated LTE stage", "2026-11-25 20:36:50", "2026-11-25 20:41:30"),
    ("accel_awake_test, before release build", "2026-11-30 16:14:07", "2026-11-30 16:25:21"),
    ("accel_awake_test, after release build", "2026-11-30 17:08:45", "2026-11-30 17:10:16"),
    ("accel_awake_test, after release build", "2026-11-30 17:10:37", "2026-11-30 17:12:51"),
]


def to_ns(text):
    return int(dt.datetime.fromisoformat(text).replace(tzinfo=TZ).timestamp()) * 10**9


def main():
    db = sqlite3.connect(f"file:{sys.argv[1]}?mode=ro", uri=True)
    print("window,start,end,samples,mean_ma,stdev_ma,mean_v,mean_mw")
    for name, start, end in WINDOWS:
        rows = db.execute(
            "SELECT channel0_current_ma, channel0_load_v FROM measurements "
            "WHERE time_ns BETWEEN ? AND ? AND channel0_current_ma IS NOT NULL",
            (to_ns(start), to_ns(end)),
        ).fetchall()
        if not rows:
            sys.exit(f"no samples in window: {name} {start}")
        current = [r[0] for r in rows]
        volts = statistics.mean(r[1] for r in rows)
        power = statistics.mean(r[0] * r[1] for r in rows)
        print(f'"{name}",{start},{end},{len(rows)},{statistics.mean(current):.3f},'
              f"{statistics.pstdev(current):.3f},{volts:.3f},{power:.2f}")


if __name__ == "__main__":
    main()
