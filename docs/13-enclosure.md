# 13 — Enclosure (parametric OpenSCAD, 2 parts, on the 503 box)

**v1 model:** `hardware/enclosures/termomade_box.scad` (OpenSCAD 2021.01+, all dimensions in the
Customizer). Print-ready STLs in `hardware/enclosures/stl/`. Andrea's rules apply: parametric,
live preview, **no small radii or fillets** (one large 6 mm radius on the vertical edges,
45° chamfers elsewhere).

![front](../hardware/enclosures/img/box_front.png)

## Overview

| | |
|---|---|
| Outside | **122 × 86 mm, 22.5 mm** proud of the wall (about the size of a 3-module 503 cover plate). 10 mm between the plate and the CYD for the wires and plugs (`cyd_back_clear`, 7 = slimmest, 19.5 mm) |
| Into the wall | **nothing**: the back is a flat plate flush on the wall (D37, 2026-12-07). The mains parts sit tied down in the 503 box itself |
| Parts | **FRONT** (shell with window, CYD, sensor chamber) + **BASE** (flat plate on the 503 box) |
| Print | both **without supports**: front face-down, base plate flat |
| Material | PETG or ASA. A flame-retardant (V-0) grade is better for the base. Not PLA |
| Screws | 2 × 503 screws (reuse the old ones), 4 × M2.5×6 self-tapping (CYD), 2 × M3×16 self-tapping (lock) |
| Verified in CAD | No interference: CYD vs both parts, front vs base assembled **and along the whole slide-on path**, with and without the access hole (re-checked 2026-12-07) |

![exploded](../hardware/enclosures/img/box_exploded.png)

## FRONT

