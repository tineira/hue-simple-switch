// hue-simple-switch mains board v2, assembled, for OpenSCAD 2021+.
// Open this file alone to see the board, or `use <board.scad>` and call board_model().
// board/*.stl comes from KiCad (export_board.py). The XIAO, its headers and the wires are
// drawn here. Colours and the wire runs are for pictures, not measurements.
//
// XIAO: outline and heights from build.py; part positions from Seeed's XIAO ESP32-C6 v1.0
// KiCad project. Its board thickness is not known: that project only holds KiCad's default
// 1.6, build.py assumes 1.0. Measure one and set xiao_t.
//
// Frame: x right, y up seen from the top, origin at the box centre, z = 0 on the board's top.

xiao_t = 1.0;

/* [Stack, from build.py] */
socket_h = 8.9;
header_h = 2.5;
header_post = 6.0;
header_tail = 2.0;
xiao_z = socket_h + header_h;
usb_h = 3.3;
x_c = [6.58, 0.83];     // XIAO centre, y up
pitch = 2.54;

c_pcb_xiao = "#16181a";
c_metal = "#c9ccd0";
c_gold = "#d4a93a";
c_plastic = "#1c1c1e";
c_nylon = "#e9e2cf";

$fn = 24;

module stl(name) { import(str("board/", name, ".stl"), convexity = 8); }

// y up here: the part positions from Seeed's project, y down, are negated
module xiao(t = xiao_t) {
    module part(x, y, w, h, z, c) {
        color(c) translate([x - w / 2, -y - h / 2, t]) cube([w, h, z]);
    }
    translate([x_c[0], x_c[1], xiao_z]) {
        color(c_pcb_xiao) difference() {
            translate([-10.52, -8.89, 0]) cube([21.04, 17.78, t]);
            for (i = [0 : 6], s = [-1, 1])
                translate([pitch * (i - 3), s * 8.89, -1]) cylinder(d = 1.5, h = t + 2);
        }
        // half holes
        color(c_gold) for (i = [0 : 6], s = [-1, 1])
            translate([pitch * (i - 3), s * 8.89, 0]) difference() {
                cylinder(d = 1.5, h = t);
                translate([0, 0, -1]) cylinder(d = 1.0, h = t + 2);
                translate([-2, s > 0 ? 0 : -2, -1]) cube([4, 2, t + 2]);
            }
        part(-1.56, 2.93, 5, 5, 0.85, "#2a2a2c");           // ESP32-C6
        part(-9.26, 3.12, 2.0, 5.2, 1.1, "#3a3530");        // ceramic antenna
        part(-9.01, -4.3, 2.6, 2.6, 1.0, c_metal);          // antenna connector
        part(9.46, 6.58, 2.6, 1.6, 0.53, c_metal);          // buttons
        part(9.46, -6.58, 2.6, 1.6, 0.53, c_metal);
        part(-1.93, -5.1, 1.6, 0.8, 0.8, "#3b3b3e");        // inductor
        part(6.13, -5.87, 1.0, 0.5, 0.4, "#c8d8e0");        // LEDs
        part(6.13, 5.81, 1.0, 0.5, 0.4, "#c8d8e0");
        // USB-C, mouth toward +x
        color(c_metal) translate([4.47, 0, t + usb_h / 2]) rotate([90, 0, 90]) difference() {
            hull() for (s = [-1, 1])
                translate([s * (4.47 - usb_h / 2), 0, 0]) cylinder(d = usb_h, h = 7.35, $fn = 48);
            translate([0, 0, 0.8]) hull() for (s = [-1, 1])
                translate([s * (4.47 - usb_h / 2), 0, 0]) cylinder(d = usb_h - 0.6, h = 7, $fn = 48);
        }
        color("#2a2a2c") translate([6, -3.3, t + usb_h / 2 - 0.35]) cube([5.5, 6.6, 0.7]);
    }
}

// the header on the used pins: D0-D5 and 5V, GND
module headers() {
    module pin(x, y) {
        translate([x_c[0] + x, x_c[1] + y, 0]) {
            color(c_plastic) translate([-1.25, -1.25, socket_h]) cube([2.5, 2.5, header_h]);
            color(c_gold) translate([-0.32, -0.32, socket_h - header_post]) cube([0.64, 0.64, header_post + header_h + header_tail]);
        }
    }
    for (k = [0 : 5]) pin(7.62 - pitch * k, 7.62);
    for (x = [7.62, 5.08]) pin(x, -7.62);
}

// ball-to-ball run of a wire through the points
module wire(points, d, c) {
    color(c) for (i = [0 : len(points) - 2]) hull() {
        translate(points[i]) sphere(d = d);
        translate(points[i + 1]) sphere(d = d);
    }
}

// L and N: tail under the board, S bend through the cap's shelf, out of the roof
module mains_wires(above = 20, shelf_x = -12.4) {
    d = 2.8;
    for (w = [[-8, "#6b3a1e"], [-3, "#2b5fa8"]]) {
        y = w[0];
        wire([[-16.6, y, -1.2], [-16.6, y, 7], [shelf_x, y, 9], [shelf_x, y, 13],
              [-16.6, y, 18], [-16.6, y, 20.6 + 1.6 + above]], d, w[1]);
    }
}

// J2's wires: out of the mated housing, under the XIAO to the strip past its edge, out of the plug
module j2_wires(above = 20) {
    d = 1.3;
    cols = ["#d8d8d8", "#d0a020", "#c83030", "#3070c0", "#30a050", "#8050b0", "#202020"];
    for (i = [0 : 6]) {
        x = 3.2 + 1.65 * (i - 3);
        wire([[-0.15, 3.9 - 2 * i, 8.8], [-0.15 + 0.4 * (i - 3), 3.9 - 2 * i, 9.9], [x, -7.6, 9.9],
              [x, -10.3, 12], [x, -10.3, 20.6 + 1.6 + above]], d, cols[i]);
    }
}

module board_parts() {
    color("#0f5c38") stl("pcb");
    color(c_gold) stl("pads");
    color("#f2f2ee") stl("silk");
    color("#8a7a68") stl("passives");
    color("#24242a") stl("diode");
    color("#d9c9a0") stl("fuse");
    color("#1d3f7a") stl("varistor");
    color(c_nylon) stl("j2");
    color(c_plastic) stl("socket");
    color("#222226") stl("ps1");
}

module board_model(t = xiao_t, xiao_in = true) {
    board_parts();
    if (xiao_in) { xiao(t); headers(); }
}

board_model();
