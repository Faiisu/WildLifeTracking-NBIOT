# /// script
# requires-python = ">=3.11,<3.13"
# dependencies = ["cadquery==2.6.1", "trimesh", "numpy<2.3", "vtk==9.3.1"]
# ///
"""Open one-piece demo tray, as small as the solar panel and GPS module allow.

Run: uv run demo_tray.py   (writes output/demo_tray/)
Design notes: ../docs-obsidian/hardware/enclosure.md

Units are mm. The panel spans x = 0..PANEL_X and y = 0..PANEL_Y, on corner posts
above the board and battery. The GPS module sits beside the middle of the long
+Y side of the panel, with its top level with the panel; past the short end it
would make the tray too long for the print bed. The USB-C port is at x = 0.
"""
import cadquery as cq

import enclosure as e
from enclosure import cyl, overlap, rbox

OUT = e.OUT / "demo_tray"

# User-supplied sizes; the GPS module is measured
GPS_X, GPS_Y, GPS_Z = 45.0, 37.0, 14.0
PANEL_X, PANEL_Y = 107.0, 61.0
PANEL_T = 2.5  # assumed; sets the height of the GPS seat
BATT_X, BATT_Y, BATT_Z = 40.0, 60.0, 5.0

BED = 150.0  # user-supplied printer limit on each axis
BED_MARGIN = 5.0  # on each side, for a skirt or brim

FLOOR = 1.2
WALL = 1.2
FIT = 0.4  # clearance on each side of the panel and GPS module
EDGE = FIT + WALL
RIM_H = 2.5  # stiffens the floor; stays below a USB-C cable plug
STANDOFF_H, STANDOFF_D = 3.0, 4.6
POST_H = e.BOARD_H + 0.5  # the user-supplied board height fits below the panel
LEDGE_X, LEDGE_Y = 4.0, 5.0
LEG_X, LEG_Y = 10.0, 5.5
GPS_RIB_H = 5.0  # above the GPS seat

PCB_Z = FLOOR + STANDOFF_H
PCB_TOP = PCB_Z + e.PCB_T
LEDGE_Z = FLOOR + POST_H
PANEL_TOP = LEDGE_Z + PANEL_T
GPS_SEAT_Z = PANEL_TOP - GPS_Z
GPS_X0 = (PANEL_X - GPS_X) / 2
GPS_Y0 = PANEL_Y + EDGE + FIT
GPS_X1, GPS_Y1 = GPS_X0 + GPS_X, GPS_Y0 + GPS_Y

# Board: USB-C end at x = 0, battery connector towards +Y
END_GAP = 0.25
BOARD_Y0 = 6.5
BX = END_GAP + e.BOARD_L / 2
BY = BOARD_Y0 + e.BOARD_W / 2
BOARD_X1 = END_GAP + e.BOARD_L
# Spring arm: runs along Y in a floor slot and flexes along X.
ARM_T, ARM_L, ARM_BITE, HOOK_W = 1.6, 18.0, 0.8, 6.0
ARM_X = BOARD_X1 + END_GAP
BATT_X0 = ARM_X + ARM_T + 1.6
BATT_Y0 = (PANEL_Y - BATT_Y) / 2


def place(x, y):
    """Board drawing coordinates to tray coordinates."""
    return (BX + y, BY - x)


def block(x0, x1, y0, y1, z0, z1):
    return cq.Workplane("XY").box(
        x1 - x0, y1 - y0, z1 - z0, centered=False).translate((x0, y0, z0))


def slab(x0, x1, y0, y1, r, z0, z1):
    return rbox(x1 - x0, y1 - y0, z1 - z0, r).translate(
        ((x0 + x1) / 2, (y0 + y1) / 2, z0))


