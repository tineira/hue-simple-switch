"""KiCad helpers for the board generators (build.py, panel.py): units and placement, tracks, vias,
copper zones, rule areas, text, the base design rules and an empty board with JLCPCB's limits.

Run with KiCad 10's own Python (it has the pcbnew module). Coordinates are millimetres from the
board centre, KiCad style (x right, y down); OX, OY place that centre on the KiCad sheet.
"""
import os
import sys

import pcbnew

# Stock KiCad footprint libraries (the panel's fiducials).
FP_ROOT = os.environ.get("KICAD10_FOOTPRINT_DIR") or os.path.join(
    os.path.dirname(os.path.dirname(sys.executable)), "share", "kicad", "footprints")

OX, OY = 100.0, 100.0  # board centre on the KiCad sheet


def mm(v):
    return pcbnew.FromMM(v)


def pt(x, y):
    return pcbnew.VECTOR2I(mm(OX + x), mm(OY + y))


def track(board, net, pts, width, layer):
    for a, b in zip(pts, pts[1:]):
        t = pcbnew.PCB_TRACK(board)
        t.SetStart(pt(*a))
        t.SetEnd(pt(*b))
        t.SetWidth(mm(width))
        t.SetLayer(layer)
        t.SetNet(net)
        board.Add(t)


def via(board, net, at, drill=0.4, size=0.8):
    v = pcbnew.PCB_VIA(board)
    v.SetPosition(pt(*at))
    v.SetDrill(mm(drill))
    v.SetWidth(mm(size))
    v.SetNet(net)
    board.Add(v)


def zone(board, net, layer, poly, clearance=0.3, min_w=0.25, prio=0):
    z = pcbnew.ZONE(board)
    z.SetLayer(layer)
    z.SetNet(net)
    z.SetLocalClearance(mm(clearance))
    z.SetMinThickness(mm(min_w))
    z.SetAssignedPriority(prio)
    z.SetPadConnection(pcbnew.ZONE_CONNECTION_THERMAL)
    ol = z.Outline()
    ol.NewOutline()
    for x, y in poly:
        ol.Append(mm(OX + x), mm(OY + y))
    board.Add(z)
    return z


def keepout(board, poly, layers, tracks=True, vias=True, pads=False, pours=True, name=""):
    z = pcbnew.ZONE(board)
    z.SetIsRuleArea(True)
    z.SetDoNotAllowTracks(tracks)
    z.SetDoNotAllowVias(vias)
    z.SetDoNotAllowPads(pads)
    z.SetDoNotAllowZoneFills(pours)
    z.SetDoNotAllowFootprints(False)
    ls = pcbnew.LSET()
    for l in layers:
        ls.AddLayer(l)
    z.SetLayerSet(ls)
    if name:
        z.SetZoneName(name)
    ol = z.Outline()
    ol.NewOutline()
    for x, y in poly:
        ol.Append(mm(OX + x), mm(OY + y))
    board.Add(z)


def text(board, s, at, layer, size=1.0, rot=0, bold=False):
    t = pcbnew.PCB_TEXT(board)
    t.SetText(s)
    t.SetPosition(pt(*at))
    t.SetLayer(layer)
    t.SetTextSize(pcbnew.VECTOR2I(mm(size), mm(size)))
    t.SetTextThickness(mm(size * (0.2 if bold else 0.15)))
    t.SetTextAngleDegrees(rot)
    if layer in (pcbnew.B_SilkS, pcbnew.B_Cu, pcbnew.B_Fab):
        t.SetMirrored(True)
    board.Add(t)


DRU = """(version 1)

# Mains (L, N, fused L) to anything else: reinforced isolation for 250 V,
# pollution degree 2, with margin. The switch wires on J2 are touchable.
(rule "Mains to low voltage clearance"
  (constraint clearance (min 6.0mm))
  (condition "A.NetClass == 'Mains' && B.NetClass != 'Mains' && (B.Type != 'Pad' || B.Pad_Type != 'NPTH, mechanical')"))

(rule "Mains to low voltage creepage"
  (constraint creepage (min 6.0mm))
  (condition "A.NetClass == 'Mains' && B.NetClass != 'Mains' && (B.Type != 'Pad' || B.Pad_Type != 'NPTH, mechanical')"))

# Unplated holes (the panel's mouse bites) become board edge once the boards
# are snapped out: same margin as the edge.
(rule "Mains to board edge and slot"
  (constraint edge_clearance (min 1.0mm))
  (condition "A.NetClass == 'Mains'"))

(rule "Mains to unplated holes"
  (constraint hole_clearance (min 1.0mm))
  (condition "A.NetClass == 'Mains' && B.Pad_Type == 'NPTH, mechanical'"))
"""


def new_board():
    board = pcbnew.CreateEmptyBoard() if hasattr(pcbnew, "CreateEmptyBoard") else pcbnew.BOARD()
    ds = board.GetDesignSettings()
    ds.SetCopperLayerCount(2)
    ds.SetBoardThickness(mm(1.6))
    # JLCPCB standard capabilities, with margin
    ds.m_MinClearance = mm(0.15)
    ds.m_TrackMinWidth = mm(0.15)
    ds.m_ViasMinSize = mm(0.6)
    ds.m_MinThroughDrill = mm(0.3)
    ds.m_CopperEdgeClearance = mm(0.4)
    ds.m_HoleClearance = mm(0.25)
    ds.m_HoleToHoleMin = mm(0.5)
    ds.m_SolderMaskExpansion = mm(0.05)
    ds.m_TentViasFront = True
    ds.m_TentViasBack = True
    return board


class SuffixNets(dict):
    """net name -> NETINFO_ITEM, creating '<name><suffix>' on first use."""

    def __init__(self, board, suffix):
        super().__init__()
        self.board, self.suffix = board, suffix

    def __missing__(self, name):
        ni = pcbnew.NETINFO_ITEM(self.board, name + self.suffix)
        self.board.Add(ni)
        self[name] = ni
        return ni

    def __contains__(self, name):
        return True
