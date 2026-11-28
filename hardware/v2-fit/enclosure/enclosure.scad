// hue-simple-switch mains board v2: printable enclosure (OpenSCAD 2021+).
// Outside 39 x 24.5 x 40 mm, with the tape. Untested: no board has been fitted yet.
//
// The board leaves 0.55 and 0.425 mm per side, too little for a printed wall, so
// nothing wraps its edge. Three printed parts, then polyimide tape:
//   tray - under the board: holds PS1. PS1 is flush with the board on two sides, so
//          its own case is the side of the tray there.
//   cap  - over the board: the wall through the board's slot and the stop over the XIAO's USB-C.
//          L and N leave through the roof with an S bend through a shelf that takes the
//          pull. J2's housing, wires on, passes through the larger opening. USB-C is open
//          at the end: use it only with the mains disconnected.
//   plug - closes that opening around J2's wires and clamps them.
// The tape runs around the tray, the board's edge and the cap, and holds them
// together. To open the box, cut it.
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
// the cap's shelf is an 11 mm bridge. The lips beside RV1 and D1 are 0.4 to 0.5 thick:
// use a 0.4 nozzle and check the slicer keeps them. Plug with its top down.

part = "assembly";      // "cap", "tray", "plug", "assembly", "open", "section", "print"
section_y = 0.83;       // "section": the cut, y up as in board.scad; 0.83 is the XIAO's centre

/* [Outside] */
tape   = 0.2;           // tape stack per side: 3 turns of about 0.06
out_x  = 39;
out_y  = 24.5;
out_z  = 40;

/* [Wires] */
mains_hole = 3.2;       // 0.75 mm2 wire, about 2.8 outside (assumed)
j2_wire    = 1.3;       // J2 tails: JST takes 0.8 to 1.5 outside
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
xiao_top = 12.4;
usb_top  = 15.7;
usb_y    = -0.83;
usb_z    = 14.05;
xiao_t_max = 1.6;       // usb_top and usb_z hold for build.py's 1.0; Seeed's 3D model gives 1.25

$fn = 48;

use <board.scad>

// derived: the plastic stops short of the outside by the tape
cx = (board[0] + board[2]) / 2;
cy = (board[1] + board[3]) / 2;
xl = cx - out_x / 2 + tape;
xr = cx + out_x / 2 - tape;
yl = cy - out_y / 2 + tape;
yh = cy + out_y / 2 - tape;
z_floor = -board_t - ps1_h - floor_t;
z_top   = z_floor + out_z;
z_ceil  = z_top - roof_t;

// mains chamber, slot wall, low-voltage chamber
m_x = [-18.1, -7.0];
m_y = [-11.0, 10.95];
w_x = [-7.0, -5.5];
lv_x = [-5.5, 17.35];
lv_y = [-10.1, 8.35];
shelf_z = [10.0, 12.0];
shelf_x = -12.4;        // the wire shifts this far from its hole in the board
usb_top_open = usb_z + xiao_t_max - 1 + usb_plug[1] / 2;

// J2's wires rise beside the XIAO and out of the roof. PHR-7 housing: 15.8 x 4.5 x 6.35
duct = [-5.5, 11.7, 8.3, 10.9];     // x0, x1, y0, y1: the strip past the XIAO's edge
j2_hole = [-5.0, 11.4, 5.5, 10.6];  // x0, x1, y0, y1
plug_fit = 0.15;
n_wires = 7;

module box(x0, x1, y0, y1, z0, z1) {
    translate([x0, y0, z0]) cube([x1 - x0, y1 - y0, z1 - z0]);
}

module j2_outline(grow = 0) {
    r = 1;
    translate([j2_hole[0] + r - grow, j2_hole[2] + r - grow]) offset(r)
        square([j2_hole[1] - j2_hole[0] - 2 * r + 2 * grow, j2_hole[3] - j2_hole[2] - 2 * r + 2 * grow]);
}

