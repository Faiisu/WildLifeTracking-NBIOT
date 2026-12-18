---
title: 3D-Printed Enclosure
tags: [hardware, enclosure, 3d-print]
category: hardware
updated: 2026-12-18
---

# 3D-Printed Enclosure

Status: **Revision 1, CAD only.** It has not been printed, fitted, weighed, or
tested for water, heat, or radio performance.

Scope: the SparkFun Thing Plus nRF9160 board only. The battery, antennas, and
solar parts stay outside, because their dimensions are not recorded. It has no
harness attachment and is not approved for use on a bird.

## Files

The source is [`enclosure.py`](../../3dModel/enclosure.py); all dimensions are
constants at its top. Run `uv run enclosure.py` in `3dModel/` to rebuild
`3dModel/output/`. The script stops if parts collide or a mesh is not watertight.

| Part | Purpose |
| --- | --- |
| `fit_test.stl` | Lower part of the base. Print it first to check the holes and ports. |
| `base.stl` | Base with two screw standoffs and two locating pins |
| `lid.stl` | Lid with pinholes for `MODE` and reset, and two hold-down posts |
| `usb_plug.stl` | Cover for the USB-C opening |

## Dimension sources

- Plan size and mounting holes: the SparkFun dimension drawing. The holes are
  2.10 in apart and 0.10 in from each end, so the board length is 2.30 in.
- Overall height of 0.5 in: supplied by the user. The model reserves all of it
  above the underside of the PCB. Header pins soldered below the board do not fit.
- USB-C, battery connector, U.FL, and button positions: scaled from the drawing
  image. Component heights and the PCB thickness are assumptions.

## Printing and assembly

- Print all parts in the exported orientation. PETG suits a prototype; ASA suits
  outdoor use. Do not use carbon-filled filament near the antennas.
- Use two M2 x 5 screws for the board and four M2 x 8 screws for the lid. They
  cut their own thread in the plastic.
- The openings and the lid joint have no seal. The enclosure is not waterproof.
- Count the printed mass in the [[hardware/tracker-mass-constraint|mass budget]].
