# Mains board v2: routed, soldered wires, all SMD but PS1

**Status: experimental.** Prototypes were ordered on 2026-11-01 from the files in `panel/`, then named `v2-fit-panel-*` and unchanged since commit 32dfc4e (Gerber zip sha256 begins b4a389465dc5f92d). On 2026-11-29 the project was renamed `hue-simple-switch-mains` and regenerated (TIN-1258): the board and panel items are the same, and the order files differ in their names, project name, creation dates and the order KiCad writes the Gerbers. The sha256 above is the old zip's; the BOM and CPL are byte-identical. The maintainer assembled one, installed it in a wall wired for two switches, and it works (2026-11-28). That is one board and one installation: no insulation test and no lab test.

**Routed and connected. Mains isolation passes on the design files and on the copper Gerbers.** A 3-up panel is in `panel/`. Beyond that one board in use, nothing below has been tested. Uncertified, AI-assisted mains design. Nothing here is proof of safety. Tags: **M** measured from the files, **D** datasheet or distributor, **A** assumed.

## Arrangement
Board 37.9 x 23.65 lying flat. PS1 sits flat against its underside, with no spacer, moved 4 mm toward +x. L and N are wires soldered through two holes at the -x end, beside PS1's case. Mains parts sit left of a 1 mm slot; everything else sits right of it. PS1 is the only electrical link, and two copper-free bridges remain at the long edges (2.8 mm each). The XIAO lies long-axis along the box, USB toward +x, on SMD sockets and standard headers. J2 runs along the slot, under the XIAO's left end, and its wires bend out from under the XIAO.

## Routing
- Six input rows, one per J2 pin, each pin -> 10 nF -> 1 k, in a line under the XIAO. Tracks 0.25.
- Signals drop to the bottom after the resistor and fan out in lanes to the D0-D5 socket; D1 rises on top.
- +5V and +5V_PSU on top, 0.5.
- GND is a pour on the bottom, right of the slot. It stays 6.5 from all mains copper.
- J2 pin order is pin 1 to 6 = D0 to D5, pin 7 = GND.

## Parts
| Ref | Part | Note |
| --- | --- | --- |
| L, N | Two wires, holes 1.5 / pads 2.6 | 0.75 mm2 stranded assumed |
| F1 | Littelfuse 0461.500ER, C206981 | 500 mA Slo-Blo, 600 V, 50 A at 250 VAC, 0.56 ohm, melting I2t 0.84 A2s, UL and CSA. Pads match the datasheet. Hi-Link's datasheet V2.21 asks for 0.5 A / 250 VAC slow blow. D |
| J2 | JST B7B-PH-SM4-TB, C495700 | 7 pins, 2.0 pitch, SMD top entry, 30 to 24 AWG, wire OD 0.8 to 1.5, crimped. Body 6.6, mated 8.6. D |
| RV1 | KEMET VP3225K401R275, C600605 | TDK CU3225 land pattern, 4.7 tall. 275 VAC; Hi-Link suggests 10D561K, a larger 350 VAC part. D |
| U1 | Hanxia HX PM2.54-1x6P TP H8.5-YQ, C46635842, and 1x2P, C46635838 | SMD staggered feet, type B. Body 8.5, 8.9 with feet, 15.74 long, 2.5 wide, 3 A, 1000 VAC, gold flash. D. LCSC listing: 540 and 805 on 2026-10-31 |
| Header | 2.54 male header, as XFCN PZ254V-11-07P, C492406, cut to 6 and 2 | Plastic 2.5, post 6, tail 3. D. Not placed by JLCPCB |
| PS1 | HLK-PM01, reused | Flat on the board, pins 3.4 proud of the top |

## Silkscreen
`silk.py` draws all of it, in the look of hue.tineira.com: J2 pin labels (D0 to D5, G), plain references with no panel suffix, a mains warning, the ring logo, and on the bottom strip beside PS1 the 220 V and uncertified marks, so they stay on the board once the rails are off. The rails carry the grid, a ruler, the three setup steps, a 1:3 side view and the order text. Footprint silk is removed and redrawn clear of pads and vias, which is why DRC lists `lib_footprint_mismatch` 22. With the XIAO in place it hides the right edge of the J2 labels; they are meant to be read with it out, when the wires go in. The same goes for the insertion marks: a USB arrow, 5V and GND at the short socket, and marks where the XIAO's USB end lands.

## Isolation, measured two ways
| What | Design files | Copper Gerbers (10 um raster) |
| --- | --- | --- |
| Mains to other copper, same layer | 6.13 | 6.14 top, 9.75 bottom |
| Mains top to other copper bottom, in plan | n/a | 6.39 |
| Mains bottom to other copper top, in plan | n/a | 10.04 |
| Mains to board edge | 1.00 | 1.00 |
| Mains to slot | 1.03 | Included in the edge figure |

