#!/usr/bin/env python3
"""Build ../measurements.xlsx from the archived traces in ../data.

Usage: build_workbook.py [--export <esp32_power_monitor.db>]
  --export  first write the traces of runs 001-004 from the monitor database to ../data
Needs openpyxl. Every result in the workbook is a formula over the Samples sheet;
recalculate it (for example by opening it in Excel or LibreOffice) after building.
"""
import csv
import datetime as dt
from pathlib import Path
import sys

from openpyxl import Workbook
from openpyxl.chart import BarChart, Reference
from openpyxl.chart.label import DataLabelList
from openpyxl.styles import Alignment, Border, Font, PatternFill, Side
from openpyxl.utils import get_column_letter

from cycle_stats import MIN_PHASE_S, TZ, load_rows, split_phases, to_ns
from window_stats import ACTIVE_WINDOWS, SLEEP_WINDOWS

EXPERIMENT = Path(__file__).resolve().parents[1]
DATA = EXPERIMENT / "data"
THRESHOLD_MA = 9.2

# key, run, group, activity, (start, end), caveat
SINGLE = [
    ("GNSS track", 2, "Working", "GNSS: position tracking", ACTIVE_WINDOWS[2],
     "One window. Whether a fix was obtained, and the firmware, are not recorded."),
    ("GNSS search", 2, "Working", "GNSS: searching, no fix yet", ACTIVE_WINDOWS[1],
     "One window. Firmware not recorded."),
    ("LTE full", 2, "Working", "LTE: connect, location, MQTT send", ACTIVE_WINDOWS[0],
     "One window, idle time included. 4 Hz undersamples transmit peaks."),
    ("LTE track", 2, "Working", "LTE: location tracking", ACTIVE_WINDOWS[3],
     "One window, idle time included. 4 Hz undersamples transmit peaks."),
    ("Accel 1", 1, "Working", "Accelerometer test (accel_awake_test), 1", SLEEP_WINDOWS[2],
     "Before the release build. Firmware inferred from build times."),
    ("Accel 2", 1, "Working", "Accelerometer test (accel_awake_test), 2", SLEEP_WINDOWS[3],
     "After the release build. Firmware inferred from build times."),
    ("Accel 3", 1, "Working", "Accelerometer test (accel_awake_test), 3", SLEEP_WINDOWS[4],
     "After the release build. Firmware inferred from build times."),
    ("Idle PSM", 1, "Sleep", "System ON idle (sleep_mode_psm)", SLEEP_WINDOWS[0],
     "Firmware inferred from build times; debugger state not recorded."),
    ("Idle compare", 1, "Sleep", "System ON idle (lte_vs_gnss_compare)", SLEEP_WINDOWS[1],
     "Firmware inferred from build times; debugger state not recorded."),
]
# session, run, start, end, caveat
CYCLES = [
    ("3A", 3, "2026-12-04 14:55:39", "2026-12-04 15:00:08",
     "Build variant and debugger state not recorded."),
    ("3B", 3, "2026-12-04 15:17:02.600", "2026-12-04 15:17:55",
     "Short session; build variant and debugger state not recorded."),
    ("4", 4, "2026-12-04 15:25:31.600", "2026-12-04 15:37:03.700",
     "On battery; build variant and debugger state not recorded."),
    ("5", 5, "2026-12-24 13:48:43", "2026-12-24 13:52:08",
     "release.conf build with event log; full power-down before the run not confirmed."),
]

FONT = "Arial"
HEAD = PatternFill("solid", fgColor="1F3864")
BAND = {"Working": PatternFill("solid", fgColor="FCE4D6"), "Sleep": PatternFill("solid", fgColor="DDEBF7")}
LINE = Border(bottom=Side(style="thin", color="BFBFBF"))


def trace_path(run):
    return DATA / f"run-{run:03d}-trace.csv"


def windows(run):
    """Return the (label, start, end) windows of one run, in time order."""
    found = [(key, w[1], w[2]) for key, r, _, _, w, _ in SINGLE if r == run]
    found += [(session, start, end) for session, r, start, end, _ in CYCLES if r == run]
    return sorted(found, key=lambda w: to_ns(w[1]))