def floor():
    def plan(inset, z0, z1, r):
        main = slab(-EDGE + inset, PANEL_X + EDGE - inset,
                    -EDGE + inset, PANEL_Y + EDGE - inset, r, z0, z1)
        tail = slab(GPS_X0 - EDGE + inset, GPS_X1 + EDGE - inset,
                    PANEL_Y - 10, GPS_Y1 + EDGE - inset, r, z0, z1)
        return main.union(tail)
    return plan(0, 0, FLOOR + RIM_H, 1.5).cut(
        plan(WALL, FLOOR, FLOOR + RIM_H + 1, 0.6))


def panel_posts():
    out = cq.Workplane("XY")
    for x, sx in ((-FIT, 1), (PANEL_X + FIT, -1)):
        for y, sy in ((-FIT, 1), (PANEL_Y + FIT, -1)):
            def corner(ax, bx, ay, by, z1):
                xs = sorted((x + sx * ax, x + sx * bx))
                ys = sorted((y + sy * ay, y + sy * by))
                return block(*xs, *ys, FLOOR - 0.2, z1)
            out = (out.union(corner(-WALL, LEG_X, -WALL, 0, PANEL_TOP))
                   .union(corner(-WALL, 0, -WALL, LEG_Y, PANEL_TOP))
                   .union(corner(-0.2, LEDGE_X, -0.2, LEDGE_Y, LEDGE_Z)))
    # Round the outer vertical corners to match the floor.
    return out.intersect(slab(-EDGE, PANEL_X + EDGE, -EDGE, PANEL_Y + EDGE,
                              1.5, 0, PANEL_TOP))


def gps_seat():
    z0, z1 = FLOOR - 0.2, GPS_SEAT_Z + GPS_RIB_H
    out = cq.Workplane("XY")
    for y in (GPS_Y0 + 5, GPS_Y1 - 8):
        out = out.union(block(GPS_X0 + 2, GPS_X1 - 2, y, y + 3,
                              z0, GPS_SEAT_Z))
    for a, b in ((GPS_X0 + 5, GPS_X0 + 14), (GPS_X1 - 14, GPS_X1 - 5)):
        out = out.union(block(a, b, GPS_Y0 - EDGE, GPS_Y0 - FIT, z0, z1))
        out = out.union(block(a, b, GPS_Y1 + FIT, GPS_Y1 + EDGE, z0, z1))
    for a, b in ((GPS_Y0 + 4, GPS_Y0 + 14), (GPS_Y1 - 14, GPS_Y1 - 4)):
        out = out.union(block(GPS_X1 + FIT, GPS_X1 + EDGE, a, b, z0, z1))
        out = out.union(block(GPS_X0 - EDGE, GPS_X0 - FIT, a, b, z0, z1))
    return out


def add_board_mount(tray):
    z0 = FLOOR - 0.2
    arm_y0, arm_y1 = BY - HOOK_W / 2 - 1, BY + ARM_L
    slot = block(ARM_X - 0.4, ARM_X + ARM_T + 1.2, arm_y0 - 0.6, arm_y1,
                 -1, FLOOR + 1)
    tray = tray.cut(slot)
    tray = tray.union(cyl([place(*h) for h in e.HOLES], STANDOFF_D,
                          PCB_Z - z0, z0))
    far = [place(s * e.HOLE_DX / 2, e.HOLE_DY / 2) for s in (-1, 1)]
    tray = tray.union(cyl(far, e.PIN_D, 1.4, PCB_Z - 0.2))
    for s in (-1, 1):
        ys = sorted((BY + s * 6.2, BY + s * 11.4))
        tray = tray.union(block(-EDGE, 0, *ys, z0, PCB_TOP + 2))
        tray = tray.union(block(-0.2, END_GAP + 0.9, *ys,
                                PCB_TOP + 0.3, PCB_TOP + 2))
    z = PCB_TOP + 0.2
    tray = tray.union(block(ARM_X, ARM_X + ARM_T, arm_y0, arm_y1 + 1, 0, z))
    tray = tray.union(block(ARM_X, ARM_X + ARM_T + 1, arm_y1, arm_y1 + 5,
                            0, z))
    bite = ARM_X - END_GAP - ARM_BITE
    hook = (cq.Workplane("XZ", origin=(0, BY + HOOK_W / 2, 0))
            .polyline([(ARM_X + ARM_T, z - 0.5), (ARM_X, z - 0.5), (ARM_X, z),
                       (bite, z), (bite, z + 0.5), (ARM_X + 0.4, z + 2.4),
                       (ARM_X + ARM_T, z + 2.4)])
            .close().extrude(HOOK_W))
    return tray.union(hook)


