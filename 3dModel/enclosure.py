# /// script
# requires-python = ">=3.11,<3.13"
# dependencies = ["cadquery==2.6.1", "trimesh", "numpy<2.3", "vtk==9.3.1"]
# ///
"""Parametric screwless enclosure for the SparkFun Thing Plus nRF9160.

Run: uv run enclosure.py   (writes output/*.stl, *.step and preview PNGs)
Design notes: ../docs-obsidian/hardware/enclosure.md

Units are mm. The origin is the board centre in plan and the underside of the
floor in height. The USB-C end points to -Y; component side is up (+Z).
"""
from pathlib import Path

import cadquery as cq
import trimesh

IN = 25.4
OUT = Path(__file__).parent / "output"

# --- Board: values printed on the SparkFun dimension drawing -----------------
BOARD_W = 0.90 * IN
HOLE_DX = 0.70 * IN
HOLE_DY = 2.10 * IN
BOARD_L = HOLE_DY + 2 * 0.10 * IN  # 2.30 in; hole-to-edge is 0.10 in
BOARD_HOLE_D = 0.10 * IN
BOARD_H = 0.50 * IN  # user-supplied overall height
PCB_T = 1.6  # assumed standard thickness

# --- Board: positions scaled from the drawing (about +/-0.2 mm) --------------
USB_W, USB_H, USB_OVERHANG = 8.7, 3.3, 1.35
JST_Y = -11.4  # battery connector, on the -X edge
MODE_XY = (6.6, -9.8)
RESET_XY = (7.6, 19.8)
UFL_X = 5.5

# --- Enclosure ---------------------------------------------------------------
WALL = 1.6
FLOOR = 1.6
LID_T = 1.6
GAP = 0.5  # board edge to wall
USB_GAP = 1.8  # larger, so the overhanging USB-C shell drops straight in
STANDOFF_H = 3.0
TOP_GAP = 0.5
STANDOFF_D = 5.0
PIN_D = 2.2
LIP_H, LIP_T, LIP_GAP = 3.0, 1.2, 0.2
# Snap: a ridge on each long side of the lid lip clicks into a wall groove.
# The long walls bow outwards by SNAP_BITE while the lid is pressed on.
SNAP_L = 36.0
SNAP_BITE = 0.45
SNAP_GAP = 0.2
SNAP_DROP = 1.8  # ridge centre below the rim
USB_OPEN = (13.0, 7.0)  # clears a typical USB-C cable overmould
JST_OPEN = (10.5, 7.0)
ANTENNA_HOLE_D = 4.0  # passes a U.FL plug
BUTTON_HOLE_D = 2.5

DENSITY = {"PETG": 1.27, "ASA": 1.07}  # g/cm3, nominal

# --- Derived -----------------------------------------------------------------
CAV_X = BOARD_W + 2 * GAP
CAV_Y0 = -BOARD_L / 2 - USB_GAP
CAV_Y1 = BOARD_L / 2 + GAP
CAV_L = CAV_Y1 - CAV_Y0
CAV_YC = (CAV_Y0 + CAV_Y1) / 2
PCB_Z = FLOOR + STANDOFF_H
PCB_TOP = PCB_Z + PCB_T
RIM_Z = PCB_Z + BOARD_H + TOP_GAP
USB_Z = PCB_TOP + USB_H / 2
SNAP_Z = RIM_Z - SNAP_DROP
HOLES = [(sx * HOLE_DX / 2, sy * HOLE_DY / 2)
         for sx in (-1, 1) for sy in (-1, 1)]


def rbox(x, y, z, r, yc=0.0, z0=0.0):
    return (cq.Workplane("XY", origin=(0, yc, z0)).rect(x, y).extrude(z)
            .edges("|Z").fillet(r))


def cyl(points, d, h, z0):
    return (cq.Workplane("XY", origin=(0, 0, z0)).pushPoints(points)
            .circle(d / 2).extrude(h))


def outline(h, z0=0.0):
    return rbox(CAV_X + 2 * WALL, CAV_L + 2 * WALL, h, 3.6, CAV_YC, z0)


