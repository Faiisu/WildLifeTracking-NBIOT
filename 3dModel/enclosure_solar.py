# /// script
# requires-python = ">=3.11,<3.13"
# dependencies = ["cadquery==2.6.1", "trimesh", "numpy<2.3", "vtk==9.3.1"]
# ///
"""Screwless enclosure for the board, GPS module, battery and solar panel.

Run: uv run enclosure_solar.py   (writes output/solar/)
Design notes: ../docs-obsidian/hardware/enclosure.md

Units are mm. X runs along the box from the USB-C end, Y is centred, and Z
starts at the underside of the floor. The panel covers the lid above the board
and battery; the GPS module sits beyond the panel, so the panel does not
shade it. The board lies component side down: its buttons are reached through
the floor, because the panel covers the lid.
"""
import cadquery as cq

import enclosure as e
from enclosure import cyl, overlap, rbox

OUT = e.OUT / "solar"

# User-supplied sizes
GPS_X, GPS_Y, GPS_Z = 37.0, 45.0, 14.0
PANEL_X, PANEL_Y = 107.0, 61.0
PANEL_T = 2.5  # assumed; previews only
BATT_X, BATT_Y, BATT_Z = 40.0, 60.0, 5.0

WALL, FLOOR, LID_T = e.WALL, e.FLOOR, e.LID_T
GPS_GAP = 0.5  # on each side
RIB_T, RIB_H = 1.6, 6.0
LIP = e.LIP_T + e.LIP_GAP

PANEL_X0 = 0.5
GPS_X0 = PANEL_X0 + PANEL_X + 2.0 + GPS_GAP
CAV_L = GPS_X0 + GPS_X + GPS_GAP + LIP
CAV_W = PANEL_Y + 1.0
CAV_H = max(GPS_Z + 0.6, e.BOARD_H + e.LIP_H + 0.5)
RIM_Z = FLOOR + CAV_H
XC = CAV_L / 2

# Board, component side down; the full user-supplied height fits below it.
FACE_Z = FLOOR + e.BOARD_H - e.PCB_T
BACK_Z = FACE_Z + e.PCB_T
BX = e.USB_GAP + e.BOARD_L / 2
BY = CAV_W / 2 - e.GAP - e.BOARD_W / 2
NECK_H, NECK_D = 3.5, 3.2  # slim standoff top, clears the U.FL plugs

SNAP_Z = RIM_Z - e.SNAP_DROP
SNAP_X = (CAV_L * 0.27, CAV_L * 0.73)
SNAP_L = 34.0
CABLE_SLOT = (10.0, 14.0)


def place(x, y):
    """Board drawing coordinates to box coordinates (board face down)."""
    return (BX + y, BY + x)


HOLES = [place(*h) for h in e.HOLES]
BUTTONS = [place(*e.MODE_XY), place(*e.RESET_XY)]


def block(x0, x1, y0, y1, z0, z1):
    return cq.Workplane("XY").box(
        x1 - x0, y1 - y0, z1 - z0, centered=False).translate((x0, y0, z0))


def plan(h, z0, inset=0.0, r=3.6):
    """Rounded box over the cavity plan; a negative inset grows it."""
    return rbox(CAV_L - 2 * inset, CAV_W - 2 * inset, h, r, 0, z0).translate(
        (XC, 0, 0))


def ridges(tip, length):
    root = 0.4
    half = tip + root
    out = cq.Workplane("XY")
    for xc in SNAP_X:
        for s in (-1, 1):
            y = s * CAV_W / 2
            out = out.add(
                cq.Workplane("YZ", origin=(xc - length / 2, 0, 0))
                .polyline([(y - s * root, SNAP_Z - half),
                           (y + s * tip, SNAP_Z),
                           (y - s * root, SNAP_Z + half)])
                .close().extrude(length))
    return out.combine()


def make_base():
    b = plan(RIM_Z, 0, -WALL).cut(plan(RIM_Z, FLOOR, 0, 2.0))
    b = b.union(cyl(HOLES, e.STANDOFF_D, FACE_Z - NECK_H - FLOOR + 0.2,
                    FLOOR - 0.2))
    b = b.union(cyl(HOLES, NECK_D, NECK_H + 0.2, FACE_Z - NECK_H - 0.2))
    b = b.union(cyl(HOLES, e.PIN_D, 1.6, FACE_Z - 0.2))
    # Guide tubes lead a paper clip to the buttons.
    b = b.union(cyl(BUTTONS, 5.0, 7.0, FLOOR - 0.2))
    b = b.cut(cyl(BUTTONS, e.BUTTON_HOLE_D, 12, -1))
    # Low ribs locate the GPS module; the gaps let its cable through.
    gx0, gx1 = GPS_X0 - GPS_GAP, GPS_X0 + GPS_X
    gy = GPS_Y / 2 + GPS_GAP
    z0, z1 = FLOOR - 0.2, FLOOR + RIB_H
    for s in (-1, 1):
        ys = sorted((s * gy, s * (gy + RIB_T)))
        b = b.union(block(gx0 + 8, gx1 - 8, *ys, z0, z1))
        ys = sorted((s * 10, s * (gy - 2)))
        b = b.union(block(gx0 - RIB_T, gx0, *ys, z0, z1))
    b = b.union(block(GPS_X0 + GPS_X + GPS_GAP, CAV_L + 0.2, -15, 15, z0, z1))
    b = b.cut(ridges(e.SNAP_BITE + e.SNAP_GAP, SNAP_L + 1))
    b = b.cut(cq.Workplane("XY").box(2, 16, 2.4).translate(
        (CAV_L + WALL, 0, RIM_Z)))
    usb = (cq.Workplane("XY").box(6, *e.USB_OPEN).edges("|X").fillet(2.0)
           .translate((-WALL / 2, BY, FACE_Z - e.USB_H / 2)))
    lte = (cq.Workplane("YZ", origin=(-3, 0, 0)).center(-20, FLOOR + 9)
           .circle(e.ANTENNA_HOLE_D / 2).extrude(6))
    return b.cut(usb).cut(lte)


