# Mains carrier board and enclosure

A small board that puts the XIAO ESP32-C6 and its own power supply inside a wall
electrical box, powered from the mains, reading the existing wall switches or
buttons on D0 to D5. Firmware, pin map and console contract are unchanged: this
is the same `hue-simple-switch`, with a different way to power and wire it.

Its full design notes, measurements and open questions are in
[`REPORT.md`](REPORT.md).

> [!WARNING]
> **Mains voltage can kill.** This is an uncertified design, produced with AI
> assistance and checked only by KiCad's design-rule check and the scripts
> under [Regenerate the files](#regenerate-the-files). It has not
> been tested by a lab and carries no approval mark (CE, UL, SEC or other).
> Have a qualified electrician install it. Switch the circuit off at the
> breaker before opening the box, and check it is dead with a tester.
> Build and install it at your own risk.
>
> - **Status: experimental.** The maintainer built a v2 board and installed it
>   in a wall, wired for two switches, and it works (2026-11-28). Its
>   enclosure closed, fit between the two modules of a Chilean wall plate,
>   and a firm pull on L, N and the switch wires did not reach the joints or
>   the crimps. L and N were 1.5 wire on that one, not the 0.75 mm² these
>   grooves are sized for; no pull test was done with 0.75 mm². That is one board and one installation: no insulation test,
>   no lab test, and nothing yet about how it holds up over time and heat.
> - **Never connect a USB cable while L and N are connected to mains.**
> - The maintainer is not an electrical engineer. This is a hobby design.
> - Rules and wire colors differ by country and with the age of the wiring.
>   Identify every conductor by testing it, never by its color. In some
>   countries only a licensed electrician may change fixed wiring.
> - An uncertified device in your home's wiring may affect your home insurance.
>
> Read the full [Safety notice](https://hue.tineira.com/safety) and the
> [weak points](#weak-points) before you order anything.

![v2 board in the free space of its box, XIAO on top](renders/iso-1.png)

The board with the XIAO seated, inside the outline of the box it was designed
for (the frame). The power module, PS1, is the block underneath.

## What is on the board

Board 37.9 × 23.65 mm. The XIAO sits on top in sockets, USB-C toward one short
end. The power module lies flat against the underside. A 1 mm slot through the
board separates the mains parts (left of it) from everything else (right of
it); the power module is the only electrical link between the two sides.

| Part | What it does |
| --- | --- |
| L, N | Mains in: two wires soldered through holes at the mains end. The holes and the enclosure's grooves are sized for 0.75 mm² stranded wire |
| F1, Littelfuse 0461.500ER (LCSC C206981) | 500 mA slow-blow fuse, 600 V. Protects the wiring if the module or the varistor fails |
| RV1, KEMET VP3225K401R275 (C600605) | 275 VAC varistor: clamps mains surges at the module input, after the fuse |
| PS1, Hi-Link HLK-PM01 | Sealed, isolated 100-240 V AC to 5 V DC module, flat against the underside. Not placed by JLCPCB: you solder it |
| D1, SS34 (C8678) | Schottky diode that feeds the XIAO's 5V pin; stops a USB cable from powering the module backwards |
| C1, C2, 22 µF 25 V (C45783) | 5 V supply capacitors, before and after D1 |
| J2, JST B7B-PH-SM4-TB (C495700) | Switch inputs: a 7-pin JST PH connector for a crimped housing. Pins 1 to 6 are **D0 to D5**, pin 7 is **GND**. Low voltage (3.3 V) only |
| C11-C16, 10 nF (C57112), and R11-R16, 1 kΩ (C21190) | One pair per input: 10 nF from the J2 pin to GND, then 1 kΩ in series to the XIAO pin |
| U1, Hanxia 1x6 and 1x2 sockets (C46635842, C46635838) | 8.5 mm tall SMD sockets for the XIAO, at D0 to D5 and at 5V and GND |
| Header | A 2.54 mm male header (for example XFCN PZ254V-11-07P, C492406) cut to 6 and 2 and soldered to the XIAO. Not placed by JLCPCB |

The inputs have no pull-up resistors on the board: the firmware turns on the
chip's own pull-up on each input. A closed switch pulls its pin to GND.

The pin map is the firmware's (see the repo [README](../README.md) and
[`docs/wiring-switches.svg`](../docs/wiring-switches.svg)): D0 to D5 are GPIO 0, 1,
2, 21, 22 and 23. BOOT (hold 3 s to re-pair with the Hue Bridge) and RESET are
the XIAO's own buttons; in the closed box they cannot be reached.

Isolation: everything connected to L or N keeps at least **6 mm** of clearance
and creepage to all other copper. Measured on the design files and on the copper
Gerbers, the closest pair is 6.13 mm (J2's mounting tab to F1). Mains copper is
only 1.0 mm from the board edge and from the slot. The method and
every figure are in [REPORT.md](REPORT.md#isolation-measured-two-ways).

Schematic: [`hue-simple-switch-mains-schematic.pdf`](hue-simple-switch-mains-schematic.pdf)
(KiCad: `hue-simple-switch-mains.kicad_sch`). `build.py` writes the board and its
nets directly; [`schematic.py`](schematic.py) states the same circuit as a
schematic and checks, part by part and pad by pad, that it matches the board.
It is a second statement of the same parts list, written after the board: it
proves the two agree, not that the circuit is right against the datasheets.
The BOM is in [`panel/`](panel/).

The console's build guide has a short "can I use it?" check, a before-and-after
wiring drawing and the installation order to show your electrician:
[hue.tineira.com/how-to](https://hue.tineira.com/how-to?product=simple&topic=build&level=wall).

## Does it fit my box?

Outside of the closed box, with the tape: **38.3 × 24.05 × 35.5 mm**. Installed,
the switch wires fold over one end, which adds about 1.5 mm in length. Past the
floor they carry on straight down into the wall box, like L and N.

It has been installed once, in a Chilean box with an Italian-style plate: a
3-module support with a switch module in positions 1 and 3 and the board behind
the free middle position. The XIAO faces the plate and the power module faces
the back of the wall box. Its 24.05 mm side fits between the two modules, its
38.3 mm side runs along their length, and the 35.5 mm goes into the box, with
its wires carrying on behind it. The
width between the modules is the tight dimension.

Anywhere else it has not been tried. It needs a free space of **38.3 × 24.05 mm,
35.5 mm deep**, beside or behind the mechanism, plus room behind it for its
wires and for the lever
connectors. Measure your box. The table is for reference only, not a promise
that it fits:

| Box | Interior (typical) |
| --- | --- |
| EU round, Ø60 mm (DIN 49073) | Ø60 × 40 mm, or 60 to 65 mm deep |
| US single gang | about 51 × 76 mm, 2.5 to 3.5 in deep |
| UK 86 × 86 (BS 4662) | 75 × 75 mm, 25, 35 or 47 mm deep |
| Chile, rectangular for Italian-style plates | about 50 × 95 mm, 40 to 50 mm deep |

These dimensions come from retail listings, not standards. In a metal box,
Wi-Fi range drops a lot; plastic boxes are better.

## Before you install: requirements

- **A neutral wire in the box.** The power module needs L and N. Many switch
  boxes (in Chile, and in older US and European homes) only have the switched
  live and the live feed, with no neutral. Without a neutral this board cannot
  be used. There is no safe no-neutral version for this design.
- **The Hue bulbs must be powered all the time.** The wall switch no longer
  switches the lamp; the lamp's live is joined straight through (as the
  existing Hue setup already requires).
- **The switch wires must be completely disconnected from the mains.** The
  wires that run from the box to each switch or button were mains wires. After
  the conversion they carry only 3.3 V from J2. Every one of them must be
  disconnected from L, N and the lamp at both ends, and must go only to the
  switch and to J2. If any of them still touches mains anywhere, the XIAO,
  and anyone touching its USB port, will be at mains voltage. An electrician
  must check this.

## Order assembled boards (JLCPCB)

The order files are in [`panel/`](panel/): a 3-board panel
(70 × 88.95 mm; 5 panels make 15 boards).

- `hue-simple-switch-mains-panel-gerbers.zip`: the Gerbers.
- `hue-simple-switch-mains-panel-bom.csv` and `hue-simple-switch-mains-panel-cpl.csv`: every part JLCPCB places,
  all on the top side.
- `hue-simple-switch-mains-panel-with-ps1-bom.csv` and `-cpl.csv` add PS1, only to see it in
  JLCPCB's preview. Order with the files without PS1.

Before you order:

- **The rotations in the CPL were not checked in JLCPCB's preview.** Check every
  part's rotation there before you confirm the order.
- The socket maker limits reflow to 240 °C for 30 to 60 s, or 260 °C for 5 s.
  JLCPCB's profile was not checked against that.
- Not on the BOM: PS1 (HLK-PM01), the XIAO ESP32-C6, the 2.54 mm male header,
  J2's mating parts (a JST PH 7-pin crimp housing, PHR-7, and PH crimp contacts
  for your wire), the L and N wires, polyimide tape and the printed parts.

When the panels arrive, cut the tabs: do not bend the board. File every tab
flush with the outline (a tab left on makes the tape bulge), and check RV1's N
pad afterwards.

## Check the board

No check procedure has been written for this board yet. The idea: before the
board ever sees mains, a multimeter check for shorts between the mains side and
the low-voltage side, and a first power-up through a lamp in series. Passing
such checks does not show that a board is safe: a multimeter cannot find an
isolation gap that is too small, and it missed one on an earlier board.

## First setup (USB, never on mains)

Set up the XIAO with the board **not connected to mains**: either the XIAO on
its own before it goes into its sockets, or the finished box with L and N
connected to nothing. On the first print a USB-C cable plugs into the XIAO with
the box closed.

1. Flash and provision it over USB-C like any other hue-simple-switch: Chrome
   on [hue.tineira.com](https://hue.tineira.com) → Devices (see the main
   [README](../README.md)). Pair the Hue Bridge and set up the inputs.
2. Unplug USB.

After installation, updates come over Wi-Fi (firmware 0.6.0 and newer), so USB
is never needed in the wall.

> [!CAUTION]
> **Never connect a USB cable while L and N are connected to mains.** The power
> module is isolated, but a fault, a wrongly wired switch line or a damaged
> module would put mains on the USB cable and on your computer. Nothing on the
> closed box warns about this: the old enclosure's MAINS OFF mark is gone.

## Put it together

This is bench work, done before the electrician comes. The finished box has
the L and N tails and the switch wires coming out of it, ready to join.

1. **Solder PS1** flat against the underside, its case against the board. Its
   pins stand 3.4 mm proud of the top.
2. **Solder the header to the XIAO**, cut to 6 pins (D0 to D5) and 2 pins (5V
   and GND).
3. **Solder L and N.** Short tails of 0.75 mm² stranded wire through the two
   holes at the mains end, soldered on the XIAO side. Bend each 0.9 mm outward
   under the board.
4. **Slide the tray up around PS1**, with L and N in their grooves. The tray's
   floor is marked L and N.
5. **Crimp the switch wires and mate them with J2, with the XIAO out.** J2
   cannot be reached once the XIAO is in: any change to these wires means
   pulling the XIAO. Use 24 to 30 AWG wire. The connector takes 0.8 to 1.5 mm
   outside diameter, but seven 1.5 mm wires do not fit in the 2.8 mm under the
   XIAO; the enclosure is drawn for 1.3 mm. Pin 1 to 6 is D0 to D5, pin 7 is
   GND (the silkscreen labels them; read them with the XIAO out). Mark each
   wire with its pin: once the box is closed they leave it in one flat row.
6. **Lay the wires toward the USB end**, in one flat row, never over the slot
   toward F1 or RV1.
7. **Seat the XIAO**, USB-C toward the end of the board without the mains
   parts, on the silkscreen marks. Nothing keys the sockets. One pin off toward
   USB puts 5 V on the XIAO's GND and its USB-C then stands past the board
   edge; one pin off the other way gives it no power. Neither was tried, and the
   cap does not close on a XIAO one pin off.
8. **Lay the wires in the cap's slot and lower the cap straight down.** The
   wires leave through the open slot in the end wall, under the USB-C.
9. **Fold the switch wires flat down the end face.**
10. **Wrap the tape:** polyimide (Kapton) tape, two wraps of 3 turns each. The
    main one, about 19 mm wide, round the cap, the board's edge and the top of
    the tray; the second, about 8 mm wide, round the rest of the tray down to
    the floor's edge, without overlapping the first. The tape holds the parts
    together, covers the side windows and is the only strain relief of both
    sets of wires. Past the floor, the switch wires carry on straight down,
    like L and N.

To open the box later, cut the tape on J2's long side: the other long side has
RV1's window.

![The closed box: tape, L and N at one end, the switch wires folded over the other](enclosure/preview-closed.png)

## Wire it

```text
 mains L (permanent live) ── lever connector ── L tail      Hue lamps: live joined straight through,
 mains N ─────────────────── lever connector ── N tail      not through the switch any more

 switch 1 ── J2 pin 1, D0      switch 4 ── J2 pin 4, D3
 switch 2 ── J2 pin 2, D1      switch 5 ── J2 pin 5, D4
 switch 3 ── J2 pin 3, D2      switch 6 ── J2 pin 6, D5
 J2 pin 7, GND ── other terminal of switch 1 ── jumper ── other terminal of switch 2 ── …
```

- L and N are the tails soldered to the board. Join each to the permanent live
  and to neutral with a lever connector (for example WAGO 221).
- The J2 wires are thin. Where a switch is wired with solid 1.5 mm² wire,
  join that wire to its J2 wire with a lever connector. Check
  the connector's smallest wire size; many start at 0.2 mm² (about 24 AWG),
  so use 24 AWG for J2 if you join it this way.
- Use only the inputs you need, and set each one up in the console (toggle
  switch or push button).
- The common return of all switches is the single GND wire, pin 7: it goes to
  the other terminal of the first switch, and a short jumper joins that
  terminal to the other terminal of the next switch, and so on, the way the
  live is often looped from switch to switch.
- Earth (PE): the module does not need it. Connect the box's earth wires to each
  other as before, not to this board.

## Print the enclosure

![Exploded: cap, board with the XIAO, tray](enclosure/preview-open.png)

- [`enclosure/enclosure-cap.stl`](enclosure/enclosure-cap.stl)
  (print it roof down) and
  [`enclosure/enclosure-tray.stl`](enclosure/enclosure-tray.stl)
  (floor down). No supports and no bridges.
- Plastic: **not PLA** (it softens and creeps in a warm wall box). Use PC, ASA
  or PETG; ideally a flame-retardant (UL 94 V-0) grade. The thinnest walls are
  0.8 mm, two lines with a 0.4 mm nozzle.
- The tray holds PS1, whose own case is the outside on its two flush sides.
  L and N run down the tray's end face in open grooves.
- The cap has a wall through the board's slot that divides mains from low
  voltage, and a roof that sits just over the USB-C and holds the XIAO down.
  Where a part sits almost against the board's edge, the cap has a window
  instead of a wall, and the tape covers it: RV1, J2, the socket feet, and D1,
  C2, R11 and PS1's DC pins at the USB end.
- **In RV1's window, and over L and N where they step out under the board, the
  tape is the only cover over mains.** Do not leave the tape off, and keep it
  whole.
- The printed parts follow the board's outline exactly; only the tape adds to
  it.
- Source: [`enclosure/enclosure.scad`](enclosure/enclosure.scad)
  (OpenSCAD). `part = "assembly"`, `"open"` or `"section"` shows the board
  inside it.

## Weak points

The full list, with the numbers, is in
[REPORT.md](REPORT.md#weak-points). In short:

- **No EMI filter.** Hi-Link says the module needs a 0.1 µF safety capacitor and
  a common mode choke to pass certification. This board has neither.
- **F1's breaking capacity is 50 A** at 250 VAC. A hard short on a wall circuit
  can exceed that. A strong surge can also open F1, which is soldered, and
  leave the switch dead.
- **The tape is the only cover over mains** in RV1's window and over L and N
  under the board, and the only strain relief of every wire. How it holds up
  over time and heat is not known.
- **Isolation margin:** 0.13 mm over 6 mm at J2's tab, with no fabrication
  tolerance added.
- **SMD sockets:** plugging and pulling the XIAO loads solder feet only.
- **PS1 flat on the board:** nothing under it can be cleaned or inspected, and
  the temperature in the closed box against its 60 °C limit was not measured.
- The switch wires lie over PS1's DC pins and close to D1, under the tape;
  whether they chafe there was not checked.
- An earlier board, withdrawn in October 2026, had GND copper 1.5 mm from
  mains copper. One passed multimeter checks, ran on mains and later failed.
  Boards made from its files must not go on mains.

## Regenerate the files

The board, panel and order files are generated. With KiCad 10's own Python:

```bash
"$LOCALAPPDATA/Programs/KiCad/10.0/bin/python.exe" hardware/build.py
"$LOCALAPPDATA/Programs/KiCad/10.0/bin/python.exe" hardware/panel.py
```

`build.py` writes the footprints, the board and its copper, runs DRC, exports
the STEP model, renders `renders/` and runs `measure.py`, then `schematic.py`.
`schematic.py` writes `hue-simple-switch-mains.kicad_sch` and its PDF, runs ERC,
and compares the schematic's netlist with the board, or it stops: every part with
pads must be in both, with the same reference, value and footprint, the same set of
pin and pad numbers, and the same net on every pad. Repeated references and pad
numbers stop it too (J2's two mounting tabs share `MP`, and its `MP` is marked
not connected). The mechanical footprints with no pads (XM1, the XIAO model, and
BOX1, the box outline) are not in the schematic. It also checks the pin names of
PS1 and D1 in KiCad's library, and it can run on its own against the current board. `panel.py` builds the 3-board
panel and its JLCPCB files in `panel/`. Both stop on any clearance,
creepage, edge, hole, keepout, short or unconnected error, and both run
`proof.py`, which breaks each mains rule on a scratch copy and stops the build
if DRC does not report it. The 6 mm rules are in `hue-simple-switch-mains.kicad_dru`,
written from `pcb.py` and `build.py`. The KiCad project file
`hue-simple-switch-mains.kicad_pro` is build.py's template for the project settings and
net classes, so it stays in git.

The enclosure: `enclosure.scad` in OpenSCAD
(`openscad -o enclosure-cap.stl -D 'part="cap"' enclosure.scad`, and `"tray"`).
`enclosure/check.py` checks the fit of both parts against the board model and
the wire runs; `enclosure/export_board.py` rebuilds the board's STLs for
`board.scad` from KiCad.

You can open `hue-simple-switch-mains.kicad_pro` in KiCad 10 to look around; changes made
there are lost at the next regeneration.

## Credits and licenses

- Stock footprints and 3D models (resistors, capacitors, the diode, J2): the
  KiCad libraries (CC BY-SA 4.0 with the KiCad libraries exception).
- The board design and enclosure (the KiCad project files, `lib/`, `panel/`,
  `renders/`, `reports/`, `enclosure/`) are [CERN-OHL-P-2.0](LICENSE), a
  permissive open hardware license with a disclaimer written for physical
  hardware. The generator scripts (`*.py`, `enclosure/*.py`) are software and
  stay MIT, like the rest of this repository.
