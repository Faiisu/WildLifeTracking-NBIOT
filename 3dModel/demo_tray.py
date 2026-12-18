# /// script
# requires-python = ">=3.11,<3.13"
# dependencies = ["cadquery==2.6.1", "trimesh", "numpy<2.3", "vtk==9.3.1"]
# ///
"""Open one-piece demo tray for the board, GPS module, solar panel and battery.

Run: uv run demo_tray.py   (writes output/demo_tray/)
Design notes: ../docs-obsidian/hardware/enclosure.md

Units are mm. The panel rests on four corner posts with the battery below it.
The GPS module and the board sit beside the panel, so it does not shade the GPS.
"""
import cadquery as cq

import enclosure as e
from enclosure import cyl, overlap, rbox

OUT = e.OUT / "demo_tray"

# User-supplied sizes
GPS_X, GPS_Y, GPS_Z = 50.0, 40.0, 20.0
PANEL_X, PANEL_Y = 107.0, 61.0
PANEL_T = 2.5  # assumed; sets the height of the panel posts
BATT_X, BATT_Y, BATT_Z = 60.0, 40.0, 5.0

FLOOR = 1.6
RIM_T, RIM_H = 1.6, 4.0
FIT = 0.5  # clearance on each side of the GPS module and panel
RIB_T, RIB_H = 1.6, 8.0
BATT_FIT = 1.0  # loose on purpose: a pouch cell can swell
BATT_RIB_H = 4.0
POST_H = GPS_Z - PANEL_T  # panel top level with the GPS module top
POST_LEG, LEDGE, POST_LIP = 12.0, 6.0, PANEL_T

# Board: header pins (about 8.5 mm) fit below it.
STANDOFF_H = 9.0
CLIP_T, CLIP_W, CLIP_BITE = 1.4, 8.0, 0.8
END_GAP = 0.25

PCB_Z = FLOOR + STANDOFF_H
PCB_TOP = PCB_Z + e.PCB_T
LEDGE_Z = FLOOR + POST_H

# Plan: the origin is the inner corner of the tray at the panel side.
STRIP_Y = PANEL_Y + 2 * FIT + RIB_T + 1.0
GPS_X0 = RIB_T + FIT
GPS_Y0 = STRIP_Y + RIB_T + FIT
IN_Y = GPS_Y0 + GPS_Y + FIT + RIB_T
BOARD_X0 = GPS_X0 + GPS_X + FIT + RIB_T + 3.5  # far end of the board
BX = BOARD_X0 + e.BOARD_L / 2
IN_X = BOARD_X0 + e.BOARD_L + END_GAP + RIB_T
BY = IN_Y - 1.0 - e.BOARD_W / 2
PX0 = (IN_X - PANEL_X) / 2
PY0 = FIT + RIB_T
BATT_X0 = (IN_X - BATT_X) / 2
BATT_Y0 = PY0 + PANEL_Y - BATT_Y - 4.0  # near the board connector


def place(x, y):
    """Board drawing coordinates to tray coordinates (USB-C towards +X)."""
    return (BX - y, BY + x)


def block(x0, x1, y0, y1, z0, z1):
    return cq.Workplane("XY").box(
        x1 - x0, y1 - y0, z1 - z0, centered=False).translate((x0, y0, z0))


def panel_posts():
    out = cq.Workplane("XY")
    z0 = FLOOR - 0.2
    ends_x = ((PX0 - FIT, 1), (PX0 + PANEL_X + FIT, -1))
    ends_y = ((PY0 - FIT, 1), (PY0 + PANEL_Y + FIT, -1))
    for x, sx in ends_x:
        for y, sy in ends_y:
            def corner(ax, bx, ay, by, z1):
                xs = sorted((x + sx * ax, x + sx * bx))
                ys = sorted((y + sy * ay, y + sy * by))
                return block(*xs, *ys, z0, z1)
            top = LEDGE_Z + POST_LIP
            out = (out.union(corner(-RIB_T, POST_LEG, -RIB_T, 0.0, top))
                   .union(corner(-RIB_T, 0.0, -RIB_T, POST_LEG, top))
                   .union(corner(-0.2, LEDGE, -0.2, LEDGE, LEDGE_Z)))
    return out


def frame(x, y, w, l, fit, h):
    """Open-cornered frame round a w x l part; cables leave through the gaps."""
    x0, x1, y0, y1 = x - fit, x + w + fit, y - fit, y + l + fit
    z0, z1 = FLOOR - 0.2, FLOOR + h
    out = cq.Workplane("XY")
    for a, b in ((x0 + 4, x0 + 18), (x1 - 18, x1 - 4)):
        out = out.union(block(a, b, y0 - RIB_T, y0, z0, z1))
        out = out.union(block(a, b, y1, y1 + RIB_T, z0, z1))
    for a, b in ((y0 + 4, y0 + 15), (y1 - 15, y1 - 4)):
        out = out.union(block(x0 - RIB_T, x0, a, b, z0, z1))
        out = out.union(block(x1, x1 + RIB_T, a, b, z0, z1))
    return out