def make_lid():
    lid = plan(LID_T, RIM_Z, -WALL)
    z0, h = RIM_Z - e.LIP_H, e.LIP_H + 0.2
    lid = lid.union(plan(h, z0, e.LIP_GAP, 1.8).cut(plan(h, z0, LIP, 0.8)))
    lid = lid.union(ridges(e.SNAP_BITE, SNAP_L))
    post_z = BACK_Z + 0.3
    lid = lid.union(cyl(HOLES, 4.0, RIM_Z - post_z + 0.2, post_z))
    # Shallow outline that shows where to stick the panel.
    top = RIM_Z + LID_T
    x0, x1, y = PANEL_X0, PANEL_X0 + PANEL_X, PANEL_Y / 2
    mark = block(x0, x1, -y, y, top - 0.4, top + 1).cut(
        block(x0 + .8, x1 - .8, -y + .8, y - .8, top - 1, top + 2))
    lid = lid.cut(mark)
    # A panel cable slot near each end, since the cable position is unknown.
    for x in (x0 + 12, x1 - 12):
        lid = lid.cut(cq.Workplane("XY").box(*CABLE_SLOT, 10)
                      .edges("|Z").fillet(2).translate((x, -12, top)))
    return lid


def make_board():
    return (e.make_board().translate((0, 0, -e.PCB_TOP))
            .rotate((0, 0, 0), (1, 1, 0), 180).translate((BX, BY, FACE_Z)))


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    base, lid, board = make_base(), make_lid(), make_board()
    gps = block(GPS_X0, GPS_X0 + GPS_X, -GPS_Y / 2, GPS_Y / 2,
                FLOOR, FLOOR + GPS_Z)
    top = RIM_Z + LID_T
    panel = block(PANEL_X0, PANEL_X0 + PANEL_X, -PANEL_Y / 2, PANEL_Y / 2,
                  top, top + PANEL_T)
    # The battery lies across the box, between the board and the GPS module.
    batt_x0 = BX + e.BOARD_L / 2 + 4
    batt = block(batt_x0, batt_x0 + BATT_X, -BATT_Y / 2, BATT_Y / 2,
                 FLOOR, FLOOR + BATT_Z)

    pairs = [("board/base", board, base), ("board/lid", board, lid),
             ("base/lid", base, lid), ("gps/base", gps, base),
             ("gps/lid", gps, lid), ("gps/board", gps, board),
             ("battery/base", batt, base), ("battery/lid", batt, lid),
             ("battery/board", batt, board), ("battery/gps", batt, gps), ("panel/lid", panel, lid)]
    pairs += [(f"insertion +{dz}", board.translate((0, 0, dz)), base)
              for dz in (1, 2, 4, 8, 14)]
    for name, a, b in pairs:
        v = overlap(a, b)
        print(f"interference {name}: {v:.3f} mm3")
        if v > 0.01:
            raise SystemExit(f"FAIL: {name} collide")
    held = overlap(lid.translate((0, 0, 0.8)), base)
    print(f"snap: lid lifted 0.8 mm hits the base by {held:.1f} mm3")
    if held < 1:
        raise SystemExit("FAIL: the snap does not hold the lid")

    lid_print = lid.rotate((XC, 0, 0), (XC, 1, 0), 180).translate(
        (0, 0, top))
    e.export_parts({"base": base, "lid": lid_print}, OUT)

    grey, blue, green = (.75, .77, .8), (.35, .6, .85), (.1, .5, .25)
    gold, navy, red = (.9, .7, .2), (.1, .12, .3), (.85, .35, .3)
    inside = [(base, grey, 1), (board, green, 1), (gps, gold, 1),
              (batt, red, 1)]
    mid = (XC, 0, 10)
    e.render(inside, OUT / "preview_open.png", (20, -150, 190), mid)
    e.render(inside + [(lid.translate((0, 0, 35)), blue, 1),
                       (panel.translate((0, 0, 50)), navy, 1)],
             OUT / "preview_exploded.png", (-110, -190, 150), mid)
    e.render([(base, grey, 1), (lid, blue, 1), (panel, navy, 1)],
             OUT / "preview_closed.png", (-110, -190, 150), mid)
    e.render([(base, grey, 1)], OUT / "preview_bottom.png",
             (-60, -150, -190), mid)
    e.render([(lid_print, blue, 1)], OUT / "preview_lid.png",
             (-60, -170, 190), mid)


if __name__ == "__main__":
    main()
