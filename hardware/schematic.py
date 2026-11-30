"""The mains board's schematic, and the check that it matches the board.

Run with KiCad 10's Python, from anywhere:
    "%LOCALAPPDATA%/Programs/KiCad/10.0/bin/python.exe" hardware/schematic.py

The board is laid out by build.py straight from its own part list. This file states the same
circuit a second time, as a schematic, and then proves the two agree: KiCad exports the
schematic's netlist, and every part (reference, value, footprint) and every pad's net is
compared with the .kicad_pcb. A mismatch stops the script, and build.py runs it last.

Writes hue-simple-switch-mains.kicad_sch and hue-simple-switch-mains-schematic.pdf. The
symbols are KiCad's stock ones, copied into the file, except the XIAO socket, drawn here.
Every pin gets a short wire and a net label: no wires cross, and a net is its label.
"""
import os
import re
import subprocess
import sys
import tempfile
import uuid

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
NAME = "hue-simple-switch-mains"
SCH = os.path.join(HERE, NAME + ".kicad_sch")
PDF = os.path.join(HERE, NAME + "-schematic.pdf")
PCB = os.path.join(HERE, NAME + ".kicad_pcb")
BIN = os.path.dirname(sys.executable)
CLI = os.path.join(BIN, "kicad-cli.exe" if os.name == "nt" else "kicad-cli")
SYMBOLS = os.path.join(os.path.dirname(BIN), "share", "kicad", "symbols")
FPLIB = "hue-simple-switch-mains"
NS = uuid.UUID("6b1f0c52-3c55-4b8e-9d0a-5a1e2c3d4f60")   # fixed, so the file is the same every run

# Footprints on the board with no pads: mechanical only, not in the schematic.
PADLESS = {"XM1", "BOX1"}

# ---------------------------------------------------------------- the circuit
# (ref, lib_id, value, footprint, {pin: net}, (x, y) in mm on the sheet)
PARTS = [
    # mains: L and N wires, fuse, varistor, the isolated module
    ("WL", "Connector_Generic:Conn_01x01", "L wire", "Wire_0.75mm2", {"1": "AC_L_IN"}, (38.1, 50.8)),
    ("WN", "Connector_Generic:Conn_01x01", "N wire", "Wire_0.75mm2", {"1": "AC_N"}, (38.1, 71.12)),
    ("F1", "Device:Fuse", "T500mA 600V", "Fuse_Littelfuse_461", {"1": "AC_L_IN", "2": "AC_L"}, (63.5, 55.88)),
    ("RV1", "Device:Varistor", "275VAC", "RV_TDK_SIOV_CU3225", {"1": "AC_L", "2": "AC_N"}, (83.82, 60.96)),
    ("PS1", "Converter_ACDC:HLK-PM01", "HLK-PM01", "HiLink_HLK-PM01_lifted",
     {"1": "AC_L", "2": "AC_N", "3": "GND", "4": "+5V_PSU"}, (116.84, 60.96)),
    # 5 V: module output, diode toward the XIAO's 5V pin, bulk capacitors
    ("C1", "Device:C", "22uF 25V", "C_0805_2012Metric", {"1": "+5V_PSU", "2": "GND"}, (147.32, 60.96)),
    ("D1", "Device:D_Schottky", "SS34", "D_SMA", {"1": "+5V", "2": "+5V_PSU"}, (167.64, 60.96)),
    ("C2", "Device:C", "22uF 25V", "C_0805_2012Metric", {"1": "+5V", "2": "GND"}, (187.96, 60.96)),
    # the XIAO's socket
    ("U1", FPLIB + ":XIAO_socket_6+2", "XIAO ESP32-C6 socket", "XIAO_socket_6+2",
     {"D%d" % i: "D%d" % i for i in range(6)} | {"5V": "+5V", "GND": "GND"}, (238.76, 60.96)),
    # switch inputs: J2 pins 1-6 and GND, then 10 nF to GND and 1 k in series, per input
    ("J2", "Connector_Generic_MountingPin:Conn_01x07_MountingPin", "D0-D5 GND",
     "JST_PH_B7B-PH-SM4-TB_1x07-1MP_P2.00mm_Vertical",
     {str(i + 1): "IN_D%d" % i for i in range(6)} | {"7": "GND"}, (38.1, 139.7)),
]
for i in range(6):
    x = 76.2 + 22.86 * i
    PARTS.append(("C%d" % (11 + i), "Device:C", "10nF", "C_0603_1608Metric",
                  {"1": "IN_D%d" % i, "2": "GND"}, (x, 129.54)))
    PARTS.append(("R%d" % (11 + i), "Device:R", "1k", "R_0603_1608Metric",
                  {"1": "IN_D%d" % i, "2": "D%d" % i}, (x + 10.16, 152.4)))