// ---------------------------------------------------------------- cap
module cap_raw() {
    difference() {
        union() {
            difference() {
                box(xl, xr, yl, yh, 0, z_top);

                box(m_x[0], m_x[1], m_y[0], m_y[1], -1, z_ceil);
                box(lv_x[0], lv_x[1], lv_y[0], lv_y[1], -1, z_ceil);

                // lips around RV1, D1 and the socket feet, as thick as the tape leaves room for
                box(-17.1, -8.6, -11.65, -10.9, -1, 5.0);
                box(0.6, 12.6, -11.6, -9.9, -1, 0.7);
                box(16.0, 18.85, -7.6, -0.2, -1, 2.8);

                // USB-C: centred on the XIAO's receptacle, wide enough for the cable's end
                box(17, xr + 1, usb_y - usb_plug[0] / 2, usb_y + usb_plug[0] / 2,
                    usb_z - usb_plug[1] / 2, usb_top_open);

                // C2, R11 and PS1's DC pins
                box(15.3, 18.55, -11.0, 7.3, -1, 4.2);
                box(9.4, 10.2, 8.3, 9.0, -1, 1.0);

                // J2's housing, then the way up to the roof
                box(-3.0, 2.7, 8.3, 11.35, -1, 9.0);
                box(duct[0], duct[1], duct[2], duct[3], -1, z_ceil);
            }
            // tongue through the slot, down to PS1's case
            box(-6.65, -5.85, slot[2] + 0.3, slot[3] - 0.3, -board_t + 0.1, 0.1);
            // shelf: pulls on L and N end here
            box(m_x[0] - 0.1, m_x[1] + 0.1, m_y[0] - 0.1, m_y[1] + 0.1, shelf_z[0], shelf_z[1]);
            // stop over the USB-C shell: the XIAO's top is otherwise a shield 2.0 tall and small parts
            box(11.5, 15.5, usb_y - 2.5, usb_y + 2.5, usb_top + xiao_t_max - 1 + 0.2, z_ceil + 0.1);
        }
        for (p = [wire_l, wire_n]) {
            translate([p[0], p[1], z_ceil - 0.1]) cylinder(d = mains_hole, h = roof_t + 1);
            translate([shelf_x, p[1], shelf_z[0] - 0.1]) cylinder(d = mains_hole, h = 2.2);
        }
        translate([0, 0, z_ceil - 0.1]) linear_extrude(roof_t + 1) j2_outline();
    }
}

// ---------------------------------------------------------------- tray
module tray_raw() {
    difference() {
        box(xl, xr, yl, yh, z_floor, -board_t);
        // PS1: open at its two flush sides
        box(ps1_x0 - 0.15, xr + 1, yl - 1, ps1_y1 + 0.2, z_floor + floor_t, -board_t + 1);
        // solder tails of L and N
        for (p = [wire_l, wire_n])
            translate([p[0], p[1], -board_t - 3]) cylinder(d = 4.4, h = 4);
    }
}

// ---------------------------------------------------------------- plug
module plug_raw() {
    pitch = 1.65;
    translate([0, 0, z_ceil]) difference() {
        linear_extrude(roof_t) j2_outline(-plug_fit);
        // the wires sit in these, against the opening's edge
        for (i = [0 : n_wires - 1])
            translate([(j2_hole[0] + j2_hole[1]) / 2 + pitch * (i - (n_wires - 1) / 2),
                       j2_hole[3] - plug_fit, -1]) cylinder(d = j2_wire + 0.1, h = roof_t + 2);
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
        translate([0, 0, z_top - 0.4]) linear_extrude(1) {
            translate([wire_l[0] + 3.0, -wire_l[1]]) text("L", size = 2.6, halign = "center", valign = "center");
            translate([wire_n[0] + 3.0, -wire_n[1]]) text("N", size = 2.6, halign = "center", valign = "center");
            translate([12.6, 0.83]) logo(5);
            translate([1, -3.6]) text("D0-D5 G", size = 2.2, halign = "center", valign = "center");
        }
        translate([xr - 0.3, -usb_y, (usb_top_open + z_top) / 2]) rotate([90, 0, 90]) linear_extrude(1)
            text("MAINS OFF", size = 2.2, halign = "center", valign = "center");
    }
}

// ---------------------------------------------------------------- views
module tape_band() {
    color("#c8822a", 0.45) mirror([0, 1, 0]) difference() {
        box(xl - tape, xr + tape, yl - tape, yh + tape, -9, 7);
        box(xl, xr, yl, yh, -10, 8);
    }
}

module show(lift_cap = 0, lift_tray = 0) {
    translate([0, 0, lift_cap]) color("#d8d8d2") cap_finished();
    translate([0, 0, lift_cap]) color("#b8b8b0") mirror([0, 1, 0]) plug_raw();
    translate([0, 0, lift_tray]) color("#9a9a92") mirror([0, 1, 0]) tray_raw();
}

if (part == "cap") {
    cap_finished();
} else if (part == "tray") {
    mirror([0, 1, 0]) tray_raw();
} else if (part == "plug") {
    mirror([0, 1, 0]) plug_raw();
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
    mains_wires(8);
    j2_wires(8);
} else if (part == "print") {
    translate([0, 16, z_top]) rotate([180, 0, 0]) cap_finished();
    translate([0, 44, -z_floor]) mirror([0, 1, 0]) tray_raw();
    translate([0, 75, z_top]) rotate([180, 0, 0]) mirror([0, 1, 0]) plug_raw();
}
