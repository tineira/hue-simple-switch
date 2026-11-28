"""Fit check of the v2 enclosure against the board model (numpy only).

Renders the cap, the tray, the XIAO with its headers and the wire runs with OpenSCAD, then:
  - outline: the printed parts' extent in plan against the board's;
  - walls: every run of plastic along x, y and z thinner than min_wall (windows have none);
  - fit: surface points of every part and wire that fall inside the plastic;
  - assembly: the same points with the cap lowered straight down onto the board and the tray
    raised straight up under it, from 30 mm away.
Rays that cross a mesh an odd number of times are counted and fail the check.
The wire runs come from board.scad, which repeats some of enclosure.scad's numbers (z_back,
wire sizes): keep them in step.

Usage:  python check.py [--openscad PATH] [--keep DIR]
Exit 1 if a wall is thin or anything sits inside the plastic.
The geometry is plain boxes and tubes at assumed sizes, so this is a model check, not a
measurement of real parts.
"""
import argparse, glob, os, shutil, struct, subprocess, sys, tempfile
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
BOARD = (-18.9, 19.0, -11.80, 11.85)    # x0, x1, y0, y1, y up (the parts' frame after the mirror)
MIN_WALL = 0.8
STEP = 0.05


def load_stl(path):
    d = open(path, 'rb').read()
    if d[:5] == b'solid' and b'facet' in d[:400]:
        v = [list(map(float, l.split()[1:4])) for l in d.decode(errors='ignore').splitlines()
             if l.strip().startswith('vertex')]
        return np.array(v, float).reshape(-1, 3, 3)
    n = struct.unpack('<I', d[80:84])[0]
    a = np.frombuffer(d[84:84 + 50 * n], dtype=np.dtype([('n', '<3f4'), ('v', '<9f4'), ('a', '<u2')]))
    return a['v'].astype(float).reshape(-1, 3, 3)


def render(openscad, out, part=None, code=None):
    args = [openscad, '-o', out]
    if code is not None:
        src = os.path.join(os.path.dirname(out), os.path.basename(out) + '.scad')
        open(src, 'w').write(code)
        args.append(src)
    else:
        args += ['-D', f'part="{part}"', '-D', 'marks=false', os.path.join(HERE, 'enclosure.scad')]
    r = subprocess.run(args, capture_output=True, text=True)
    if r.returncode != 0 or not os.path.exists(out):
        sys.exit(f'OpenSCAD failed for {out}:\n{r.stderr}')


class Solid:
    """Intervals of a closed mesh along one axis, on a grid over the other two."""

    def __init__(self, tris, axis, step=STEP):
        self.axis = axis
        u, w = [a for a in range(3) if a != axis]
        self.u, self.w, self.step = u, w, step
        lo = tris.reshape(-1, 3).min(0) - step
        hi = tris.reshape(-1, 3).max(0) + step
        self.o = np.array([lo[u] + step * 0.37, lo[w] + step * 0.29])
        self.n = np.ceil((np.array([hi[u], hi[w]]) - self.o) / step).astype(int) + 1
        hits = {}
        for t in tris:
            p = t[:, [u, w]]
            area = (p[1, 0] - p[0, 0]) * (p[2, 1] - p[0, 1]) - (p[2, 0] - p[0, 0]) * (p[1, 1] - p[0, 1])
            if abs(area) < 1e-12:
                continue
            i0, j0 = np.floor((p.min(0) - self.o) / step).astype(int)
            i1, j1 = np.ceil((p.max(0) - self.o) / step).astype(int)
            ii, jj = np.meshgrid(np.arange(i0, i1 + 1), np.arange(j0, j1 + 1), indexing='ij')
            q = np.stack([self.o[0] + ii * step, self.o[1] + jj * step], -1)
            d = q - p[0]
            e1, e2 = p[1] - p[0], p[2] - p[0]
            b1 = (d[..., 0] * e2[1] - d[..., 1] * e2[0]) / area
            b2 = (e1[0] * d[..., 1] - e1[1] * d[..., 0]) / area
            m = (b1 >= 0) & (b2 >= 0) & (b1 + b2 <= 1)
            if not m.any():
                continue
            z = t[0, axis] + b1[m] * (t[1, axis] - t[0, axis]) + b2[m] * (t[2, axis] - t[0, axis])
            for a, b, c in zip(ii[m], jj[m], z):
                hits.setdefault((a, b), []).append(c)
        self.iv = {}
        self.odd = 0
        for k, zs in hits.items():
            zs = np.unique(np.round(np.sort(zs), 6))
            if len(zs) % 2 == 0:
                self.iv[k] = zs.reshape(-1, 2)
            else:
                self.odd += 1

    def _dense(self):
        k = max(len(v) for v in self.iv.values())
        self.lo = np.full((self.n[0] + 1, self.n[1] + 1, k), np.inf)
        self.hi = np.full_like(self.lo, -np.inf)
        for (a, b), iv in self.iv.items():
            self.lo[a, b, :len(iv)] = iv[:, 0]
            self.hi[a, b, :len(iv)] = iv[:, 1]

    def inside(self, pts, margin=0.02):
        if not hasattr(self, 'lo'):
            self._dense()
        ij = np.round((pts[:, [self.u, self.w]] - self.o) / self.step).astype(int)
        ok = (ij >= 0).all(1) & (ij[:, 0] < self.lo.shape[0]) & (ij[:, 1] < self.lo.shape[1])
        out = np.zeros(len(pts), bool)
        z = pts[ok, self.axis][:, None]
        lo, hi = self.lo[ij[ok, 0], ij[ok, 1]], self.hi[ij[ok, 0], ij[ok, 1]]
        out[ok] = ((z > lo + margin) & (z < hi - margin)).any(1)
        return out

    def thin(self, limit):
        res = []
        for (a, b), iv in self.iv.items():
            for z0, z1 in iv:
                if 0.02 < z1 - z0 < limit - 1e-3:   # shorter: a ray grazing an edge
                    res.append((self.o[0] + a * self.step, self.o[1] + b * self.step, z0, z1))
        return res