def snap_ridges(tip, length):
    """45-degree ridges whose tips reach `tip` beyond the cavity walls."""
    root = 0.4  # overlap into the lip
    half = tip + root
    out = cq.Workplane("XY")
    for s in (-1, 1):
        x = s * CAV_X / 2
        out = out.add(
            cq.Workplane("XZ", origin=(0, length / 2, 0))
            .polyline([(x - s * root, SNAP_Z - half), (x + s * tip, SNAP_Z),
                       (x - s * root, SNAP_Z + half)])
            .close().extrude(length))
    return out.combine()


def make_base():
    b = outline(RIM_Z).cut(
        rbox(CAV_X, CAV_L, RIM_Z, 2.0, CAV_YC, FLOOR))
    b = b.union(cyl(HOLES, STANDOFF_D, STANDOFF_H + 0.2, FLOOR - 0.2))
    b = b.union(cyl(HOLES, PIN_D, 1.6, PCB_Z - 0.2))
    b = b.cut(snap_ridges(SNAP_BITE + SNAP_GAP, SNAP_L + 1))
    # Notch for a fingernail or coin, to pry the lid off.
    b = b.cut(cq.Workplane("XY").box(12, 2, 2.4).translate(
        (0, CAV_Y1 + WALL, RIM_Z)))
    usb = (cq.Workplane("XY").box(USB_OPEN[0], 6, USB_OPEN[1])
           .edges("|Y").fillet(2.0)
           .translate((0, CAV_Y0 - WALL / 2, USB_Z)))
    jst = (cq.Workplane("XY").box(6, *JST_OPEN).edges("|X").fillet(1.5)
           .translate((-CAV_X / 2 - WALL / 2, JST_Y,
                       PCB_TOP - 0.5 + JST_OPEN[1] / 2)))
    ant = (cq.Workplane("XZ", origin=(0, CAV_Y1 + 3, PCB_TOP + 5))
           .pushPoints([(-4.5, 0), (4.5, 0)])
           .circle(ANTENNA_HOLE_D / 2).extrude(6))
    return b.cut(usb).cut(jst).cut(ant)


def make_lid():
    """Lid in its assembled position."""
    lid = outline(LID_T, RIM_Z)
    ox, oy = CAV_X - 2 * LIP_GAP, CAV_L - 2 * LIP_GAP
    z0 = RIM_Z - LIP_H
    lip = rbox(ox, oy, LIP_H + 0.2, 1.8, CAV_YC, z0).cut(
        rbox(ox - 2 * LIP_T, oy - 2 * LIP_T, LIP_H + 0.2, 0.8, CAV_YC, z0))
    lid = lid.union(lip).union(snap_ridges(SNAP_BITE, SNAP_L))
    # Posts hold the board down on its locating pins.
    post_z = PCB_TOP + 0.3
    lid = lid.union(cyl(HOLES, 3.0, RIM_Z - post_z + 0.2, post_z))
    return lid.cut(cyl([MODE_XY, RESET_XY], BUTTON_HOLE_D, 10, RIM_Z - 5))


def make_board():
    """Simplified board, for interference checks and previews only."""
    pcb = rbox(BOARD_W, BOARD_L, PCB_T, 2.54, 0, PCB_Z).cut(
        cyl(HOLES, BOARD_HOLE_D, 5, PCB_Z - 1))

    def part(w, l, h, x, y):
        return (cq.Workplane("XY", origin=(x, y, PCB_TOP)).rect(w, l)
                .extrude(h))

    usb_l = 7.3
    for p in (
        part(USB_W, usb_l, USB_H, 0,
             -BOARD_L / 2 - USB_OVERHANG + usb_l / 2),
        part(11.0, 16.4, 1.1, 0, 14.4),  # nRF9160
        part(7.5, 8.0, 6.0, -7.2, JST_Y),  # JST-PH
        part(3.0, 3.0, 1.3, -UFL_X, 26.6),
        part(3.0, 3.0, 1.3, UFL_X, 26.0),
        part(2.9, 4.2, 2.0, *MODE_XY),
        part(2.9, 4.2, 2.0, *RESET_XY),
    ):
        pcb = pcb.union(p)
    return pcb


def overlap(a, b):
    return sum(s.Volume() for s in a.intersect(b).solids().vals())