# Symbols drawn turned by 180 degrees: D1 with its cathode toward the XIAO, as current flows
ROTATE = {"D1": 180}

# PWR_FLAG on nets that only power inputs and passives reach (tells ERC they are driven)
FLAGS = [("AC_L", (63.5, 81.28)), ("AC_N", (83.82, 81.28))]
NO_CONNECT = [("J2", "MP")]
# Pads that may repeat on one footprint: J2's two mounting tabs share the number MP
REPEATED_PADS = {("J2", "MP")}

# Pin meanings the circuit relies on. A stock library that renumbered these would still match
# the board pad for pad, so the names are checked too.
PIN_NAMES = {("PS1", "1"): "AC/L", ("PS1", "2"): "AC/N", ("PS1", "3"): "-Vout", ("PS1", "4"): "+Vout",
             ("D1", "1"): "K", ("D1", "2"): "A"}

NOTES = [
    ((20.32, 33.02), "Mains side. L and N are wires soldered through holes (WL, WN).\n"
                     "PS1 is the only link to the low-voltage side; a routed slot separates them."),
    ((142.24, 33.02), "5 V. D1 stops a USB cable on the XIAO from feeding PS1.\n"
                      "Never connect USB while L and N are on mains."),
    ((223.52, 33.02), "The XIAO ESP32-C6 plugs into U1.\nIts own pull-ups (INPUT_PULLUP) hold D0-D5 high."),
    ((20.32, 111.76), "Switch inputs. A closed switch pulls its pin to GND through J2.\n"
                      "Each input: 10 nF to GND at the connector, then 1 k in series to the XIAO."),
    ((20.32, 190.5), "XM1 (the XIAO model) and BOX1 (the box outline) are mechanical footprints "
                     "with no pads, so they are not in this schematic.\n"
                     "Generated by hardware/schematic.py and checked against the .kicad_pcb, part by part and pad by pad."),
]

# ---------------------------------------------------------------- s-expressions
TOKEN = re.compile(r'\s*(?:(\()|(\))|"((?:[^"\\]|\\.)*)"|([^\s()"]+))')


class Q(str):
    """A string that was quoted in the source, so it is written back quoted."""


def parse(text):
    stack, out, pos = [], [], 0
    while True:
        m = TOKEN.match(text, pos)
        if not m or m.end() == pos:
            break
        pos = m.end()
        if m.group(1):
            stack.append(out)
            out = []
        elif m.group(2):
            done, out = out, stack.pop()
            out.append(done)
        elif m.group(3) is not None:
            out.append(Q(re.sub(r"\\(.)", lambda e: "\n" if e.group(1) == "n" else e.group(1), m.group(3))))
        else:
            out.append(m.group(4))
    return out


def dump(node, indent=0):
    """Atoms up to the first list on the opening line, everything after it one per line."""
    if not isinstance(node, list):
        if isinstance(node, Q):
            return '"' + node.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'
        return str(node)
    if not any(isinstance(c, list) for c in node):
        return "(" + " ".join(dump(c) for c in node) + ")"
    k = next(i for i, c in enumerate(node) if isinstance(c, list))
    pad = "\t" * (indent + 1)
    lines = ["(" + " ".join(dump(c) for c in node[:k])]
    lines += [pad + dump(c, indent + 1) for c in node[k:]]
    return "\n".join(lines) + "\n" + "\t" * indent + ")"


def find(node, key):
    return [c for c in node if isinstance(c, list) and c and c[0] == key]


def one(node, key):
    found = find(node, key)
    return found[0] if found else None


# ---------------------------------------------------------------- symbols
def library(lib):
    path = os.path.join(SYMBOLS, lib + ".kicad_sym")
    with open(path, encoding="utf8") as f:
        root = parse(f.read())[0]
    return {s[1]: s for s in find(root, "symbol")}


