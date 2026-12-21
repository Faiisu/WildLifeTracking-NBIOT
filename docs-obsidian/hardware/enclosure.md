---
title: 3D-Printed Enclosure
tags: [hardware, enclosure, 3d-print]
category: hardware
updated: 2026-12-21
---

# 3D-Printed Enclosure

Status: **CAD only.** Nothing here has been printed, fitted, weighed, or tested
for water, heat, or radio performance. No model has a harness attachment, and
none is approved for use on a bird.

## Models

Each model is a script in `3dModel/` with its dimensions as constants at the top.
Run `uv run <script>` there to rebuild its output. The script stops if parts
collide or a mesh is not watertight.

| Script | Output | Use |
| --- | --- | --- |
| [`demo_tray.py`](../../3dModel/demo_tray.py) | `output/demo_tray/` | **Current demo model.** Open one-piece tray for the board, GPS module, solar panel, and battery |
| [`enclosure_solar.py`](../../3dModel/enclosure_solar.py) | `output/solar/` | Draft closed box for the same parts, with a snap-fit lid. **Too long for the printer bed.** |
| [`enclosure.py`](../../3dModel/enclosure.py) | `output/` | Closed box for the board only, with a snap-fit lid. The other scripts import its board data. |

The GPS module sits beside the solar panel, not below it, so that the panel does
not block the sky. In the demo tray it sits at the middle of the panel's long side,
which keeps the tray short enough for the printer; in the draft closed box it is
still past the short end. In the demo tray their top faces are level if the panel is as
thick as `PANEL_T`. The board and battery lie below the panel. In the draft closed box the board lies face down, and its
buttons are reached through holes in the floor.

## Dimension sources

- Plan size and mounting holes: the SparkFun dimension drawing. The holes are
  2.10 in apart and 0.10 in from each end, so the board length is 2.30 in.
- Overall height of 0.5 in: supplied by the user. The closed board-only box and
  the demo tray reserve all of it above the underside of the PCB. Header pins
  soldered below the board fit neither.
- USB-C, battery connector, U.FL, and button positions: scaled from the drawing
  image. Component heights and the PCB thickness are assumptions.
- GPS module (45 x 37 x 14 mm, measured), battery (6 x 4 x 0.5 cm), and solar panel
  (107 x 61 mm): supplied by the user. The panel thickness is not known.

## Printing and assembly

- The printer takes parts up to 150 x 150 x 150 mm (supplied by the user).
  `demo_tray.py` stops if the tray does not leave `BED_MARGIN` free on each side
  for a skirt or brim. The other scripts do not check this.
- Print all parts in the exported orientation. PETG suits a prototype; ASA suits
  outdoor use. Do not use carbon-filled filament near the antennas.
- No screws or glue are needed.
- Demo tray: slide the USB-C end of the board under the two fixed hooks, then press
  the other end down until the spring arm holds it. Lay the battery flat beside it,
  connect and route all cables, press `MODE`, then set the panel on the corner posts
  and the GPS module on its seat.
- Closed boxes: set the board on its pins, route the cables, and press the lid down
  until it clicks. Pry at the notch in the end wall to open it. If the fit is wrong,
  change `SNAP_BITE` by 0.1 mm and print only the lid again.
- No model is sealed or waterproof.
- Count the printed mass in the [[hardware/tracker-mass-constraint|mass budget]].
