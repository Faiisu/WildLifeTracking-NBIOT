#!/usr/bin/env python3
"""Split an awake / System OFF power cycle into phases and print their statistics.

Usage: cycle_stats.py <esp32_power_monitor.db | trace.csv> <start> <end> [threshold_ma]
  start, end    Asia/Bangkok (UTC+07:00) times, for example "2026-12-04 14:55:50"
  threshold_ma  current that separates the awake (above) and off (below) levels;
                default 9.2 mA, between the two levels of run 003
A CSV trace has the columns time_utc7, current_ma, load_v (see data/).
The database is opened read-only. Samples at or below 0.5 mA, or negative, end the
analysis window (board off, USB power, or charging). Phases shorter than 5 s are
boot transitions and are counted separately.
"""
import csv
import datetime as dt
import sqlite3
import statistics
import sys

TZ = dt.timezone(dt.timedelta(hours=7))
MIN_PHASE_S = 5.0


def to_ns(text):
    return int(dt.datetime.fromisoformat(text).replace(tzinfo=TZ).timestamp() * 1e9)


def load_rows(path, start_ns, end_ns):
    """Return (time_ns, current_ma, load_v) rows inside the window, in time order."""
    if path.endswith(".csv"):
        with open(path, newline="") as source:
            rows = [(to_ns(r["time_utc7"]), float(r["current_ma"]), float(r["load_v"]))
                    for r in csv.DictReader(source)]
        return [r for r in rows if start_ns <= r[0] <= end_ns]
    db = sqlite3.connect(f"file:{path}?mode=ro", uri=True)
    return db.execute(
        "SELECT time_ns, channel0_current_ma, channel0_load_v FROM measurements "
        "WHERE time_ns BETWEEN ? AND ? AND channel0_current_ma IS NOT NULL ORDER BY time_ns",
        (start_ns, end_ns),
    ).fetchall()


def split_phases(rows, threshold_ma):
    """Group consecutive samples on the same side of the threshold; stop when the board is off."""
    phases = []
    for t, ma, v in rows:
        if ma <= 0.5:
            break
        level = "awake" if ma > threshold_ma else "off"
        if not phases or phases[-1]["level"] != level:
            phases.append({"level": level, "t0": t, "t1": t, "samples": []})
        phases[-1]["t1"] = t
        phases[-1]["samples"].append((ma, v))
    return phases


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    threshold = float(sys.argv[4]) if len(sys.argv) > 4 else 9.2
    rows = load_rows(sys.argv[1], to_ns(sys.argv[2]), to_ns(sys.argv[3]))
    if not rows:
        sys.exit("no samples in the window")

    phases = split_phases(rows, threshold)
    long_phases = [p for p in phases if (p["t1"] - p["t0"]) / 1e9 >= MIN_PHASE_S]
    print("level,phases,duration_s_mean,duration_s_min,duration_s_max,"
          "mean_ma,stdev_ma,mean_v,mean_mw")
    for level in ("awake", "off"):
        sel = [p for p in long_phases if p["level"] == level]
        if not sel:
            continue
        durations = [(p["t1"] - p["t0"]) / 1e9 for p in sel]
        samples = [s for p in sel for s in p["samples"]]
        current = [s[0] for s in samples]
        print(f"{level},{len(sel)},{statistics.mean(durations):.2f},{min(durations):.2f},"
              f"{max(durations):.2f},{statistics.mean(current):.3f},"
              f"{statistics.pstdev(current):.3f},{statistics.mean(s[1] for s in samples):.3f},"
              f"{statistics.mean(s[0] * s[1] for s in samples):.2f}")

    awake_starts = [p["t0"] for p in long_phases if p["level"] == "awake"]
    periods = [(b - a) / 1e9 for a, b in zip(awake_starts, awake_starts[1:])]
    if periods:
        print(f"cycle_period_s,{len(periods)},{statistics.mean(periods):.2f},"
              f"{min(periods):.2f},{max(periods):.2f}")
    print(f"short_transitions,{len(phases) - len(long_phases)}")
    print(f"samples_used,{sum(len(p['samples']) for p in phases)}")


if __name__ == "__main__":
    main()
