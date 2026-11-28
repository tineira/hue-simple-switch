// hue-simple-switch mains board v2: printable enclosure (OpenSCAD 2021+).
// Outside about 38.3 x 24.05 x 39 mm with the tape, plus the J2 wires folded over the USB end.
// Untested: nothing has been printed.
//
// Installed in a Chilean wall plate between two switch modules: the XIAO faces the plate,
// PS1 faces the wall box. The width between the modules is the tight dimension, so the
// printed parts follow the board's outline and only the tape adds to it.
//
// Two printed parts, then polyimide tape:
//   tray - under the board: holds PS1. PS1 is flush with the board on two sides, so its own
//          case is the side of the tray there. L and N run down the outside of its -x end,
//          each in an open groove, into the wall box.
//   cap  - over the board: the wall through the board's slot and the stop over the XIAO's
//          USB-C. J2's wires run under the XIAO toward +x and leave through an open notch in
//          the end wall, under the USB-C opening. USB-C is open at the end: use it only with
//          the mains disconnected.
// Where a part sits almost against the board's edge (RV1, J2's tab, D1, the socket feet, C2
// and R11), the cap has a side window instead of a wall thinner than min_wall.
// The tape runs around the tray, the board's edge and the cap, over the J2 wires on the +x end
// face and over L and N in their grooves. It holds the parts together and is the strain relief
// of both sets of wires. To open the box, cut it on a long side, where no wires run.
//
// The cap cannot close on a XIAO seated one pin off: the slot wall stops one side and
// the end wall the other.
//
// Render one part:  openscad -o cap.stl -D 'part="cap"' enclosure.scad
// Coordinates are the board's (build.py, KiCad: x right, y DOWN, about the box centre),
// mirrored at the end so the parts match the real board seen from the XIAO side.
// z = 0 is the board's top face.
//
// Print in a flame-retardant or at least heat-resistant plastic (PC, ASA, PETG; ideally
// a V-0 grade), not PLA. Cap with its roof down, tray with its floor down. No supports;
// the bridge over the USB-C opening is 12.5 mm.

part = "assembly";      // "cap", "tray", "assembly", "open", "section", "print"
section_y = 0.83;       // "section": the cut, y up as in board.scad; 0.83 is the XIAO's centre
marks = true;           // engraved text and logo (check.py turns them off to measure walls)

/* [Outside] */
tape     = 0.2;         // tape stack per side: 3 turns of about 0.06
tape_w   = 19;          // tape width (assumed 19 mm): z -9.8 to 9.2, over the windows, the notch
tape_z   = -9.8;        // and the top of the L/N grooves
min_wall = 0.8;         // two lines with a 0.4 nozzle
out_z    = 39;

/* [Wires] */
mains_wire = 2.8;       // 0.75 mm2 wire, about 2.8 outside (assumed)
j2_wire    = 1.3;       // J2 tails: JST takes 0.8 to 1.5 outside
n_wires    = 7;
usb_plug   = [12.5, 7.0];   // moulded end of a USB-C cable (assumed): it must reach the XIAO

/* [Stack, from build.py] */
board    = [-18.9, -11.85, 19.0, 11.8];
board_t  = 1.6;
slot     = [-6.75, -5.75, -9.0, 9.0];
floor_t  = 1.2;
roof_t   = 1.6;
ps1_h    = 15;
ps1_x0   = -15;         // case, x: -15 to 19, y: -11.85 to 8.15
ps1_y1   = 8.15;
wire_l   = [-16.6, 8.0];
wire_n   = [-16.6, 3.0];
xiao     = [-3.94, -9.72, 17.10, 8.06];     // board outline
xiao_z   = 11.4;
usb_top  = 15.7;
usb_y    = -0.83;
usb_z    = 14.05;
xiao_t_max = 1.6;       // usb_top and usb_z hold for build.py's 1.0; Seeed's 3D model gives 1.25

$fn = 48;

use <board.scad>

// derived: the plastic follows the board's outline
xl = board[0];
xr = board[2];
yl = board[1];
yh = board[3];
z_floor = -board_t - ps1_h - floor_t;
z_top   = z_floor + out_z;
z_ceil  = z_top - roof_t;