def lib_symbol(lib_id):
    """The symbol as a schematic embeds it: named lib:name, with any `extends` resolved."""
    lib, name = lib_id.split(":")
    syms = library(lib)
    sym = syms[name]
    parent = one(sym, "extends")
    if parent:
        base = [c for c in syms[parent[1]]]
        props = {p[1]: p for p in find(sym, "property")}
        merged = []
        for c in base:
            if isinstance(c, list) and c and c[0] == "property" and c[1] in props:
                merged.append(props.pop(c[1]))
            elif isinstance(c, list) and c and c[0] == "symbol":
                merged.append([c[0], Q(c[1].replace(parent[1] + "_", name + "_", 1))] + c[2:])
            else:
                merged.append(c)
        sym = merged + list(props.values())
    out = ["symbol", Q(lib_id)] + [c for c in sym[2:] if not (isinstance(c, list) and c and c[0] == "extends")]
    return out


def socket_symbol():
    pins = ["D%d" % i for i in range(6)] + ["5V", "GND"]
    body = [["rectangle", ["start", "-5.08", "10.16"], ["end", "5.08", "-12.7"],
             ["stroke", ["width", "0.254"], ["type", "default"]], ["fill", ["type", "background"]]]]
    pin_items = []
    for k, n in enumerate(pins):
        y = 7.62 - 2.54 * k
        pin_items.append(["pin", "passive", "line", ["at", "-7.62", "%.2f" % y, "0"], ["length", "2.54"],
                          ["name", Q(n), ["effects", ["font", ["size", "1.27", "1.27"]]]],
                          ["number", Q(n), ["effects", ["font", ["size", "1.27", "1.27"]]]]])
    return ["symbol", Q(FPLIB + ":XIAO_socket_6+2"), ["pin_numbers", ["hide", "yes"]], ["exclude_from_sim", "no"], ["in_bom", "yes"], ["on_board", "yes"],
            prop("Reference", "U", 0, 11.43), prop("Value", "XIAO_socket_6+2", 0, -15.24),
            prop("Footprint", "", 0, 0, True), prop("Datasheet", "", 0, 0, True),
            prop("Description", "Socket for a Seeed XIAO: 6 pins at D0-D5, 2 at 5V and GND", 0, 0, True),
            ["symbol", Q("XIAO_socket_6+2_0_1")] + body,
            ["symbol", Q("XIAO_socket_6+2_1_1")] + pin_items]


def pins_of(sym, rot=0):
    """{number: (x, y, angle, name)} in symbol coordinates (y up), unit 1 and common units,
    turned by `rot` degrees (0 or 180)."""
    out = {}
    for unit in find(sym, "symbol"):
        if not re.search(r"_(0|1)_\d+$", unit[1]):
            continue
        for p in find(unit, "pin"):
            at = one(p, "at")
            x, y, a = float(at[1]), float(at[2]), float(at[3]) if len(at) > 3 else 0.0
            if rot == 180:
                x, y, a = -x, -y, (a + 180) % 360
            elif rot:
                raise SystemExit("only 0 and 180 degree turns are supported")
            out[one(p, "number")[1]] = (x, y, a, one(p, "name")[1])
    return out


# ---------------------------------------------------------------- the sheet
def uid(*parts):
    return Q(str(uuid.uuid5(NS, "/".join(parts))))


def mm(v):
    return "%.2f" % v


def effects(justify=None):
    e = ["effects", ["font", ["size", "1.27", "1.27"]]]
    if justify:
        e.append(["justify"] + justify)
    return e


def prop(key, value, x, y, hide=False, justify=None):
    """A property; in KiCad 10 `hide` sits beside `at`, not inside `effects`."""
    return ["property", Q(key), Q(value), ["at", mm(x), mm(y), "0"]] + \
        ([["hide", "yes"]] if hide else []) + [effects(justify)]


def stub(sx, sy, px, py, pa, net, key, items):
    """A 2.54 mm wire out of the pin and a label with the net's name at its end."""
    x, y = sx + px, sy - py
    rad = {0: (1, 0), 90: (0, 1), 180: (-1, 0), 270: (0, -1)}[int(pa) % 360]
    dx, dy = -rad[0], rad[1]          # the pin points into the body; the wire leaves the other way
    ex, ey = x + 2.54 * dx, y + 2.54 * dy
    items.append(["wire", ["pts", ["xy", mm(x), mm(y)], ["xy", mm(ex), mm(ey)]],
                  ["stroke", ["width", "0"], ["type", "default"]], ["uuid", uid("w", key)]])
    angle, just = {(1, 0): (0, ["left", "bottom"]), (-1, 0): (180, ["right", "bottom"]),
                   (0, -1): (90, ["left", "bottom"]), (0, 1): (270, ["right", "bottom"])}[(dx, dy)]
    items.append(["label", Q(net), ["at", mm(ex), mm(ey), str(angle)], effects(justify=just), ["uuid", uid("l", key)]])
    return ex, ey