def export(database):
    for run in (1, 2, 3, 4):
        with trace_path(run).open("w", newline="") as output:
            writer = csv.writer(output, lineterminator="\n")
            writer.writerow(["time_utc7", "current_ma", "load_v"])
            for _, start, end in windows(run):
                for t, ma, v in load_rows(database, to_ns(start), to_ns(end)):
                    stamp = dt.datetime.fromtimestamp(t / 1e9, TZ)
                    writer.writerow([stamp.strftime("%Y-%m-%d %H:%M:%S.%f")[:-3], ma, v])


def samples():
    """Return (key, run, time_ns, current_ma, load_v) for every sample that is used."""
    result = []
    for run in (1, 2, 3, 4, 5):
        for label, start, end in windows(run):
            rows = load_rows(str(trace_path(run)), to_ns(start), to_ns(end))
            if not rows:
                sys.exit(f"no samples for run {run}, window {label}")
            if label not in {c[0] for c in CYCLES}:
                result += [(label, run, *row) for row in rows]
                continue
            index = 0
            for phase in split_phases(rows, THRESHOLD_MA):
                long_enough = (phase["t1"] - phase["t0"]) / 1e9 >= MIN_PHASE_S
                key = f"{label} {phase['level'] if long_enough else 'boot'}"
                for _ in phase["samples"]:
                    result.append((key, run, *rows[index]))
                    index += 1
    return result


def put(sheet, ref, value, *, bold=False, color="000000", size=10, fmt=None, wrap=False,
        fill=None, align=None):
    cell = sheet[ref]
    cell.value = value
    cell.font = Font(name=FONT, size=size, bold=bold, color=color)
    cell.alignment = Alignment(wrap_text=wrap, vertical="center", horizontal=align)
    if fmt:
        cell.number_format = fmt
    if fill:
        cell.fill = fill
    return cell


def header(sheet, row, names):
    for column, name in enumerate(names, 1):
        put(sheet, f"{get_column_letter(column)}{row}", name, bold=True, color="FFFFFF",
            wrap=True, fill=HEAD, align="center")
    sheet.row_dimensions[row].height = 44


def widths(sheet, values):
    for column, width in enumerate(values, 1):
        sheet.column_dimensions[get_column_letter(column)].width = width


def local(time_ns):
    return dt.datetime.fromtimestamp(time_ns / 1e9, TZ).replace(tzinfo=None)


def fill_samples(sheet, data):
    header(sheet, 1, ["Window key", "Run", "Time (UTC+7)", "Current (mA)", "Voltage (V)",
                      "Power (mW)", "Step (s)", "Energy (mJ)", "Current squared (mA2)"])
    sheet.freeze_panes = "A2"
    font, blue = Font(name=FONT, size=9), Font(name=FONT, size=9, color="0000FF")
    formats = [None, "0", "yyyy-mm-dd hh:mm:ss.000", "0.000", "0.000", "0.00", "0.000", "0.00", "0.000"]
    for row, (key, run, t, ma, v) in enumerate(data, 2):
        same = f"A{row}=A{row - 1}"
        sheet.append([key, run, local(t), ma, v, f"=D{row}*E{row}",
                      f"=IF({same},(C{row}-C{row - 1})*86400,0)",
                      f"=IF({same},(F{row}+F{row - 1})/2*G{row},0)", f"=D{row}^2"])
        for column, cell in enumerate(sheet[row]):
            cell.font = blue if column < 5 else font
            if formats[column]:
                cell.number_format = formats[column]
    widths(sheet, [15, 6, 24, 12, 12, 12, 10, 12, 14])
    sheet.auto_filter.ref = f"A1:I{len(data) + 1}"


