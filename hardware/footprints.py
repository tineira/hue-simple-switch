"""Footprints and box-shaped 3D models, drawn from the manufacturers' datasheets.

build.py points PRETTY, MODELS and LIB at its own lib/ before writing. Every number is quoted from
the datasheet named next to it, not from a distributor's package label. The 3D models are plain
boxes at the datasheet's outside dimensions: for checking heights and the enclosure fit.
"""
import os

HERE = os.path.dirname(os.path.abspath(__file__))
LIB = os.path.join(HERE, "lib")
PRETTY = os.path.join(LIB, "hue-simple-switch-mains.pretty")
MODELS = os.path.join(LIB, "3d")
MODEL_URI = "${KIPRJMOD}/lib/3d/"

def f(v):
    return ("%.4f" % v).rstrip("0").rstrip(".") if v else "0"

def step_boxes(name, boxes):
    """AP214 STEP with one closed box per (x0, y0, z0, x1, y1, z1), model coordinates (y up)."""
    ents = []

    def e(s):
        ents.append(s)
        return len(ents)

    solids = []
    for (x0, y0, z0, x1, y1, z1) in boxes:
        pts = [(x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0),
               (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)]
        vid = [e("VERTEX_POINT('',#%d)" % e("CARTESIAN_POINT('',(%s,%s,%s))" % tuple(map(f, p))))
               for p in pts]
        edges = {}

        def edge(a, b):
            if (a, b) in edges:
                return edges[(a, b)], True
            if (b, a) in edges:
                return edges[(b, a)], False
            pa, pb = pts[a], pts[b]
            d = [pb[i] - pa[i] for i in range(3)]
            n = max(abs(c) for c in d)
            d = [c / n for c in d]
            p = e("CARTESIAN_POINT('',(%s,%s,%s))" % tuple(map(f, pa)))
            dr = e("DIRECTION('',(%s,%s,%s))" % tuple(map(f, d)))
            vec = e("VECTOR('',#%d,1.)" % dr)
            ln = e("LINE('',#%d,#%d)" % (p, vec))
            ec = e("EDGE_CURVE('',#%d,#%d,#%d,.T.)" % (vid[a], vid[b], ln))
            edges[(a, b)] = ec
            return ec, True

        # faces as vertex loops, counter-clockwise seen from outside
        faces = [((0, 3, 2, 1), (0, 0, -1)), ((4, 5, 6, 7), (0, 0, 1)),
                 ((0, 1, 5, 4), (0, -1, 0)), ((1, 2, 6, 5), (1, 0, 0)),
                 ((2, 3, 7, 6), (0, 1, 0)), ((3, 0, 4, 7), (-1, 0, 0))]
        fids = []
        for loop, nrm in faces:
            oes = []
            for i in range(4):
                ec, same = edge(loop[i], loop[(i + 1) % 4])
                oes.append(e("ORIENTED_EDGE('',*,*,#%d,%s)" % (ec, ".T." if same else ".F.")))
            el = e("EDGE_LOOP('',(%s))" % ",".join("#%d" % o for o in oes))
            fb = e("FACE_OUTER_BOUND('',#%d,.T.)" % el)
            origin = e("CARTESIAN_POINT('',(%s,%s,%s))" % tuple(map(f, pts[loop[0]])))
            nd = e("DIRECTION('',(%s,%s,%s))" % tuple(map(f, nrm)))
            ref = (1, 0, 0) if nrm[0] == 0 else (0, 1, 0)
            rd = e("DIRECTION('',(%s,%s,%s))" % tuple(map(f, ref)))
            ax = e("AXIS2_PLACEMENT_3D('',#%d,#%d,#%d)" % (origin, nd, rd))
            pl = e("PLANE('',#%d)" % ax)
            fids.append(e("ADVANCED_FACE('',(#%d),#%d,.T.)" % (fb, pl)))
        shell = e("CLOSED_SHELL('',(%s))" % ",".join("#%d" % i for i in fids))
        solids.append(e("MANIFOLD_SOLID_BREP('%s',#%d)" % (name, shell)))

    o = e("CARTESIAN_POINT('',(0.,0.,0.))")
    z = e("DIRECTION('',(0.,0.,1.))")
    x = e("DIRECTION('',(1.,0.,0.))")
    wax = e("AXIS2_PLACEMENT_3D('',#%d,#%d,#%d)" % (o, z, x))
    lu = e("( LENGTH_UNIT() NAMED_UNIT(*) SI_UNIT(.MILLI.,.METRE.) )")
    au = e("( NAMED_UNIT(*) PLANE_ANGLE_UNIT() SI_UNIT($,.RADIAN.) )")
    su = e("( NAMED_UNIT(*) SI_UNIT($,.STERADIAN.) SOLID_ANGLE_UNIT() )")
    unc = e("UNCERTAINTY_MEASURE_WITH_UNIT(LENGTH_MEASURE(1.E-07),#%d,'distance_accuracy_value','')" % lu)
    ctx = e("( GEOMETRIC_REPRESENTATION_CONTEXT(3) GLOBAL_UNCERTAINTY_ASSIGNED_CONTEXT((#%d)) "
            "GLOBAL_UNIT_ASSIGNED_CONTEXT((#%d,#%d,#%d)) REPRESENTATION_CONTEXT('','') )" % (unc, lu, au, su))
    rep = e("ADVANCED_BREP_SHAPE_REPRESENTATION('',(%s,#%d),#%d)"
            % (",".join("#%d" % s for s in solids), wax, ctx))
    appctx = e("APPLICATION_CONTEXT('automotive_design')")
    e("APPLICATION_PROTOCOL_DEFINITION('international standard','automotive_design',2000,#%d)" % appctx)
    pctx = e("PRODUCT_CONTEXT('',#%d,'mechanical')" % appctx)
    prod = e("PRODUCT('%s','%s','',(#%d))" % (name, name, pctx))
    pdf = e("PRODUCT_DEFINITION_FORMATION('','',#%d)" % prod)
    pdctx = e("PRODUCT_DEFINITION_CONTEXT('part definition',#%d,'design')" % appctx)
    pd = e("PRODUCT_DEFINITION('design','',#%d,#%d)" % (pdf, pdctx))
    pds = e("PRODUCT_DEFINITION_SHAPE('','',#%d)" % pd)
    e("SHAPE_DEFINITION_REPRESENTATION(#%d,#%d)" % (pds, rep))
    body = "\n".join("#%d=%s;" % (i + 1, s) for i, s in enumerate(ents))
    return ("ISO-10303-21;\nHEADER;\nFILE_DESCRIPTION(('%s'),'2;1');\n"
            "FILE_NAME('%s.step','',(''),(''),'hue footprints.py','','');\n"
            "FILE_SCHEMA(('AUTOMOTIVE_DESIGN { 1 0 10303 214 1 1 1 1 }'));\nENDSEC;\nDATA;\n"
            "%s\nENDSEC;\nEND-ISO-10303-21;\n" % (name, name, body))