echo(str("Outside with the tape: ", xr - xl + 2 * tape, " x ", yh - yl + 2 * tape, " x ", out_z, " mm"));

// mains chamber, slot wall, low-voltage chamber
m_x = [-18.1, -7.0];
m_y = [-11.0, 10.95];
lv_x = [-5.5, 17.35];
lv_y = [-10.1, 8.35];
usb_low      = usb_z - usb_plug[1] / 2;
usb_top_open = usb_z + xiao_t_max - 1 + usb_plug[1] / 2;

// J2's wires: one flat row centred under the USB-C, out of the notch
j2_pitch = 1.45;
notch    = [usb_y - 5.35, usb_y + 5.35, 7.0];   // y0, y1, top; open down to the board

// L and N: grooves in the tray's -x end face, deep enough to keep the wire inside the outline
groove_x  = xl + mains_wire;                    // groove bottom
groove_w  = mains_wire + 0.4;
pocket_h  = 4.4;                                // under the board: room for the wire to step out

assert(ps1_x0 - 0.15 - groove_x >= min_wall - 1e-6, "wall between the L/N grooves and PS1");
assert(usb_low - notch[2] >= min_wall - 1e-6, "bridge between the J2 notch and the USB-C opening");
assert(notch[1] - notch[0] >= n_wires * j2_wire + 1, "J2 notch too narrow for the wires");
assert(m_x[0] - xl >= min_wall - 1e-6 && m_y[0] - yl >= min_wall - 1e-6 && yh - m_y[1] >= min_wall - 1e-6,
       "mains chamber walls");
assert(lv_y[0] - yl >= min_wall - 1e-6 && yh - lv_y[1] >= min_wall - 1e-6 && xr - lv_x[1] >= min_wall - 1e-6,
       "low-voltage chamber walls");
assert(z_ceil >= usb_top_open + 0.3, "roof over the USB-C opening");
assert(tape_z + tape_w >= max(9.0, notch[2]) + 0.2, "the tape must cover the side windows and the notch");
assert(tape_z <= -board_t - pocket_h - 1, "the tape must cover the top of the L/N grooves");

module box(x0, x1, y0, y1, z0, z1) {
    translate([x0, y0, z0]) cube([x1 - x0, y1 - y0, z1 - z0]);
}

// ---------------------------------------------------------------- cap
module cap_raw() {
    difference() {
        union() {
            difference() {
                box(xl, xr, yl, yh, 0, z_top);

                box(m_x[0], m_x[1], m_y[0], m_y[1], -1, z_ceil);
                box(lv_x[0], lv_x[1], lv_y[0], lv_y[1], -1, z_ceil);

                // side windows: parts too close to the edge for a min_wall wall; the tape covers them
                box(-17.1, -8.6, yl - 1, -10.9, -1, 5.0);       // RV1 (mains)
                box(0.6, 12.6, yl - 1, -9.9, -1, 0.7);          // D1
                box(16.0, xr + 1, -7.6, -0.2, -1, 2.8);         // socket feet
                box(15.3, xr + 1, -11.0, 7.3, -1, 4.2);         // C2, R11 and PS1's DC pins
                box(-3.0, 2.7, 8.3, yh + 1, -1, 9.0);           // J2's tab and housing
                box(-3.0, 2.7, 8.3, 9.1, -1, xiao_z - 0.2);     // pin 7's wire leaving the housing
                box(2.4, 15.0, 8.3, 10.0, -1, 1.5);            // input parts and socket pads by J2's side

                // USB-C: centred on the XIAO's receptacle, wide enough for the cable's end
                box(17, xr + 1, usb_y - usb_plug[0] / 2, usb_y + usb_plug[0] / 2,
                    usb_low, usb_top_open);

                // J2's wires: open notch in the end wall, under the USB-C opening
                box(lv_x[1] - 0.1, xr + 1, notch[0], notch[1], -1, notch[2]);
            }
            // tongue through the slot, down to PS1's case
            box(-6.65, -5.85, slot[2] + 0.3, slot[3] - 0.3, -board_t + 0.1, 0.1);
            // stop over the USB-C shell: the XIAO's top is otherwise a shield 2.0 tall and small parts
            box(11.5, 15.5, usb_y - 2.5, usb_y + 2.5, usb_top + xiao_t_max - 1 + 0.2, z_ceil + 0.1);
        }
    }
}