def surface_points(tris, spacing=0.25):
    pts = [tris.reshape(-1, 3)]
    e1, e2 = tris[:, 1] - tris[:, 0], tris[:, 2] - tris[:, 0]
    area = 0.5 * np.linalg.norm(np.cross(e1, e2), axis=1)
    k = np.minimum((area / spacing ** 2).astype(int), 400)
    rng = np.random.default_rng(1)
    for t, n in zip(tris, k):
        if n:
            r = rng.random((n, 2))
            r[r.sum(1) > 1] = 1 - r[r.sum(1) > 1]
            pts.append(t[0] + r[:, :1] * (t[1] - t[0]) + r[:, 1:] * (t[2] - t[0]))
    return np.concatenate(pts)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--openscad', default=os.environ.get('OPENSCAD', r'C:\Program Files\OpenSCAD\openscad.exe'))
    ap.add_argument('--keep')
    a = ap.parse_args()
    tmp = a.keep or tempfile.mkdtemp(prefix='encl-check-')
    os.makedirs(tmp, exist_ok=True)
    inc = HERE.replace('\\', '/')
    render(a.openscad, f'{tmp}/cap.stl', 'cap')
    render(a.openscad, f'{tmp}/tray.stl', 'tray')
    render(a.openscad, f'{tmp}/xiao.stl', code=f'use <{inc}/board.scad>\nxiao(); headers();\n')
    render(a.openscad, f'{tmp}/mains_wires.stl', code=f'use <{inc}/board.scad>\nmains_wires(4);\n')
    render(a.openscad, f'{tmp}/j2_wires.stl', code=f'use <{inc}/board.scad>\nj2_wires(4);\n')

    fail = False
    plastic = {}
    for name in ('cap', 'tray'):
        t = load_stl(f'{tmp}/{name}.stl')
        lo, hi = t.reshape(-1, 3).min(0), t.reshape(-1, 3).max(0)
        over = max(BOARD[0] - lo[0], hi[0] - BOARD[1], BOARD[2] - lo[1], hi[1] - BOARD[3], 0)
        print(f'{name}: x {lo[0]:.2f} to {hi[0]:.2f}, y {lo[1]:.2f} to {hi[1]:.2f}, '
              f'z {lo[2]:.2f} to {hi[2]:.2f}; past the board outline {over:.3f}')
        fail |= over > 1e-3
        sx, sy, sz = Solid(t, 0), Solid(t, 1), Solid(t, 2)
        plastic[name] = sz
        for s, ax in ((sx, 'x'), (sy, 'y'), (sz, 'z')):
            if s.odd:
                fail = True
                print(f'  {s.odd} rays along {ax} cross the mesh an odd number of times')
            thin = s.thin(MIN_WALL)
            if thin:
                fail = True
                g = np.array(thin)
                print(f'  thin along {ax}: {len(g)} rays, thinnest {np.min(g[:, 3] - g[:, 2]):.2f}')
                for r in g[np.argsort(g[:, 3] - g[:, 2])][:8]:
                    print(f'    at ({r[0]:.2f}, {r[1]:.2f}) from {r[2]:.2f} to {r[3]:.2f}')
            else:
                print(f'  walls along {ax}: none under {MIN_WALL}')

    parts = sorted(glob.glob(os.path.join(HERE, 'board', '*.stl')))
    parts = [(os.path.basename(p)[:-4], p) for p in parts if os.path.basename(p) not in ('silk.stl',)]
    parts += [('xiao', f'{tmp}/xiao.stl'), ('mains_wires', f'{tmp}/mains_wires.stl'),
              ('j2_wires', f'{tmp}/j2_wires.stl')]
    # assembly: the tray comes up from -z around PS1 and the bent L and N, then the J2 wires are
    # laid in the slot and the cap comes down from +z; the J2 wires' fold outside the end wall
    # and their run under the floor come after both
    moves = {'cap': 1.0, 'tray': -1.0}
    for name, p in parts:
        pts = surface_points(load_stl(p))
        for pn, s in plastic.items():
            n = int(s.inside(pts).sum())
            if n:
                fail = True
                bad = pts[s.inside(pts)]
                print(f'{name}: {n} of {len(pts)} points inside the {pn}, '
                      f'from {np.round(bad.min(0), 2)} to {np.round(bad.max(0), 2)}')
            if name == 'j2_wires':
                if pn == 'tray':
                    continue    # laid along the floor after the tray is on
                q = pts[pts[:, 0] < 19.0]
            else:
                q = pts
            for dz in np.arange(0.25, 30.01, 0.25):
                hit = s.inside(q - [0, 0, moves[pn] * dz])
                if hit.any():
                    fail = True
                    bad = q[hit]
                    print(f'{name}: blocks the {pn} {dz:.2f} from home, at {np.round(bad[0], 2)}')
                    break
        print(f'{name}: checked {len(pts)} points')

    if not a.keep:
        shutil.rmtree(tmp, ignore_errors=True)
    print('FAIL' if fail else 'OK')
    sys.exit(1 if fail else 0)


if __name__ == '__main__':
    main()