The closest pair is J2's mounting tab, copper with no net: 6.13 to F1, 6.15 to RV1. `measure.py` skipped such copper until 2026-11-01, so its 7.135 was wrong; it now agrees. The Gerber script reads each object's net attribute and draws rounded pads with square corners, so it reads low, never high. It found the bottom pour 5.94 from F1's pad across layers, which DRC does not check; the pour margin went from 6.05 to 6.5, and the figure above is after that change.

## Panel
`panel.py` builds 70 x 88.95 mm, 3 boards, 5 panels = 15 boards. Each board has 4 tabs of 5 mm with mouse bites on its short sides, plus 3 fiducials and 4 tooling holes on the frame. Measured per board on the panel's Gerbers: same layer 6.14 top and 9.75 bottom, across layers 6.39 and 10.01, edge and slot 1.00 (0.99 at raster resolution). Unconnected 0. DRC reports no clearance, creepage, short or edge error. KiCad 10 was handing the board's own `MAINS_AREA` rule area and the mouse bites to the creepage rule, which gave 12 false reports; the rule now skips items with no net, and copper with no net stays under the clearance rule. The BOM has every part JLCPCB would place; PS1 and the two wires are left out. `hue-simple-switch-mains-panel-with-ps1-bom.csv` and `-cpl.csv` add PS1 (C209903, bottom, rotation 180) only to see it in JLCPCB's preview. Its pads match LCSC's footprint: 5.0, 29.4, 5.2 and 10.2, with the pad centre on the case centre. Rotations in the CPL were not checked in JLCPCB's preview.

3D to the XIAO, from model numbers: F1 body 9.20, RV1 body 8.31, mains copper about 12.0. M

## Height stack (from box bottom)
PS1 0 to 15.0 (D). Board 15.0 to 16.6. F1 top 19.7, RV1 21.3, J2 with housing 25.2 (D), socket 25.5 (D), XIAO 28.0 to 29.0, USB-C top 32.3, **margin 3.7** (approximate). Room for the wires to bend between the mated J2 and the XIAO: 2.8.

## DRC and rule proof
`kicad-cli pcb drc --refill-zones --save-board --severity-all --format json -o reports/drc.json hue-simple-switch-mains.kicad_pcb`

Unconnected **0**. Clearance 0, creepage 0, shorts 0, edge 0, keepout 0. Others: `courtyards_overlap` 12 (pads and bodies do not touch; smallest body gaps J2 to socket 0.32, R11 and R12 to socket 0.49). The sockets no longer cover PS1's DC pads: the XIAO moved 0.6 mm left for that, and its USB-C end sits 0.6 mm inside the box.

`kicad-cli` exits 0 with violations, and a `.kicad_dru` it cannot parse is dropped silently. So `build.py` and `panel.py` now stop on any clearance, creepage, edge, hole, keepout, short or crossing error and on anything unconnected, and each runs `proof.py`, which stops the build if a rule does not fire.

Rule proof on scratch copies, deleted after: GND tracks about 3 mm from mains on each layer, and mains tracks at the left edge and at a mouse bite. Hits on the board: clearance 2, creepage 2, edge 1, keepout 2. On the panel, all three boards: clearance 9, creepage 6, edge 6, keepout 6, holes 6. Do not narrow these rules to pads or exclude `MAINS_AREA`: two reviews proposed that on 2026-11-01, and on scratch copies each stopped catching the GND tracks. The schematic (`schematic.py`) is checked against the board part by part and pad by pad each time `build.py` runs (not `panel.py`).

## Moving J2 toward the slot
Not possible beyond 0.13 mm. Its tab is 6.13 from F1 and 6.15 from RV1, and RV1 cannot move left.

## Assembly and use
- **Tabs:** cut them, do not bend the board, and check RV1's N pad after. File every tab flush: each mouse-bite tab can stand 0.25 proud of the outline, and the printed parts stop exactly at the outline, so a tab left on makes the tape bulge there.
- **Order:** crimp and mate J2 first, with the XIAO out. It cannot be reached afterwards, and any change to the wires means pulling the XIAO.
- **J2 wires:** lead them toward +x, under the XIAO and out under the USB-C, never over the slot toward F1 or RV1 (Enclosure, J2).
- **XIAO:** USB toward +x, on the silkscreen marks. Nothing keys the sockets. With the header cut to 6 and 2, one pin toward USB puts +5V on the XIAO's GND with no return, and its USB then stands 1.94 past the board edge, so it does not fit the box. One pin the other way gives it no power. Neither was tried.
- **USB:** flash only with no mains connected. On the first print a USB-C cable plugs in with the box closed (2026-11-28). Updates in the box are over Wi-Fi.