// ---------------------------------------------------------------- tray
module tray_raw() {
    difference() {
        box(xl, xr, yl, yh, z_floor, -board_t);
        // PS1: open at its two flush sides
        box(ps1_x0 - 0.15, xr + 1, yl - 1, ps1_y1 + 0.2, z_floor + floor_t, -board_t + 1);
        for (p = [wire_l, wire_n]) {
            // groove down the -x end face, open at the floor
            box(xl - 1, groove_x, p[1] - groove_w / 2, p[1] + groove_w / 2, z_floor - 1, -board_t + 1);
            // under the board: the wire steps out from its hole to the groove (or a solder tail)
            box(xl - 1, ps1_x0, p[1] - groove_w / 2, p[1] + groove_w / 2, -board_t - pocket_h, -board_t + 1);
        }
    }
}

// ---------------------------------------------------------------- outside marks
// x right, y up as seen from above, after the mirror
module logo(r) {
    difference() { circle(r); circle(r * 0.86); }
    difference() {
        circle(r);
        circle(r * 0.62);
        polygon(concat([[0, 0]], [for (a = [-30 : 15 : 135]) 3 * r * [cos(a), sin(a)]]));
    }
    circle(r * 0.34);
}

module cap_finished() {
    difference() {
        mirror([0, 1, 0]) cap_raw();
        if (marks) translate([0, 0, z_top - 0.4]) linear_extrude(1) {
            translate([12.6, 0.83]) logo(5);
            translate([1, -3.6]) text("D0-D5 G", size = 2.2, halign = "center", valign = "center");
            translate([-12.5, 0]) text("MAINS", size = 2.4, halign = "center", valign = "center");
        }
        if (marks) translate([xr - 0.3, -usb_y, (usb_top_open + z_top) / 2]) rotate([90, 0, 90]) linear_extrude(1)
            text("MAINS OFF", size = 2.0, halign = "center", valign = "center");
    }
}

module tray_finished() {
    // L and N beside their grooves, on the floor's outside
    difference() {
        mirror([0, 1, 0]) tray_raw();
        if (marks) translate([0, 0, z_floor - 0.6]) linear_extrude(1)
            for (w = [[wire_l, "L"], [wire_n, "N"]])
                translate([w[0][0] + 3.6, -w[0][1]]) mirror([1, 0, 0])
                    text(w[1], size = 2.2, halign = "center", valign = "center");
    }
}

// ---------------------------------------------------------------- views
module tape_band() {
    color("#c8822a", 0.45) mirror([0, 1, 0]) difference() {
        box(xl - tape, xr + tape + j2_wire, yl - tape, yh + tape, tape_z, tape_z + tape_w);
        box(xl, xr + j2_wire, yl, yh, tape_z - 1, tape_z + tape_w + 1);
    }
}

module show(lift_cap = 0, lift_tray = 0) {
    translate([0, 0, lift_cap]) color("#d8d8d2") cap_finished();
    translate([0, 0, lift_tray]) color("#9a9a92") tray_finished();
}

if (part == "cap") {
    color("#d8d8d2") cap_finished();
} else if (part == "tray") {
    color("#9a9a92") tray_finished();
} else if (part == "assembly") {
    show();
    board_model();
    mains_wires();
    j2_wires();
    tape_band();
} else if (part == "open") {
    show(30, -22);
    board_model();
} else if (part == "section") {
    // the case cut, the board and wires whole
    difference() {
        show();
        translate([-30, section_y, -30]) cube([60, 30, 70]);
    }
    board_model();
    mains_wires();
    j2_wires();
} else if (part == "print") {
    translate([0, 16, z_top]) rotate([180, 0, 0]) cap_finished();
    translate([0, 44, -z_floor]) tray_finished();
}