def write_model(name, boxes_fp):
    """boxes in footprint coordinates (x right, y DOWN, z up) -> model file (y up)."""
    boxes = [(x0, -y1, z0, x1, -y0, z1) for (x0, y0, z0, x1, y1, z1) in boxes_fp]
    os.makedirs(MODELS, exist_ok=True)
    with open(os.path.join(MODELS, name + ".step"), "w", encoding="ascii", newline="\n") as fh:
        fh.write(step_boxes(name, boxes))
    return MODEL_URI + name + ".step"

def rect(x0, y0, x1, y1, layer, w):
    return (f'  (fp_rect (start {f(x0)} {f(y0)}) (end {f(x1)} {f(y1)}) '
            f'(stroke (width {f(w)}) (type solid)) (fill no) (layer "{layer}"))')

def text(kind, value, x, y, layer, hide=False):
    h = " (hide yes)" if hide else ""
    return (f'  (property "{kind}" "{value}" (at {f(x)} {f(y)} 0) (layer "{layer}"){h}\n'
            f'    (effects (font (size 1 1) (thickness 0.15))))')

def tht_pad(num, x, y, size, drill, first=False):
    shape = "roundrect" if first else "circle"
    rr = " (roundrect_rratio 0.25)" if first else ""
    return (f'  (pad "{num}" thru_hole {shape} (at {f(x)} {f(y)}) (size {f(size)} {f(size)}) '
            f'(drill {f(drill)}) (layers "*.Cu" "*.Mask"){rr})')