## Enclosure
`enclosure/enclosure.scad`, reworked for the installed routing (TIN-1254). First print (commit d478694) assembled on 2026-11-28 by Tomas, wired for two switches: it closes, the tape holds it, and it fits between the two modules of a Chilean wall plate. L and N, in 1.5 wire (outside diameter not measured), sit well in their grooves, and a firm pull on L, N and the J2 wires did not reach the joints or the crimps. The board goes between the two modules of a Chilean wall plate, XIAO toward the plate and PS1 toward the wall box, so the width between the modules is the tight dimension. The cap and the tray follow the board's outline exactly, 37.9 x 23.65, and only the polyimide tape adds to it: **38.3 x 24.05 x 35.5 with the tape** (was 39 x 24.5 x 40), plus about 1.5 in length where J2's wires fold over the USB end. Below the floor the J2 wires carry on straight down into the wall box, like L and N (Tomas, 2026-11-28), so nothing adds to the 35.5 height. Two printed parts; the plug is gone. Two wraps of tape (3 turns each, about 0.2 per side, datasheet needed): the main one, 19 wide (assumed), from 9.6 under the board's top to 9.4 above it, round cap, board edge and tray; a second one, 8 wide, round the rest of the tray down to the floor's edge, so the two do not overlap and the width stays 24.05. They hold the parts together, cover the windows and are the strain relief of both sets of wires. To open the box, cut the tape on J2's long side; the other long side has RV1's window.

- **Cap:** one wall inside, through the slot, divides mains from low voltage: 0.8 tongue, 1.5 above the board, up to the roof. Neither set of wires crosses it. The roof is 1.2 thick and its underside sits 16.5 over the board, 0.2 over the USB-C shell with a 1.6 XIAO board and about 0.6 with the 1.25 board in Seeed's 3D model, so the roof itself holds the XIAO down (Tomas, 2026-11-28: as low as the XIAO allows). The cap carries no text or logo. A XIAO one pin off stops the cap closing, at the slot wall or the end wall.
- **Side windows:** where a part sits almost against the board's edge, the wall over it would have been 0.15 to 0.45, so the cap is open there and the tape covers the part (Tomas, 2026-11-28): RV1 (mains, 8.5 long, 5.0 high), J2's tab and housing (5.7 long, 9.0 high), the 1x6 socket's feet (12.0 long, 0.7 high; the real feet with solder were not measured against 0.7), and at the USB end D1, C2, R11 and PS1's DC pins (open up to 4.2 across 18.3 of the end). **In RV1's window the tape is the only cover over a mains part.** All windows sit under the tape.
- **J2:** the wires leave the mated housing upward, turn toward +x in one flat row centred under the USB-C (1.45 pitch), run under the XIAO in the 2.8 gap between the housing and the XIAO, drop over C2 and R11 and leave through an **open slot** in the end wall, 10.7 wide, that runs from the board up to the roof. The XIAO's USB-C shell (8.94 wide) reaches 1.3 into the end wall, so any sill across the end wall would hook under it and the cap could only go on tilted, with almost no margin (Fable review); through the slot the cap goes straight down (Tomas, 2026-11-28). Above the main wrap the slot is open into the low-voltage side. Outside they fold flat down the end face under the tape and carry on straight down past the floor into the wall box, like L and N (Tomas, 2026-11-28). Tomas fitted seven wires in the gap under the XIAO on 2026-11-28.
- **L and N:** soldered on the XIAO side, they leave the board's underside, step 0.9 outward in a 4.4 pocket and run down the tray's -x end face, each in an open groove 2.8 deep and 3.2 wide, flush with the outline, past the floor into the wall box. Both wraps cross the grooves and hold them; groove to PS1 is 0.95 below the pocket. The pocket is open to the outside face and to PS1's case, so **there the tape is the only cover over L and N** (Tomas, 2026-11-28), as over RV1 in its window. The groove is exactly as deep as the assumed wire, so the tape grips without preload; measure the real wire and make the groove 0.2 to 0.3 shallower if the pull test fails. Their wire is assumed 2.8 outside (0.75 mm2); a thicker one stands proud of the outline. The tray's floor is marked L and N beside the grooves.
- **USB-C:** a cable plugs in with the cap on, on the first print (Tomas, 2026-11-28), through the 10.7 wide slot under the roof. A plug with a wider moulding may not fit. Plug it in only with no mains connected; updates in the box are over Wi-Fi. The old opening for a cable and its MAINS OFF mark are gone, so nothing on the box warns about the mains.
- **Tray:** holds PS1, whose case is the outside on its two flush sides; the two wraps cover those faces down to the floor's edge.
- **Walls, from the model:** no wall under 0.8 along x, y or z in either part (`check.py`, 0.05 grid, the floor's L and N left out; under them the floor is 0.8). Mains end 0.8, mains sides 0.85, low-voltage sides 1.75 and at least 1.8, USB end 1.65. Roof 1.2, floor 1.2. **M**
- **Checked:** `enclosure/check.py` renders both parts, the XIAO with its headers and both wire runs, and tests surface points of every board part, the XIAO and the wires against the plastic: none inside, and neither part extends past the board's outline. It also moves the tray straight up into place and the cap straight down, 30 mm in 0.25 steps, and nothing blocks either. Tightest gap, intended: tongue to PS1 0.1. board.scad repeats some of enclosure.scad's numbers for the wire runs (z_back, wire sizes): change both together. **M**
- **Assembled model:** `enclosure/board.scad` shows the board in OpenSCAD, and `enclosure.scad` draws it inside the case (`part` = `assembly`, `open`, `section`). `export_board.py` rebuilds `board/*.stl` from KiCad, one file per colour. The XIAO is redrawn from the sizes in Seeed's 3D model (GrabCAD, kept out of this repo), major parts only. PS1, J2, RV1, F1 and the sockets are the same plain boxes as in KiCad, so use it for pictures and rough fit, not as a measurement. The wire runs follow the installed routing at assumed sizes.
- **Assembly order:** solder L and N and bend them 0.9 outward under the board; slide the tray up around PS1, with L and N in their grooves; crimp and mate J2 with the XIAO out; lay the wires toward +x; seat the XIAO; lay the wires in the slot and lower the cap straight down; fold them flat down the end face; wrap the main tape, then the second one below it; the J2 wires, like L and N, carry on down past the floor.
- **Not verified:** a real XIAO's thickness (build.py assumes 1.0, Seeed's 3D model shows 1.25, no board measured), PS1's case tolerance, print tolerances beyond that one print, the L/N wire's measured outside diameter, other cable ends, how the tape holds up over time and heat, and the J2 wires lying over PS1's DC pins (3.4 proud, under C2's window) and 0.3 in front of D1's bare terminals, in the same window, without chafing.