def board_mount():
    z0 = FLOOR - 0.2
    out = cyl([place(*h) for h in e.HOLES], e.STANDOFF_D,
              PCB_Z - z0, z0)
    far = [place(s * e.HOLE_DX / 2, e.HOLE_DY / 2) for s in (-1, 1)]
    out = out.union(cyl(far, e.PIN_D, 1.4, PCB_Z - 0.2))
    # Two fixed hooks over the USB-C end, clear of the connector.
    edge = BOARD_X0 + e.BOARD_L + END_GAP
    for s in (-1, 1):
        ys = sorted((BY + s * 6.2, BY + s * 11.4))
        out = out.union(block(edge, edge + RIB_T, *ys, z0, PCB_TOP + 2.0))
        out = out.union(block(edge - END_GAP - 0.9, edge + 0.2, *ys,
                              PCB_TOP + 0.3, PCB_TOP + 2.0))
    # One springy clip at the far end, with a ramp for pressing the board in.
    x = BOARD_X0 - END_GAP
    z = PCB_TOP + 0.2
    clip = (cq.Workplane("XZ", origin=(0, BY + CLIP_W / 2, 0))
            .polyline([(x - CLIP_T, z0), (x, z0), (x, z),
                       (x + END_GAP + CLIP_BITE, z),
                       (x + END_GAP + CLIP_BITE, z + 0.5),
                       (x - 0.3, z + 2.6), (x - CLIP_T, z + 2.6)])
            .close().extrude(CLIP_W))
    return out.union(clip)


def make_tray():
    w, l = IN_X + 2 * RIM_T, IN_Y + 2 * RIM_T
    c = (IN_X / 2, IN_Y / 2, 0)
    tray = rbox(w, l, FLOOR + RIM_H, 3.0).cut(
        rbox(IN_X, IN_Y, 20, 1.4, 0, FLOOR)).translate(c)
    return tray.union(panel_posts()).union(board_mount()).union(
        frame(GPS_X0, GPS_Y0, GPS_X, GPS_Y, FIT, RIB_H)).union(
        frame(BATT_X0, BATT_Y0, BATT_X, BATT_Y, BATT_FIT, BATT_RIB_H))


def make_board():
    return (e.make_board().translate((0, 0, -e.PCB_Z))
            .rotate((0, 0, 0), (0, 0, 1), 90).translate((BX, BY, PCB_Z)))


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    tray, board = make_tray(), make_board()
    gps = block(GPS_X0, GPS_X0 + GPS_X, GPS_Y0, GPS_Y0 + GPS_Y,
                FLOOR, FLOOR + GPS_Z)
    panel = block(PX0, PX0 + PANEL_X, PY0, PY0 + PANEL_Y,
                  LEDGE_Z, LEDGE_Z + PANEL_T)
    batt = block(BATT_X0, BATT_X0 + BATT_X, BATT_Y0, BATT_Y0 + BATT_Y,
                 FLOOR, FLOOR + BATT_Z)
    items = {"tray": tray, "board": board, "gps": gps, "panel": panel,
             "battery": batt}
    gb, pb = gps.val().BoundingBox(), panel.val().BoundingBox()
    print(f"gps top - panel top: {gb.zmax - pb.zmax:.2f} mm, "
          f"gap in plan: {gb.ymin - pb.ymax:.2f} mm")
    if abs(gb.zmax - pb.zmax) > 0.01 or gb.ymin <= pb.ymax:
        raise SystemExit("FAIL: the GPS module must be beside and level "
                         "with the panel")
    names = list(items)
    for i, a in enumerate(names):
        for b in names[i + 1:]:
            v = overlap(items[a], items[b])
            print(f"interference {a}/{b}: {v:.3f} mm3")
            if v > 0.01:
                raise SystemExit(f"FAIL: {a} and {b} collide")
    held = overlap(board.translate((0, 0, 0.8)), tray)
    print(f"hooks: board lifted 0.8 mm hits the tray by {held:.2f} mm3")
    if held < 1:
        raise SystemExit("FAIL: the hooks do not hold the board")
    e.export_parts({"tray": tray}, OUT)

    grey, green, gold = (.75, .77, .8), (.1, .5, .25), (.9, .7, .2)
    navy, red = (.1, .12, .3), (.85, .35, .3)
    mid = (IN_X / 2, IN_Y / 2, 8)
    eye = (IN_X / 2 + 90, IN_Y / 2 + 150, 150)
    parts = [(tray, grey, 1), (board, green, 1), (gps, gold, 1)]
    e.render([(tray, grey, 1)], OUT / "preview_tray.png", eye, mid)
    e.render(parts + [(panel, navy, 1)], OUT / "preview_demo.png", eye, mid)
    e.render(parts + [(panel, navy, 1)], OUT / "preview_side.png",
             (IN_X / 2 + 300, IN_Y / 2, 25), mid)
    e.render(parts + [(batt, red, 1)], OUT / "preview_no_panel.png",
             (IN_X / 2 + 1, IN_Y / 2 + 20, 260), mid)


if __name__ == "__main__":
    main()