def fill_summary(sheet, data):
    last = len(data) + 1
    col = {c: f"Samples!${c}$2:${c}${last}" for c in "ACDEFGHI"}
    put(sheet, "A1", "Measured power by activity - experiment 0006", bold=True, size=14)
    put(sheet, "A2", "Whole board on the battery path, ESP32 + INA239 channel 0, about 4 samples per second. "
        "All results are formulas over the Samples sheet. Read the caveats before quoting a value.")
    header(sheet, 4, ["Group", "Activity", "Run", "Window key", "First sample (UTC+7)", "Repeats",
                      "Samples", "Mean duration (s)", "Mean current (mA)", "Std dev (mA)",
                      "Max current (mA)", "Mean voltage (V)", "Mean power (mW)",
                      "Mean energy per repeat (J)", "Caveat"])
    rows = [(g, a, r, k, c) for k, r, g, a, _, c in SINGLE]
    working = [r for r in rows if r[0] == "Working"]
    sleep = [r for r in rows if r[0] == "Sleep"]
    for session, run, _, _, caveat in CYCLES:
        working.append(("Working", f"CPU busy, modem off (session {session})", run, f"{session} awake", caveat))
        sleep.append(("Sleep", f"System OFF (session {session})", run, f"{session} off", caveat))
    formats = {"C": "000", "E": "yyyy-mm-dd hh:mm:ss", "F": "0", "G": "#,##0", "H": "0.00", "I": "0.000",
               "J": "0.000", "K": "0.00", "L": "0.000", "M": "0.00", "N": "0.000"}
    row = 5
    for group, activity, run, key, caveat in working + sleep:
        k = f"$D{row}"
        average = lambda c: f"AVERAGEIFS({col[c]},{col['A']},{k})"
        values = {
            "A": group, "B": activity, "C": run, "D": key,
            "E": f"=INDEX({col['C']},MATCH({k},{col['A']},0))",
            "F": f"=COUNTIFS({col['A']},{k},{col['G']},0)",
            "G": f"=COUNTIFS({col['A']},{k})",
            "H": f"=SUMIFS({col['G']},{col['A']},{k})/F{row}",
            "I": f"={average('D')}",
            "J": f"=SQRT(MAX(0,{average('I')}-I{row}^2))",
            "K": f"=_xlfn.MAXIFS({col['D']},{col['A']},{k})",
            "L": f"={average('E')}",
            "M": f"={average('F')}",
            "N": f"=SUMIFS({col['H']},{col['A']},{k})/F{row}/1000",
            "O": caveat,
        }
        for letter, value in values.items():
            cell = put(sheet, f"{letter}{row}", value, fmt=formats.get(letter), wrap=letter in "BO",
                       fill=BAND[group] if letter in "AB" else None,
                       align="center" if letter in "ACD" else None)
            cell.border = LINE
        sheet.row_dimensions[row].height = 28
        row += 1
    widths(sheet, [10, 40, 6, 14, 20, 9, 9, 11, 11, 10, 11, 11, 11, 13, 62])
    sheet.freeze_panes = "C5"

    # Whole cycles of run 005: from the first to the last awake start, transitions included.
    five = [i for i, d in enumerate(data) if d[1] == 5]
    starts = [i for i in five if data[i][0] == "5 awake" and data[i - 1][0] != "5 awake"]
    first, end = starts[0] + 2, starts[-1] + 2
    row += 1
    put(sheet, f"A{row}", "Whole cycle, run 005 (10 s CPU busy + 10 s System OFF, boot transitions included)", bold=True, size=11)
    block = [
        ("Cycles", f"=COUNTIFS(Samples!$A${first}:$A${end - 1},\"5 awake\",Samples!$G${first}:$G${end - 1},0)", "0", ""),
        ("Total time", f"=(Samples!$C${end}-Samples!$C${first})*86400", "0.0", "s"),
        ("Mean current", f"=AVERAGE(Samples!$D${first}:$D${end - 1})", "0.000", "mA"),
        ("Mean power", f"=AVERAGE(Samples!$F${first}:$F${end - 1})", "0.00", "mW"),
    ]
    top = row + 1
    block += [
        ("Energy per cycle", f"=C{top + 3}*C{top + 1}/C{top}", "0.0", "mJ"),
        ("Energy per cycle", f"=C{top + 4}/3600", "0.000", "mWh"),
    ]
    for offset, (name, formula, fmt, unit) in enumerate(block):
        put(sheet, f"B{top + offset}", name)
        put(sheet, f"C{top + offset}", formula, fmt=fmt)
        put(sheet, f"D{top + offset}", unit)

    chart = BarChart()
    chart.type, chart.style, chart.roundedCorners = "bar", 10, False
    chart.title = "Mean power by activity (mW)"
    chart.title.overlay = False
    count = len(working) + len(sleep)
    chart.add_data(Reference(sheet, min_col=13, min_row=5, max_row=4 + count))
    chart.set_categories(Reference(sheet, min_col=2, min_row=5, max_row=4 + count))
    chart.legend = None
    chart.gapWidth = 50
    chart.x_axis.scaling.orientation = "maxMin"
    chart.x_axis.delete = chart.y_axis.delete = False
    chart.y_axis.majorGridlines = None
    chart.y_axis.number_format = "0"
    chart.series[0].graphicalProperties.solidFill = "2F5597"
    chart.dataLabels = DataLabelList()
    chart.dataLabels.showVal = True
    for flag in ("showSerName", "showCatName", "showLegendKey", "showPercent"):
        setattr(chart.dataLabels, flag, False)
    chart.dataLabels.numFmt = "0.0"
    chart.width, chart.height = 27, 13
    sheet.add_chart(chart, f"F{row + 1}")
    sheet.page_setup.orientation = "landscape"
    sheet.page_setup.fitToWidth, sheet.page_setup.fitToHeight = 1, 0
    sheet.sheet_properties.pageSetUpPr.fitToPage = True