def make_tray():
    tray = add_board_mount(floor().union(panel_posts()).union(gps_seat()))
    # Low stop beside the spring arm keeps the battery off it.
    return tray.union(block(BATT_X0 - 1.7, BATT_X0 - 0.5, 44, 56,
                            FLOOR - 0.2, FLOOR + 3.5))


def make_board():
    return (e.make_board().translate((0, 0, -e.PCB_Z))
            .rotate((0, 0, 0), (0, 0, 1), -90).translate((BX, BY, PCB_Z)))


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    tray, board = make_tray(), make_board()
    gps = block(GPS_X0, GPS_X1, GPS_Y0, GPS_Y1, GPS_SEAT_Z, PANEL_TOP)
    panel = block(0, PANEL_X, 0, PANEL_Y, LEDGE_Z, PANEL_TOP)
    batt = block(BATT_X0, BATT_X0 + BATT_X, BATT_Y0, BATT_Y0 + BATT_Y,
                 FLOOR, FLOOR + BATT_Z)
    print(f"GPS seat is {GPS_SEAT_Z - FLOOR:.1f} mm above the floor, "
          f"{GPS_Y0 - PANEL_Y:.1f} mm from the panel; "
          f"{LEDGE_Z - PCB_Z:.1f} mm from PCB underside to panel")
    if GPS_SEAT_Z < FLOOR or GPS_Y0 <= PANEL_Y:
        raise SystemExit("FAIL: the GPS module must be beside the panel "
                         "and level with it")
    items = {"tray": tray, "board": board, "gps": gps, "panel": panel,
             "battery": batt}
    names = list(items)
    for i, a in enumerate(names):
        for b in names[i + 1:]:
            v = overlap(items[a], items[b])
            print(f"interference {a}/{b}: {v:.3f} mm3")
            if v > 0.01:
                raise SystemExit(f"FAIL: {a} and {b} collide")
    # The battery, GPS module and panel must also drop straight in.
    for name in ("gps", "panel", "battery"):
        if overlap(items[name].translate((0, 0, 6)), tray) > 0.01:
            raise SystemExit(f"FAIL: the {name} cannot be dropped in")
    held = overlap(board.translate((0, 0, 0.8)), tray)
    print(f"hooks: board lifted 0.8 mm hits the tray by {held:.2f} mm3")
    if held < 1:
        raise SystemExit("FAIL: the hooks do not hold the board")
    bb = tray.val().BoundingBox()
    if max(bb.xlen, bb.ylen, bb.zlen) > BED - 2 * BED_MARGIN:
        raise SystemExit("FAIL: the tray is too large for the print bed")
    e.export_parts({"tray": tray}, OUT)

    grey, green, gold = (.75, .77, .8), (.1, .5, .25), (.9, .7, .2)
    navy, red = (.1, .12, .3), (.85, .35, .3)
    mid = (PANEL_X / 2, GPS_Y1 / 2, 8)
    eye = (-60, -130, 140)
    parts = [(tray, grey, 1), (board, green, 1), (gps, gold, 1),
             (batt, red, 1)]
    e.render([(tray, grey, 1)], OUT / "preview_tray.png", eye, mid)
    e.render(parts, OUT / "preview_no_panel.png", eye, mid)
    e.render(parts + [(panel, navy, 1)], OUT / "preview_demo.png", eye, mid)
    e.render(parts + [(panel, navy, 1)], OUT / "preview_side.png",
             (PANEL_X / 2, -400, 25), mid)


if __name__ == "__main__":
    main()
