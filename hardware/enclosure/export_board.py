"""Export the v2 board from KiCad as one binary STL per colour, for board.scad.

Run with any Python 3 from anywhere:
    python hardware/enclosure/export_board.py

Frame of the output: the enclosure's. x right, y up seen from the top (KiCad's STL already
flips y), origin at the box centre, z = 0 on the board's top face.
"""
import os
import re
import struct
import subprocess
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
PCB = os.path.join(HERE, "..", "hue-simple-switch-mains.kicad_pcb")
OUT = os.path.join(HERE, "board")
CLI = os.path.join(os.environ["LOCALAPPDATA"], "Programs", "KiCad", "10.0", "bin", "kicad-cli.exe")

BOARD_T = 1.6       # build.py; KiCad's body is 1.51, its parts start at 1.6
BODY_T = 1.51
SKIN = BOARD_T - BODY_T

PASSIVES = "R11,R12,R13,R14,R15,R16,C1,C2,C11,C12,C13,C14,C15,C16"
EXPORTS = {
    "pcb": ["--board-only"],
    "pads": ["--no-components", "--no-board-body", "--include-pads"],
    "silk": ["--no-components", "--no-board-body", "--include-silkscreen"],
    "passives": ["--no-board-body", "--component-filter", PASSIVES],
    "diode": ["--no-board-body", "--component-filter", "D1"],
    "fuse": ["--no-board-body", "--component-filter", "F1"],
    "varistor": ["--no-board-body", "--component-filter", "RV1"],
    "j2": ["--no-board-body", "--component-filter", "J2"],
    "socket": ["--no-board-body", "--component-filter", "U1"],
    "ps1": ["--no-board-body", "--component-filter", "PS1"],
}

VERTEX = re.compile(r"vertex\s+(\S+)\s+(\S+)\s+(\S+)")


def to_board_top(name, z):
    """KiCad's z to the enclosure's: the skin layers and the body close the 0.09 KiCad leaves."""
    if name == "pcb":
        return (z - BODY_T) * BOARD_T / BODY_T
    if name in ("pads", "silk"):
        return z - BODY_T if z > BODY_T / 2 else z - BODY_T - SKIN
    if name == "ps1":
        return z - BOARD_T + 0.08   # KiCad hangs back-side models 0.08 below its board
    return z - BOARD_T


def convert(name, ascii_path, out_path):
    with open(ascii_path, encoding="ascii", errors="ignore") as f:
        v = [tuple(map(float, m)) for m in VERTEX.findall(f.read())]
    assert v and len(v) % 3 == 0, name
    with open(out_path, "wb") as f:
        f.write(b"hue-simple-switch v2 " + name.encode().ljust(59))
        f.write(struct.pack("<I", len(v) // 3))
        for i in range(0, len(v), 3):
            f.write(struct.pack("<3f", 0, 0, 0))
            for x, y, z in v[i:i + 3]:
                f.write(struct.pack("<3f", x, y, to_board_top(name, z)))
            f.write(b"\0\0")
    return len(v) // 3


def main():
    os.makedirs(OUT, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="v2-board-") as tmp:
        for name, args in EXPORTS.items():
            raw = os.path.join(tmp, name + ".stl")
            subprocess.run([CLI, "pcb", "export", "stl", "--force", "--subst-models",
                            "--user-origin", "100x100mm", *args, "-o", raw, PCB],
                           check=True, capture_output=True, text=True)
            print(name, convert(name, raw, os.path.join(OUT, name + ".stl")), "triangles")


if __name__ == "__main__":
    main()