def fill_event_log(sheet):
    header(sheet, 1, ["Record", "Event", "Wake source", "Uptime (ms)", "Timer result (0 = ok)"])
    with (DATA / "run-005-event-log.csv").open(newline="") as source:
        for row, record in enumerate(csv.DictReader(source), 2):
            wake = record["wake"] if record["event"] == "BOOT" else ""
            result = int(record["result"]) if record["event"] == "SLEEP" else None
            for letter, value in zip("ABCDE", (int(record["seq"]), record["event"], wake,
                                               int(record["uptime_ms"]), result)):
                put(sheet, f"{letter}{row}", value)
    widths(sheet, [10, 10, 14, 14, 22])
    sheet.freeze_panes = "A2"


def fill_about(sheet):
    lines = [
        ("Purpose", "Spreadsheet view of the measured runs in experiment 0006. Conditions, interpretation, and limitations are in README.md and runs/run-001.md to run-005.md; those notes are authoritative."),
        ("Generated file", "Built by scripts/build_workbook.py from the CSV traces in data/. Do not edit it by hand: rebuild it when a run is added."),
        ("Colors", "Blue text on the Samples sheet is recorded data. Black text is a formula or a label."),
        ("Boundary", "Whole board on the battery path. These are not the currents of the nRF9160 alone."),
        ("Mean power", "Mean of current x voltage over the samples in the window."),
        ("Energy", "Trapezoidal integral of power. For repeated phases it is the mean per phase and leaves out the gap of about 0.25 s between phases."),
        ("Std dev", "Variation between samples inside the windows, not between repeated runs."),
        ("CPU busy / System OFF", f"Phases are split at {THRESHOLD_MA} mA. Phases shorter than {MIN_PHASE_S:.0f} s are boot transitions (window key ending in 'boot') and are left out of the Summary rows."),
        ("Sampling", "About 4 Hz. LTE transmit peaks last tens of ms and are undersampled, so the maximum is not the peak radio current."),
        ("Calibration", "No calibration record exists for the current sensor."),
    ]
    put(sheet, "A1", "About this workbook", bold=True, size=14)
    for row, (name, text) in enumerate(lines, 3):
        put(sheet, f"A{row}", name, bold=True)
        put(sheet, f"B{row}", text, wrap=True)
        sheet.row_dimensions[row].height = 32
    widths(sheet, [24, 110])


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--export":
        export(sys.argv[2])
    elif len(sys.argv) != 1:
        sys.exit(__doc__)
    data = samples()
    book = Workbook()
    summary = book.active
    summary.title = "Summary"
    fill_samples(book.create_sheet("Samples"), data)
    fill_summary(summary, data)
    fill_event_log(book.create_sheet("Run 005 event log"))
    fill_about(book.create_sheet("About"))
    for sheet in book:
        sheet.sheet_view.showGridLines = sheet.title == "Samples"
    path = EXPERIMENT / "measurements.xlsx"
    book.save(path)
    print(f"{path}: {len(data)} samples")


if __name__ == "__main__":
    main()