def smd_pad(num, x, y, w, h):
    return (f'  (pad "{num}" smd roundrect (at {f(x)} {f(y)}) (size {f(w)} {f(h)}) '
            f'(layers "F.Cu" "F.Paste" "F.Mask") (roundrect_rratio 0.1))')

def footprint(name, descr, items, body, smd=False, models=(), ref_y=None):
    x0, y0, x1, y1 = body
    px0, py0, px1, py1 = body_pads(items)
    m = 0.25   # courtyard margin around body and pads
    cx0, cy0, cx1, cy1 = min(x0, px0) - m, min(y0, py0) - m, max(x1, px1) + m, max(y1, py1) + m
    ry = (y0 - 1.5) if ref_y is None else ref_y
    out = [f'(footprint "{name}"', '  (version 20241229)', '  (generator "hue_footprints")',
           '  (layer "F.Cu")',
           text("Reference", "REF**", (x0 + x1) / 2, ry, "F.SilkS"),
           text("Value", name, (x0 + x1) / 2, y1 + 1.5, "F.Fab"),
           f'  (property "Description" "{descr}" (at 0 0 0) (layer "F.Fab") (hide yes)\n'
           f'    (effects (font (size 1 1) (thickness 0.15))))',
           f'  (attr {"smd" if smd else "through_hole"})',
           rect(x0, y0, x1, y1, "F.Fab", 0.1),
           rect(x0 - 0.12, y0 - 0.12, x1 + 0.12, y1 + 0.12, "F.SilkS", 0.12),
           rect(cx0, cy0, cx1, cy1, "F.CrtYd", 0.05)]
    out += [i for i in items]
    for uri in models:
        out.append(f'  (model "{uri}" (offset (xyz 0 0 0)) (scale (xyz 1 1 1)) (rotate (xyz 0 0 0)))')
    out.append(")")
    os.makedirs(PRETTY, exist_ok=True)
    with open(os.path.join(PRETTY, name + ".kicad_mod"), "w", encoding="utf8", newline="\n") as fh:
        fh.write("\n".join(out) + "\n")

def body_pads(items):
    """Bounding box of the pads in a footprint's item list (x0, y0, x1, y1)."""
    import re
    xs, ys = [], []
    for it in items:
        m = re.search(r'\(pad .*?\(at ([-\d.]+) ([-\d.]+)\) \(size ([-\d.]+) ([-\d.]+)\)', it)
        if m:
            x, y, w, h = map(float, m.groups())
            xs += [x - w / 2, x + w / 2]
            ys += [y - h / 2, y + h / 2]
    return (min(xs), min(ys), max(xs), max(ys))

def varistor_cu3225():
    # TDK SIOV CU3225K275G2 (B72650M0271K072), SIOV CU standard series datasheet,
    # "Dimensional drawing" and "Recommended solder pad layout", 3225 at 230-300 V:
    # body l 8.0 x w 6.3 x h 4.5 (±0.3); pads A 3.5 (across) x B 2.8 (along),
    # gap C 4.5 -> pad centres 7.3 apart, outer span 10.1.
    half = (4.5 + 2.8) / 2
    items = [smd_pad("1", -half, 0, 2.8, 3.5), smd_pad("2", half, 0, 2.8, 3.5)]
    body = (-4.0, -3.15, 4.0, 3.15)
    m = write_model("TDK_SIOV_CU3225_box", [(-4.0, -3.15, 0, 4.0, 3.15, 4.5)])
    footprint("RV_TDK_SIOV_CU3225", "TDK SIOV CU3225 SMD disc varistor, TDK land pattern",
              items, body, smd=True, models=[m])