def instance(ref, lib_id, value, footprint, xy, pins, root, hide_ref=False, rot=0):
    x, y = xy
    real = "no" if ref.startswith("#") else "yes"   # power flags are not parts
    return ["symbol", ["lib_id", Q(lib_id)], ["at", mm(x), mm(y), str(rot)], ["unit", "1"], ["body_style", "1"],
            ["exclude_from_sim", "no"], ["in_bom", real], ["on_board", real], ["in_pos_files", real],
            ["dnp", "no"], ["uuid", uid("s", ref)],
            prop("Reference", ref, x + 2.54, y - 6.35, hide_ref, ["left"]),
            prop("Value", value, x + 2.54, y + 7.62, False, ["left"]),
            prop("Footprint", footprint, x, y, True), prop("Datasheet", "", x, y, True)] + \
           [["pin", Q(n), ["uuid", uid("p", ref, n)]] for n in sorted(pins)] + \
           [["instances", ["project", Q(NAME), ["path", Q("/" + root), ["reference", Q(ref)], ["unit", "1"]]]]]


def build_sheet():
    root = str(uid("root"))
    lib_ids = sorted({p[1] for p in PARTS} | {"power:PWR_FLAG"})
    syms = {lid: (socket_symbol() if lid.startswith(FPLIB + ":") else lib_symbol(lid)) for lid in lib_ids}
    items = []
    for ref, lid, value, fp, nets, xy in PARTS:
        rot = ROTATE.get(ref, 0)
        pins = pins_of(syms[lid], rot)
        missing = set(nets) - set(pins)
        if missing:
            raise SystemExit("%s: symbol %s has no pin %s" % (ref, lid, sorted(missing)))
        for (r, n), name in PIN_NAMES.items():
            if r == ref and pins[n][3] != name:
                raise SystemExit("%s pin %s is %r in %s, expected %r" % (ref, n, pins[n][3], lid, name))
        items.append(instance(ref, lid, value, FPLIB + ":" + fp, xy, pins, root, rot=rot))
        for n, net in sorted(nets.items()):
            px, py, pa, _ = pins[n]
            stub(xy[0], xy[1], px, py, pa, net, ref + "." + n, items)
        for r, n in NO_CONNECT:
            if r == ref:
                px, py, _, _ = pins[n]
                items.append(["no_connect", ["at", mm(xy[0] + px), mm(xy[1] - py)], ["uuid", uid("nc", ref, n)]])
    fpins = pins_of(syms["power:PWR_FLAG"])
    for k, (net, xy) in enumerate(FLAGS):
        ref = "#FLG0%d" % (k + 1)
        items.append(instance(ref, "power:PWR_FLAG", "PWR_FLAG", "", xy, fpins, root, hide_ref=True))
        px, py, pa, _ = fpins["1"]
        stub(xy[0], xy[1], px, py, pa, net, ref, items)
    for k, (xy, text) in enumerate(NOTES):
        items.append(["text", Q(text), ["exclude_from_sim", "no"], ["at", mm(xy[0]), mm(xy[1]), "0"],
                      effects(justify=["left", "bottom"]), ["uuid", uid("t", str(k))]])
    sheet = ["kicad_sch", ["version", "20260101"], ["generator", Q("hue-simple-switch-mains")],
             ["generator_version", Q("10.0")], ["uuid", Q(root)], ["paper", Q("A4")],
             ["title_block", ["title", Q("Hue simple switch: mains carrier board v2")], ["rev", Q("v2")],
              ["company", Q("hue-simple-switch, CERN-OHL-P-2.0")],
              ["comment", "1", Q("Uncertified, AI-assisted mains design. See hardware/README.md before building.")],
              ["comment", "2", Q("Generated by hardware/schematic.py; parity-checked against the .kicad_pcb.")]],
             ["lib_symbols"] + [syms[k] for k in lib_ids]] + items + \
            [["sheet_instances", ["path", Q("/"), ["page", Q("1")]]], ["embedded_fonts", "no"]]
    with open(SCH, "w", encoding="utf8", newline="\n") as f:
        f.write(dump(sheet) + "\n")


