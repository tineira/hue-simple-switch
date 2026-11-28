// hue-simple-switch mains board v2, assembled, for OpenSCAD 2021+.
// Open this file alone to see the board, or `use <board.scad>` and call board_model().
// board/*.stl comes from KiCad (export_board.py). The XIAO, its headers and the wires are
// drawn here. Colours are for pictures. The wire runs follow the installed routing
// (TIN-1254) at assumed sizes: L and N 2.8, J2's wires 1.3.
//
// XIAO: sizes and positions from Seeed's 3D model (GrabCAD, 2024), which is not in this
// repo: board 1.25 thick, shield 2.0 and USB-C 3.21 above it. build.py assumes a 1.0 board.
// No real XIAO has been measured.
//
// Frame: x right, y up seen from the top, origin at the box centre, z = 0 on the board's top.

xiao_t = 1.25;

/* [Stack, from build.py] */
socket_h = 8.9;
header_h = 2.5;
header_post = 6.0;
header_tail = 2.0;
xiao_z = socket_h + header_h;
usb_h = 3.21;
x_c = [6.58, 0.83];     // XIAO centre, y up
pitch = 2.54;

c_pcb_xiao = "#16181a";
c_metal = "#c9ccd0";
c_gold = "#d4a93a";
c_plastic = "#1c1c1e";
c_nylon = "#e9e2cf";

$fn = 24;

module stl(name) { import(str("board/", name, ".stl"), convexity = 8); }

// x and y about the pin grid's centre, y down as in Seeed's model; negated when drawn
module xiao(t = xiao_t) {
    module part(x, y, w, h, z, c) {
        color(c) translate([x - w / 2, -y - h / 2, t]) cube([w, h, z]);
    }
    translate([x_c[0], x_c[1], xiao_z]) {
        color(c_pcb_xiao) difference() {
            translate([-10.41, -8.89, 0]) cube([20.95, 17.78, t]);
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
        part(-1.475, 0, 10.6, 12.6, 2.0, c_metal);          // shield
        part(-9.27, 3.21, 2.0, 5.2, 0.6, "#3a3530");        // ceramic antenna
        part(-8.93, -4.21, 2.6, 2.6, 1.3, c_gold);          // antenna connector
        part(9.635, 6.38, 1.66, 3.0, 0.53, c_metal);        // buttons
        part(9.635, -6.38, 1.66, 3.0, 0.53, c_metal);
        part(6.13, -5.87, 1.0, 0.5, 0.4, "#c8d8e0");        // LEDs
        part(6.13, 5.81, 1.0, 0.5, 0.4, "#c8d8e0");
        // USB-C, mouth toward +x
        color(c_metal) translate([4.755, 0, t + usb_h / 2]) rotate([90, 0, 90]) difference() {
            hull() for (s = [-1, 1])
                translate([s * (4.47 - usb_h / 2), 0, 0]) cylinder(d = usb_h, h = 7.29, $fn = 48);
            translate([0, 0, 0.8]) hull() for (s = [-1, 1])
                translate([s * (4.47 - usb_h / 2), 0, 0]) cylinder(d = usb_h - 0.6, h = 7, $fn = 48);
        }
        color("#2a2a2c") translate([6.3, -3.3, t + usb_h / 2 - 0.35]) cube([5.5, 6.6, 0.7]);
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

// tray floor's outside, from enclosure.scad (board 1.6, PS1 15, floor 1.2)
z_back = -17.8;         // keep in step with enclosure.scad (check.py renders both)

// L and N: soldered on top, out of the board's underside, a short step outward into the
// groove in the tray's -x end face, then down past the floor into the wall box
module mains_wires(below = 12) {
    d = 2.8;
    gx = -18.9 + d / 2;     // in the groove, flush with the outline
    for (w = [[-8, "#6b3a1e"], [-3, "#2b5fa8"]]) {
        y = w[0];
        color(c_metal) translate([-16.6, y, -1.6]) cylinder(d = 1.2, h = 2.6);  // conductor, joint on top
        wire([[-16.6, y, -3.0], [-16.6, y, -3.2], [gx, y, -5.8], [gx, y, z_back],
              [gx, y, z_back - below]], d, w[1]);
    }
}

// J2's wires: up out of the mated housing, one flat row under the XIAO toward +x, down over
// C2 and R11, out of the cap's notch under the USB-C, folded flat down the +x end face under
// the tape, then along PS1's side (the tray's floor) toward the modules
module j2_wires(along = 14) {
    d = 1.3;
    pitch = 1.45;
    cols = ["#d8d8d8", "#d0a020", "#c83030", "#3070c0", "#30a050", "#8050b0", "#202020"];
    xo = 19.0 + d / 2 + 0.05;
    zb = z_back - d / 2 - 0.05;
    for (i = [0 : 6]) {
        yp = 3.9 - 2 * i;                       // pin
        yr = x_c[1] + pitch * (3 - i);          // row, centred under the USB-C
        wire([[-0.15, yp, 8.8], [0.6, yp, 9.95], [3.5, yr, 9.95], [14.8, yr, 9.95],
              [16.6, yr, 5.4], [19.0, yr, 5.4], [xo, yr, 4.4], [xo, yr, zb],
              [xo - along, yr, zb]], d, cols[i]);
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