def render(items, path, eye, focal):
    import vtk

    ren = vtk.vtkRenderer()
    ren.SetBackground(1, 1, 1)
    for wp, color, alpha in items:
        mapper = vtk.vtkPolyDataMapper()
        mapper.SetInputData(wp.val().toVtkPolyData(0.05, 0.2, True))
        mapper.ScalarVisibilityOff()
        actor = vtk.vtkActor()
        actor.SetMapper(mapper)
        actor.GetProperty().SetColor(*color)
        actor.GetProperty().SetOpacity(alpha)
        ren.AddActor(actor)
    win = vtk.vtkRenderWindow()
    win.SetOffScreenRendering(1)
    win.SetMultiSamples(8)
    win.SetSize(1200, 900)
    win.AddRenderer(ren)
    cam = ren.GetActiveCamera()
    cam.SetFocalPoint(*focal)
    cam.SetPosition(*eye)
    cam.SetViewUp(0, 0, 1)
    ren.ResetCamera()
    cam.Zoom(1.3)
    ren.ResetCameraClippingRange()
    win.Render()
    grab = vtk.vtkWindowToImageFilter()
    grab.SetInput(win)
    grab.ReadFrontBufferOff()
    writer = vtk.vtkPNGWriter()
    writer.SetFileName(str(path))
    writer.SetInputConnection(grab.GetOutputPort())
    writer.Write()


def export_parts(parts, out):
    """Write STL and STEP files; stop if a part is not one closed solid."""
    for name, part in parts.items():
        stl = out / f"{name}.stl"
        cq.exporters.export(part, str(stl), tolerance=0.02,
                            angularTolerance=0.1)
        cq.exporters.export(part, str(out / f"{name}.step"))
        mesh = trimesh.load(stl)
        solids = part.solids().size()
        bb = part.val().BoundingBox()
        mass = ", ".join(f"{m} {part.val().Volume() / 1000 * d:.1f} g"
                         for m, d in DENSITY.items())
        print(f"{name}: {bb.xlen:.1f} x {bb.ylen:.1f} x {bb.zlen:.1f} mm, "
              f"solid {mass}, watertight mesh={mesh.is_watertight}, "
              f"solids={solids}, zmin={bb.zmin:.2f}")
        if not mesh.is_watertight or solids != 1 or abs(bb.zmin) > 0.01:
            raise SystemExit(f"FAIL: {name} is not a printable single solid")


def main():
    OUT.mkdir(exist_ok=True)
    base, lid, board = make_base(), make_lid(), make_board()
    lid_print = lid.rotate((0, 0, 0), (0, 1, 0), 180).translate(
        (0, 0, RIM_Z + LID_T))

    # Sweep the board up out of the base to prove that it can be inserted.
    for name, a, b in [("board/base", board, base), ("board/lid", board, lid),
                       ("base/lid", base, lid)] + [
            (f"insertion +{dz} mm", board.translate((0, 0, dz)), base)
            for dz in (1, 2, 4, 8, 12)]:
        v = overlap(a, b)
        print(f"interference {name}: {v:.3f} mm3")
        if v > 0.01:
            raise SystemExit(f"FAIL: {name} parts collide")

    held = overlap(lid.translate((0, 0, 0.8)), base)
    print(f"snap: lid lifted 0.8 mm hits the base by {held:.1f} mm3")
    if held < 1:
        raise SystemExit("FAIL: the snap does not hold the lid")

    export_parts({"base": base, "lid": lid_print}, OUT)

    grey, blue, green = (.75, .77, .8), (.35, .6, .85), (.1, .5, .25)
    up = lid.translate((0, 0, 22))
    render([(base, grey, 1), (board, green, 1), (up, blue, 1)],
           OUT / "preview_exploded.png", (-110, -130, 90), (0, 0, 20))
    render([(base, grey, 1), (board, green, 1)],
           OUT / "preview_open.png", (-50, -70, 150), (0, 0, 8))
    render([(base, grey, 1), (lid, blue, 1)],
           OUT / "preview_closed.png", (110, 130, 90), (0, 0, 10))
    render([(lid_print, blue, 1)],
           OUT / "preview_lid.png", (-80, -110, 100), (0, 0, 5))


if __name__ == "__main__":
    main()