# ---------------------------------------------------------------- checks
def run(*args):
    r = subprocess.run(args, capture_output=True, text=True)
    if r.returncode != 0:
        raise SystemExit("failed: %s\n%s%s" % (" ".join(args), r.stdout, r.stderr))
    return r


def schematic_netlist():
    with tempfile.TemporaryDirectory() as tmp:
        net = os.path.join(tmp, "sch.net")
        run(CLI, "sch", "export", "netlist", "--format", "kicadsexpr", "-o", net, SCH)
        with open(net, encoding="utf8") as f:
            root = parse(f.read())[0]
    parts, pins = {}, {}
    for comp in find(one(root, "components"), "comp"):
        ref = one(comp, "ref")[1]
        if ref in parts:
            raise SystemExit("reference %s appears twice in the schematic" % ref)
        parts[ref] = (one(comp, "value")[1], one(comp, "footprint")[1] if one(comp, "footprint") else "")
        pins[ref] = set()
    pads = {}
    for n in find(one(root, "nets"), "net"):
        name = one(n, "name")[1].lstrip("/")
        for node in find(n, "node"):
            ref, pin = one(node, "ref")[1], one(node, "pin")[1]
            pins.setdefault(ref, set()).add(pin)
            if not name.startswith("unconnected-"):
                pads[(ref, pin)] = name
    return parts, pins, pads


def board_netlist():
    import pcbnew
    board = pcbnew.LoadBoard(PCB)
    parts, pins, pads = {}, {}, {}
    for fp in board.GetFootprints():
        ref = fp.GetReference()
        if not len(fp.Pads()):
            if ref not in PADLESS:
                raise SystemExit("unexpected padless footprint on the board: " + ref)
            continue
        if ref in parts:
            raise SystemExit("reference %s appears twice on the board" % ref)
        fpid = fp.GetFPID()
        parts[ref] = (fp.GetValue(), "%s:%s" % (fpid.GetLibNickname(), fpid.GetLibItemName()))
        pins[ref] = set()
        for pad in fp.Pads():
            num = pad.GetNumber()
            if num in pins[ref] and (ref, num) not in REPEATED_PADS:
                raise SystemExit("%s has two pads numbered %s" % (ref, num))
            pins[ref].add(num)
            if pad.GetNetname():
                pads[(ref, num)] = pad.GetNetname()
    return parts, pins, pads


def erc():
    with tempfile.TemporaryDirectory() as tmp:
        rpt = os.path.join(tmp, "erc.rpt")
        r = subprocess.run([CLI, "sch", "erc", "--severity-error", "--exit-code-violations", "-o", rpt, SCH],
                           capture_output=True, text=True)
        text = open(rpt, encoding="utf8").read() if os.path.exists(rpt) else r.stdout + r.stderr
    if r.returncode != 0:
        raise SystemExit("ERC failed (exit %d) on the schematic:\n%s" % (r.returncode, text))


def check():
    sp, spins, sn = schematic_netlist()
    bp, bpins, bn = board_netlist()
    errors = []
    for ref in sorted(set(sp) | set(bp)):
        if ref not in bp:
            errors.append("%s is in the schematic, not on the board" % ref)
        elif ref not in sp:
            errors.append("%s is on the board, not in the schematic" % ref)
        else:
            if sp[ref] != bp[ref]:
                errors.append("%s: schematic %s, board %s" % (ref, sp[ref], bp[ref]))
            # every pad, netted or not, must be a pin of the symbol, and every pin a pad
            if spins.get(ref, set()) != bpins[ref]:
                errors.append("%s: schematic pins %s, board pads %s"
                              % (ref, sorted(spins.get(ref, set())), sorted(bpins[ref])))
    for key in sorted(set(sn) | set(bn)):
        if sn.get(key) != bn.get(key):
            errors.append("%s pad %s: schematic net %s, board net %s" % (key[0], key[1], sn.get(key), bn.get(key)))
    if errors:
        raise SystemExit("schematic and board differ:\n  " + "\n  ".join(errors))
    print("schematic matches the board: %d parts, %d pads, %d nets" % (len(bp), len(bn), len(set(bn.values()))))


def main():
    build_sheet()
    erc()
    check()
    run(CLI, "sch", "export", "pdf", "--black-and-white", "-o", PDF, SCH)
    print("schematic written")


if __name__ == "__main__":
    main()