## Weak points
- **SMD sockets:** plugging and pulling the XIAO loads solder feet only, on 8 pins. Not tested.
- **Isolation margin:** 0.13 at the J2 tab. It meets 6.0 and creepage around the slot is longer, but fabrication tolerance was not added to it.
- **Socket reflow:** Hanxia's drawing limits it to 240 C for 30 to 60 s, or 260 C for 5 s. JLCPCB's profile was not checked against that.
- **Socket and header fit:** the drawing does not give the hole size or contact depth. A standard 0.64 mm square post in this socket is assumed.
- **Wire bend:** 7 wires bend within 2.8 mm under the XIAO. Tomas fitted them on 2026-11-28; a 1.5 mm OD wire would not fit. Input parts sit right beneath that space.
- **PS1 flat:** nothing can be cleaned or inspected under it, and the GND pour lies against its case. Temperature in the closed box against its 60 C limit was not measured.
- **No EMI filter:** Hi-Link says the 0.1 uF safety capacitor and the common mode choke cannot be left out to pass certification. This board has neither and is not certified.
- Nothing on the board holds the wires. The tape over the grooves and over the J2 wires on the end face is their only strain relief. On the first print a firm pull on L, N (in 1.5 wire) and the J2 wires did not reach the joints or the crimps (2026-11-28); not tried with 0.75 mm2.
- 24 AWG is the connector's limit: crimped tails and a splice to thicker wire.
- **F1 breaking capacity:** 50 A at 250 VAC. A hard short on a wall circuit can exceed that, and the datasheet does not cover it. The datasheet is for telecom equipment; it neither lists nor rules out mains input. Owner's choice on 2026-10-31: keep it for this prototype order. Schurter UMT-H (1500 A, C6384960) and Littelfuse 885 do not fit the mains area; BHFUSE BSMD2410C-1100T (100 A, 1 A, C49269485) fits but its rating and UL file are unconfirmed.
- **F1 and surges:** Littelfuse says the 0.5 A part opens in the GR-1089 100 A surge tests. A strong surge can leave the switch dead, and F1 is soldered.

## Not verified
No insulation test, one assembled board, not opened in the KiCad window. The schematic was written after the board, from the same parts and nets, and only proves the two agree. Socket pads match Hanxia's drawing of the 1x6 part (1.02 x 3.0, 6.0 overall, type B stagger); the 1x2 part has no drawing here, and its pads are 3.17 long in LCSC's footprint, 3.0 here. Panel tab strength is not tested, and the mouse bites of the upper left tab sit 1.0 from RV1's N pad, which meets the edge rule with nothing to spare.