- **Display window** 59 × 45 mm (the panel's visible area), 1 mm outer chamfer, centred on
  the box. The CYD sits 2.5 mm off-centre because its display is offset on the PCB.
- **CYD** screwed from behind onto 4 standoffs (Ø6.5) at the PCB holes (78 × 42 mm, Ø3.2). The
  display glass stays **0.3 mm** behind the face and is never pressed.
- **Plug zone** 10 mm below the PCB for the side-entry JST plugs (CN1/P3), 13 mm free on the
  right for P1.
- **Divider** between the CYD compartment and the **sensor chamber** (17.7 mm tall), with a
  notch for the DS18B20 lead.
- **Sensor chamber:** front grille + bottom intake slots, top exhaust slots above the CYD. A
  **TO-92 cradle** (two prongs, 3.8 mm gap) holds the DS18B20 in free air near the grille. A
  6 mm probe clip is selectable (`sensor = "probe6"`).
- **Top lips** (2 × 24 mm) hook behind the base plate. **Two lock bosses** at the bottom take the
  M3 screws coming from below.

![inside](../hardware/enclosures/img/box_front_inside.png)

## BASE

- **Flat** 5 mm plate, flush on the wall, **slotted holes at 83.5 mm** for the 503 box screws
  (±2 mm adjustment). It closes the 503 box like a cover plate: the PSU (34 × 15 × 20), relay module
  (50 × 19 × 26) and terminal block sit **in the 503 box itself**, tied down (D37, 2026-12-07).
- **LV passage** (Ø7, 1.2 mm chamfer on both ends): the only opening from the 503 box to the CYD
  side, carrying 3 wires: 5 V, GND, relay IN. Run them as one sheathed cable (or in a sleeve)
  through it.
- **Access hole (option, `access_hole = true`):** a 66 × 40 mm opening (R6 corners, 1.2 mm
  chamfers) over the 503 box, for reaching the parts and wires without unscrewing the plate. It
  replaces the LV passage. **With it, nothing separates the 503 box from the CYD side**, so then
  the 230 V parts must be fully enclosed on their own (enclosed PSU, relay module with covered
  terminals, terminal block with a cover) and kept ≥ 6 mm from the CYD and the LV wires. Print file
  `stl/termomade_base_access_print.stl`.

  ![access](../hardware/enclosures/img/box_base_access.png)
- `mains_pocket = true` brings back the v1 **printed pocket** (72 × 42 × 30 into the 503 box, with
  cradles, cable-tie slots and a 12 mm LV sleeve), if the parts ever need a printed barrier.
- **Rebates** on the wall side of the top edge for the front's lips. **Notches** at the bottom
  for the lock bosses, with Ø3.4 holes that receive the screw tips (they lock the front both
  vertically and against the wall).

![base](../hardware/enclosures/img/box_base_back.png)

## Joint: hook and slide

1. Hold the front **3.5 mm higher** than its final position and push it flat against the wall.
2. **Slide it down 3.5 mm.** The top lips go behind the plate's top edge.
3. Drive **2 × M3×16** up through the bottom. Their tips enter the plate's holes. The front can't
   lift or slide, and only these two screws, from underneath, open it.

![sections](../hardware/enclosures/img/box_sections.png)

(The sections were drawn with the v1 pocket, `mains_pocket = true`. The default plate is the same
without the pocket below z = 0.)

## CYD data used (ESP32-2432S028, Sunton drawing + community STEP model)

| Item | Value |
|---|---|
| PCB | 86 × 50 × 1.6 mm, corner R ≈ 3, holes Ø3.2 at 4 mm from the edges (78 × 42 spacing) |
| Display module | 69 × 50 × 3.6 mm, centred on the PCB |
| Visible area | 59 × 45 mm, offset −2.5 mm in X (towards the ESP32 module) |
| Back side | tallest part 4.7 mm (buttons). ESP32 module 25.4 × 18 × 3, antenna at the short edge with the PCB notch |
| Connectors | side-entry JSTs on the long edge (plugs enter from below); USB/P1 on the opposite short edge from the antenna |
| Light sensor | small part on the front, left of the display at about (−39.5, −14) from the PCB centre, i.e. centre 3.5 mm from the short edge and 11 mm from the nearer long edge (`ldr_hole`, on) |

Source: `OriginalDocumentation/3-Structure_Diagram/Dimensions.png` and
`3dModels/Havenview_CYD_CAD/*.step` in
[witnessmenow/ESP32-Cheap-Yellow-Display](https://github.com/witnessmenow/ESP32-Cheap-Yellow-Display).
The STEP is the **original 1 × micro-USB board**. Andrea's is the **2-USB (USB-C + micro-USB)**
variant. The outline, holes and display are the same family, but **the USB connector positions
must be checked** before enabling `usb_slot`.

## Print & assemble

| File | Orientation | Notes |
|---|---|---|
| `stl/termomade_fit_test.stl` | as exported | **Print this first (≈ 15 min).** Lay the CYD face-down on it: the 4 holes must sit on the standoffs, the screen must fill the window evenly and the small hole must sit over the light sensor |
| `stl/termomade_front_print.stl` | face-down | 0.2 mm layers, 3–4 perimeters. Only 1.7 mm ledges and short slot bridges |
| `stl/termomade_base_print.stl` | flat | Small horizontal holes (lock pins) bridge fine |
| `stl/termomade_base_access_print.stl` | flat | Same plate with the access hole (print one or the other) |

Assembly:

1. **Mains (power off at the breaker):** fuse + PSU + relay module + terminal block **in the 503
   box**. L to the terminal → relay COM and PSU (via fuse). Relay NO → OPEN, NC → CLOSE. N → PSU.
   Tie everything down (cable ties, double-sided foam pads) so nothing moves when the plate goes on.
2. Pass the 3 LV wires (5 V, GND, relay IN) through the LV passage. Screw the base onto the 503 box.
3. No heat-set inserts needed: every screw is self-tapping. Screw the CYD into the front
   (4 × M2.5×6). Clip the DS18B20 in the cradle, lead through the divider notch to CN1 (GPIO 27,
   3.3 V, GND, + 4.7 kΩ pull-up).
4. Plug 5 V/GND into **P1**, relay IN into **GPIO 22** (P3/CN1).
5. Hook and slide the front on, then the 2 lock screws from below.

To reflash by USB: remove the 2 lock screws, slide up and lift off. The harness has enough slack
to let the front hang. Normal updates go over Wi-Fi (OTA).

## Parameters you are most likely to touch

| Parameter | Default | When to change |
|---|---|---|
| `view_dx`, `window_extra` | −2.5, 0 | Fit test shows the window off-centre / too tight |
| `cyd_hole_dx/dy` | 78 / 42 | Fit test holes don't sit on the standoffs |
| `cyd_pilot` | 2.2 | M3 screws instead of M2.5 → 2.6 |
| `b503_screw_dx` | 83.5 | Non-standard box |
| `cyd_back_clear` | **10** | Room behind the CYD; 7 = slimmest box (19.5 mm) |
| `access_hole`, `access_size` | off, 66 × 40 | Big opening over the 503 box (see BASE for the safety condition) |
| `mains_pocket` | **false** | `true` = v1 printed pocket inside the 503 box |
| `pocket_*`, `psu_*`, `relay_*`, `term_*` | see file | Only with `mains_pocket`: your actual modules (measure them) |
| `sensor` | `TO92` | `probe6` for a 6 mm stainless probe |
| `usb_slot`, `usb_slot_y` | off, −9.3 | Only after checking where the USB-C sits on your board |
| `ldr_hole`, `ldr_pos` | **on** (2026-12-03), (−39.5, −14) | Hole over the LDR for auto-brightness / light logging. Position from the 1-USB STEP: check it on the 2-USB board with the fit test (the hole must sit over the sensor), then adjust `ldr_pos` |
| `part` | `assembly` | `exploded`, `section`, `front`, `base`, `*_print`, `fit_test` |

## Mains safety rules (designed in)

1. All 230 V parts **inside the 503 box**, closed by the plate. The front holds only low voltage.
   The single passage is the LV hole, with the LV wires in one sheathed cable.
2. **≥ 6 mm** between any 230 V terminal/contact and the LV side or the outside. Use an **enclosed**
   relay module or cover its screw terminals (heat-shrink / tape), as there is no printed barrier.
   The plate's back face must not press on any terminal.
3. Fuse **T 500 mA** on the PSU input, enclosed PSU module with reinforced isolation.
4. Strain relief with cable ties, terminal block, no loose splices.
5. If anything about the 230 V side is unclear (e.g. no neutral, D13), have an electrician check it.

## Open checks

- [ ] Fit test with the real board (holes, window offset)
- [ ] 503 box: free depth for PSU + relay + terminal block with the wires (≈ 30 mm), parts tied down
- [ ] Real PSU / relay module / terminal sizes → cradle parameters
- [ ] USB-C / micro-USB position on the 2-USB board (only if a side slot is wanted)
- [ ] Temperature offset of the chamber sensor vs the room node after 24 h (fusion learns it, but
      a big offset means the chamber needs more venting)
