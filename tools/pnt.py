#!/usr/bin/env python3
"""Su-25 Stormovik (EA, 1990) 3D model decoder: *.PNT point files + EXE face tables.

A *.PNT file holds only the geometry that varies per model: vertex positions,
a per-vertex "derive from" link used to speed up the transform, and a per-face
256-colour (MCGA/VGA) palette index.  The polygon topology (which vertices make
each face, EGA colour, fill pattern, culling flags and a BSP-like draw-order
tree) is compiled into the game's data segment (SU25.EXE), one block per model,
terminated by the model's lower-case name.  See docs/formats/pnt.md.

Usage:
    pnt.py info   X.PNT                 dump header / sections / faces / tree
    pnt.py obj    X.PNT OUTDIR          write OUTDIR/X.obj + X.mtl
    pnt.py render X.PNT OUT.png         3/4 view flat-shaded preview
    pnt.py --all  ASSETDIR OUTDIR       all of the above for every *.PNT
    --world                             OBJ in world units (x 2^shift from the EXE descriptor)

Options: --exe PATH (default build/re/SU25_UNP.EXE, the unpacked game EXE),
         --palette PATH (default ASSETDIR/palette.2), --lod N (render one sub-model),
         --ega (use the EXE's 16-colour EGA colours instead of the PNT VGA colours),
         --sort (painter's depth sort instead of the EXE draw tree).
"""
import argparse
import glob
import math
import os
import re
import struct
import sys

import numpy as np
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
DEFAULT_EXE = os.path.join(ROOT, "build", "re", "SU25_UNP.EXE")
DEFAULT_PAL = os.path.join(ROOT, "build", "assets", "palette.2")
MAIN_DS = 0x340B0  # file offset of DGROUP (DS:0) in SU25_UNP.EXE

KIND_POLY, KIND_LINE, KIND_POINT, KIND_SPHERE, KIND_DISC = 0, 1, 2, 3, 4
KIND_NAMES = {0: "poly", 1: "line", 2: "point", 3: "sphere", 4: "disc"}


# --------------------------------------------------------------------------- PNT
class SubModel:
    def __init__(self, verts, links, colours):
        self.verts = verts          # list of (x, y, z) int16
        self.links = links          # list of int (0xFF = absolute)
        self.colours = colours      # list of VGA palette indices, one per face (may be empty)
        self.topo = None            # Topology from the EXE


class PNT:
    def __init__(self, path):
        self.path = path
        self.name = os.path.splitext(os.path.basename(path))[0]
        d = open(path, "rb").read()
        self.data = d
        h = struct.unpack_from("<9H", d, 0)
        self.header = h
        self.flags = h[0]
        if h[1] != 0x12:
            raise ValueError("%s: unexpected vertex offset %#x" % (path, h[1]))
        # h[1],h[2] vertex tables; h[3],h[4] link tables; h[5],h[6] colour tables;
        # h[7],h[8] always 0 (room for a third sub-model?)
        offs = sorted({x for x in h[1:] if x} | {len(d)})

        def end_of(o):
            return min(x for x in offs if x > o)

        self.subs = []
        for k in range(2):
            vo, lo, co = h[1 + k], h[3 + k], h[5 + k]
            if not vo:
                continue
            if not lo:
                raise ValueError("%s: sub-model %d without link table" % (path, k))
            nv = (lo - vo) // 6
            verts = [struct.unpack_from("<3h", d, vo + 6 * i) for i in range(nv)]
            le = end_of(lo)
            links = list(d[lo:le])
            cols = list(d[co:end_of(co)]) if co else []
            if len(links) != nv:
                raise ValueError("%s: %d verts but %d links" % (path, nv, len(links)))
            self.subs.append(SubModel(verts, links, cols))


# --------------------------------------------------------------------------- EXE topology
class Face:
    __slots__ = ("addr", "type", "ref", "col", "pat", "radius", "idx", "num")

    @property
    def kind(self):
        return self.type & 7


class Topology:
    """One sub-model's face list + draw tree as stored in the EXE."""

    def __init__(self, exe, H, base, faces, end):
        self.H = H
        self.base = base
        self.nf, self.nv = exe[H], exe[H + 1]
        self.root = struct.unpack_from("<H", exe, H + 10)[0]
        self.word12 = struct.unpack_from("<H", exe, H + 12)[0]
        self.faces = faces
        self.faces_end = end
        self.by_off = {f.addr - base: f for f in faces}
        self.tree = None
        self.tree_err = None
        self.node_types = set()
        try:
            self.tree = self._node(exe, self.root, 0)
        except Exception as e:  # noqa: BLE001 - keep decoding, report later
            self.tree_err = str(e)

    def _node(self, exe, off, depth):
        if depth > 64:
            raise ValueError("tree too deep")
        if off in self.by_off:
            return ("face", self.by_off[off])
        a = self.base + off
        t = exe[a]
        if t in (0x03, 0x07):  # 0x07: list used by RADAR (rotating dish?)
            self.node_types.add(t)
            n = exe[a + 1]
            ptrs = struct.unpack_from("<%dH" % n, exe, a + 2)
            return ("list", [self._node(exe, p, depth + 1) for p in ptrs])
        if t in (0x00, 0x08, 0x10, 0x18):
            self.node_types.add(t)
            f, p1, p2 = struct.unpack_from("<3H", exe, a + 1)
            if f not in self.by_off:
                raise ValueError("split node %#x: plane %#x is not a face" % (off, f))
            return ("split", self.by_off[f], self._node(exe, p1, depth + 1),
                    self._node(exe, p2, depth + 1), t)
        raise ValueError("unknown tree node type %#x at %#x" % (t, a))


def parse_faces(exe, a, nf, nv):
    faces = []
    for i in range(nf):
        if a + 7 > len(exe):
            return None
        f = Face()
        f.addr, f.type, f.num = a, exe[a], i
        f.ref = exe[a + 1] | exe[a + 2] << 8
        f.col, f.pat, f.radius = exe[a + 3], exe[a + 4], 0
        k = f.type & 7
        if k == KIND_POLY:
            if exe[a + 5] != 0:
                return None
            n = exe[a + 6]
            if n < 3 or n > 16:
                return None
            f.idx = list(exe[a + 7:a + 7 + n])
            a += 7 + n
        elif k == KIND_LINE:
            f.idx = list(exe[a + 5:a + 7])
            a += 7
        elif k == KIND_POINT:
            f.idx = [exe[a + 5]]
            a += 6
        elif k in (KIND_SPHERE, KIND_DISC):
            f.radius = exe[a + 5] | exe[a + 6] << 8
            f.idx = [exe[a + 7]]
            a += 8
        else:
            return None
        if f.type & ~0x1F or any(x >= nv for x in f.idx):
            return None
        faces.append(f)
    return faces, a


def try_block(exe, H, nv, nf=None):
    """Validate a sub-model header at file offset H (nf, nv, 8 x 0?, root, word, faces...)."""
    if exe[H + 1] != nv or exe[H] == 0 or (nf is not None and exe[H] != nf):
        return None
    r = parse_faces(exe, H + 14, exe[H], nv)
    if not r:
        return None
    faces, end = r
    ref0 = faces[0].ref
    base = faces[0].addr - ref0
    if ref0 == 0 or base % 16:
        # no self-pointer (points, spheres): the tree usually starts right after the faces
        root = exe[H + 10] | exe[H + 11] << 8
        base = end - root
        if base % 16 or base < 0:
            base = MAIN_DS if H > MAIN_DS else None
        if base is None:
            return None
    offs = {f.addr - base for f in faces}
    if any(f.ref not in offs and f.ref != 0 for f in faces):
        return None
    topo = Topology(exe, H, base, faces, end)
    if topo.tree is None and base != MAIN_DS and H > MAIN_DS and all(f.ref == 0 for f in faces):
        topo = Topology(exe, H, MAIN_DS, faces, end)
    return topo


_EXE_CACHE = {}


def load_exe(path):
    if path not in _EXE_CACHE:
        _EXE_CACHE[path] = open(path, "rb").read()
    return _EXE_CACHE[path]


def find_topology(pnt, exe):
    """Locate each sub-model's face block in the EXE (just before the model's name)."""
    name = pnt.name.lower().encode() + b"\0"
    best = None
    for m in re.finditer(re.escape(name), exe):
        npos = m.start()
        if npos < 0x20000:
            continue
        lo = max(0, npos - 0x1400)
        found = []
        hi = npos
        ok = True
        # sub-models are stored in order, the last one right before the name: search backwards
        for sub in reversed(pnt.subs):
            nf = len(sub.colours) or None
            cand = None
            for H in range(hi - 14, lo, -1):
                t = try_block(exe, H, len(sub.verts), nf)
                if t and t.faces_end <= hi:
                    cand = t
                    break
            if not cand:
                ok = False
                break
            found.insert(0, cand)
            hi = cand.H
        if ok:
            best = found  # take the last occurrence that matches fully
    if best:
        for sub, t in zip(pnt.subs, best):
            sub.topo = t
    return best is not None


# --------------------------------------------------------------------------- palette / geometry
def load_palette(path):
    p = open(path, "rb").read()
    return [tuple(p[3 * i:3 * i + 3]) for i in range(256)]


def face_rgb(sub, f, pal, ega=False):
    if f.kind == KIND_DISC:
        return pal[f.col]  # discs carry a 256-colour index (EXPLOSIO: 0x27 red)
    if not ega and f.num < len(sub.colours):
        return pal[sub.colours[f.num]]
    return pal[f.col & 0x0F]


def face_normal(V, idx):
    """Newell normal of a polygon (model space)."""
    n = np.zeros(3)
    m = len(idx)
    for i in range(m):
        a, b = V[idx[i]], V[idx[(i + 1) % m]]
        n += ((a[1] - b[1]) * (a[2] + b[2]), (a[2] - b[2]) * (a[0] + b[0]), (a[0] - b[0]) * (a[1] + b[1]))
    return n


# Winding convention (empirical, see docs): the Newell normal of the stored index order,
# computed on the raw (x, y, z) values, points out of the visible side of the polygon.


def front(sub, g, eye, cache):
    """True if eye is on the front (normal) side of poly g's plane."""
    if g.num in cache:
        return cache[g.num]
    if g.kind != KIND_POLY:
        cache[g.num] = True
        return True
    V = sub.V
    n = face_normal(V, g.idx)
    v = float(np.dot(n, eye - V[g.idx].mean(0))) >= 0
    cache[g.num] = v
    return v


def drawn(sub, f, eye, cache):
    """Game visibility rule for a leaf: bit 0x10 = cull using the plane of face f.ref,
    bit 0x08 = inverted sense; type 0x08 exactly is a separator plane (never drawn)."""
    if f.type == 0x08:
        return False
    if not f.type & 0x10:
        return True
    g = sub.topo.by_off.get(f.ref, f)
    v = front(sub, g, eye, cache)
    return v != bool(f.type & 0x08)


def draw_order(sub, eye, use_tree=True):
    """Faces to paint, back to front, for a viewer at model-space point eye."""
    t = sub.topo
    sub.V = np.asarray(sub.verts, float)
    cache = {}
    out = []
    if use_tree and t.tree is not None:
        def walk(node):
            k = node[0]
            if k == "face":
                out.append(node[1])
            elif k == "list":
                for c in node[1]:
                    walk(c)
            else:
                # split: child A lies on the front side of the plane (back side if the
                # node type has bit 0x08); paint the far child first.
                _, f, a, b, nt = node
                a_side_is_eye = front(sub, f, eye, cache) != bool(nt & 0x08)
                if a_side_is_eye:
                    walk(b)
                    walk(a)
                else:
                    walk(a)
                    walk(b)
        walk(t.tree)
    else:
        V = sub.V
        out = sorted((f for f in t.faces if f.type != 0x08),
                     key=lambda f: -np.linalg.norm(V[f.idx].mean(0) - eye))
    return [f for f in out if drawn(sub, f, eye, cache)]


# --------------------------------------------------------------------------- render
def render(pnt, out_png, pal, size=384, lod=None, ega=False, use_tree=True, yaw=-35.0, pitch=25.0,
           label=None):
    subs = [s for s in pnt.subs if s.topo]
    if lod is not None:
        subs = [pnt.subs[lod]] if pnt.subs[lod].topo else []
    else:
        subs = subs[-1:]  # highest-detail sub-model is stored last
    img = Image.new("RGB", (size, size), (40, 44, 52))
    dr = ImageDraw.Draw(img)
    if not subs:
        dr.text((8, 8), "%s: no faces" % pnt.name, fill=(255, 80, 80))
        img.save(out_png)
        return
    sub = subs[0]
    V = np.asarray(sub.verts, float)
    centre = (V.min(0) + V.max(0)) / 2
    radius = max(1.0, float(np.linalg.norm(V - centre, axis=1).max()))
    for f in sub.topo.faces:
        if f.kind in (KIND_SPHERE, KIND_DISC) and (len(V) <= 4 or f.radius < 4 * radius):
            radius = max(radius, float(np.linalg.norm(V[f.idx[0]] - centre)) + f.radius)
    geo_radius = radius
    cy, sy = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
    cp, sp = math.cos(math.radians(pitch)), math.sin(math.radians(pitch))
    # camera looks at the model from the front-left, above (model z = forward)
    fwd = np.array([-sy * cp, -sp, -cy * cp])  # direction camera looks
    eye = centre - fwd * radius * 6.0
    right = np.cross([0, 1, 0], fwd)
    right /= np.linalg.norm(right)
    up = np.cross(fwd, right)

    scale = size * 0.45 / radius

    def proj(p):
        q = p - centre
        return (size / 2 + float(np.dot(q, right)) * scale, size / 2 - float(np.dot(q, up)) * scale)

    for f in draw_order(sub, eye, use_tree):
        rgb = face_rgb(sub, f, pal, ega)
        # pattern byte: 0xFF = solid; anything else is an 8-pixel dither mask (0x5A = 50%,
        # used for shadows and rotor discs).  Approximated here by alpha = popcount / 8.
        dithered = f.pat != 0xFF and f.kind in (KIND_POLY,)
        if dithered:
            mask = Image.new("L", img.size, 0)
            d2 = ImageDraw.Draw(mask)
            a = 255 * bin(f.pat).count("1") // 8
        else:
            d2, a = dr, None
        fill = a if dithered else rgb
        if f.kind == KIND_POLY:
            d2.polygon([proj(V[i]) for i in f.idx], fill=fill)
        elif f.kind == KIND_LINE:
            dr.line([proj(V[i]) for i in f.idx], fill=rgb, width=max(1, size // 256))
        elif f.kind == KIND_POINT:
            x, y = proj(V[f.idx[0]])
            r = max(1, size // 256)
            dr.rectangle([x - r, y - r, x + r, y + r], fill=rgb)
        else:
            if len(V) > 4 and f.radius > 4 * geo_radius:
                continue  # RUNWAY's r=10431 disc: purpose unknown, would cover everything
            x, y = proj(V[f.idx[0]])
            r = max(1.0, f.radius * scale)
            dr.ellipse([x - r, y - r, x + r, y + r], fill=rgb)
        if dithered:
            img.paste(Image.new("RGB", img.size, rgb), (0, 0), mask)
    if label:
        dr.text((6, size - 14), label, fill=(220, 220, 220))
    img.save(out_png)


# --------------------------------------------------------------------------- OBJ
def write_obj(pnt, outdir, pal, ega=False, world=False):
    os.makedirs(outdir, exist_ok=True)
    base = pnt.name
    objp, mtlp = os.path.join(outdir, base + ".obj"), os.path.join(outdir, base + ".mtl")
    mats = {}
    sc = 2.0 ** getattr(pnt, "shift", 0) if world else 1.0
    units = ("world units (PNT units x 2^%d, descriptor +12)" % pnt.shift) if world else "raw PNT units"
    lines = ["# %s decoded by tools/pnt.py (Su-25 Stormovik). Units: %s;" % (pnt.name, units),
             "# axes: OBJ (x, y, -z) of the game's (x right?, y up, z forward). Faces flat-shaded; vertex",
             "# colours (v x y z r g b) duplicate the per-face colour.",
             "mtllib %s.mtl" % base]
    vbase = 0
    for k, sub in enumerate(pnt.subs):
        lines.append("o %s_sub%d" % (base, k))
        V = sub.verts
        if not sub.topo:
            # point cloud only
            for x, y, z in V:
                lines.append("v %g %g %g" % (x * sc, y * sc, -z * sc))
            lines.append("p " + " ".join(str(vbase + i + 1) for i in range(len(V))))
            vbase += len(V)
            continue
        for f in sub.topo.faces:
            if f.type == 0x08:
                continue  # invisible BSP separator plane
            rgb = face_rgb(sub, f, pal, ega)
            key = "c%02x%02x%02x" % rgb
            mats[key] = rgb
            c = "%.4f %.4f %.4f" % tuple(x / 255 for x in rgb)
            lines.append("usemtl %s" % key)
            if f.kind == KIND_POLY:
                # Game frame is left-handed (x right, y up, z forward).  OBJ gets
                # (x, y, -z) - forward becomes -Z - and the index order is reversed so the
                # front side stays counter-clockwise.
                for i in reversed(f.idx):
                    x, y, z = V[i]
                    lines.append("v %g %g %g %s" % (x * sc, y * sc, -z * sc, c))
                lines.append("f " + " ".join(str(vbase + j + 1) for j in range(len(f.idx))))
                vbase += len(f.idx)
            elif f.kind == KIND_LINE:
                for i in f.idx:
                    x, y, z = V[i]
                    lines.append("v %g %g %g %s" % (x * sc, y * sc, -z * sc, c))
                lines.append("l %d %d" % (vbase + 1, vbase + 2))
                vbase += 2
            elif f.kind == KIND_POINT:
                x, y, z = V[f.idx[0]]
                lines.append("v %g %g %g %s" % (x * sc, y * sc, -z * sc, c))
                lines.append("p %d" % (vbase + 1))
                vbase += 1
            else:
                # sphere / disc: emit an octahedron of the given radius
                x, y, z = V[f.idx[0]]
                r = max(1, f.radius)
                oct_v = [(r, 0, 0), (-r, 0, 0), (0, r, 0), (0, -r, 0), (0, 0, r), (0, 0, -r)]
                for dx, dy, dz in oct_v:
                    lines.append("v %g %g %g %s" % ((x + dx) * sc, (y + dy) * sc, (-z + dz) * sc, c))
                for a, b, cc in ((0, 2, 4), (2, 1, 4), (1, 3, 4), (3, 0, 4),
                                 (2, 0, 5), (1, 2, 5), (3, 1, 5), (0, 3, 5)):
                    lines.append("f %d %d %d" % (vbase + a + 1, vbase + b + 1, vbase + cc + 1))
                vbase += 6
    open(objp, "w").write("\n".join(lines) + "\n")
    with open(mtlp, "w") as m:
        for key, rgb in sorted(mats.items()):
            m.write("newmtl %s\nKd %.4f %.4f %.4f\nKa 0 0 0\nKs 0 0 0\nillum 1\n\n"
                    % ((key,) + tuple(x / 255 for x in rgb)))
    return objp


# --------------------------------------------------------------------------- info
def tree_str(node, ind=0):
    p = "  " * ind
    if node[0] == "face":
        return [p + "face #%d" % node[1].num]
    if node[0] == "list":
        out = [p + "list(%d)" % len(node[1])]
        for c in node[1]:
            out += tree_str(c, ind + 1)
        return out
    _, f, a, b, nt = node
    return [p + "split(type %02x) on face #%d: visible -> A then B, else B then A" % (nt, f.num)] + \
        tree_str(a, ind + 1) + tree_str(b, ind + 1)


def info(pnt):
    h = pnt.header
    print("%s  %d bytes  header: %s" % (pnt.path, len(pnt.data), " ".join("%04x" % x for x in h)))
    print("  flags(h0)=%#06x" % pnt.flags)
    if getattr(pnt, "desc", None):
        print("  EXE descriptor DS:%04x: scale shift %d (world = PNT x %g), bounding radius %.1f world units"
              % (pnt.desc["ds"], pnt.shift, 2.0 ** pnt.shift, pnt.desc["radius"]))
    for k, sub in enumerate(pnt.subs):
        print("  sub-model %d: %d vertices, %d links, %d VGA colours"
              % (k, len(sub.verts), len(sub.links), len(sub.colours)))
        for i, (v, l) in enumerate(zip(sub.verts, sub.links)):
            print("    v%-3d %6d %6d %6d   link %s" % (i, v[0], v[1], v[2], "--" if l == 0xFF else l))
        t = sub.topo
        if not t:
            print("    (no face block found in EXE)")
            continue
        print("    EXE block @file %#x (segment base %#x, ptr %#x): nf=%d nv=%d root=%#x word12=%#06x"
              % (t.H, t.base, t.H - t.base, t.nf, t.nv, t.root, t.word12))
        for f in t.faces:
            ref = t.by_off.get(f.ref)
            kind = KIND_NAMES[f.kind]
            vga = ("%02x" % sub.colours[f.num]) if f.num < len(sub.colours) else "--"
            extra = (" r=%d" % f.radius) if f.kind in (3, 4) else ""
            print("    f%-3d type %02x %-6s ref f%-3s ega %2d pat %02x vga %s%s  %s"
                  % (f.num, f.type, kind, ref.num if ref else "-", f.col, f.pat, vga, extra, f.idx))
        if t.tree_err:
            print("    tree error:", t.tree_err)
        else:
            for line in tree_str(t.tree):
                print("    " + line)


# --------------------------------------------------------------------------- descriptors
MODEL_TABLE = 0x2E210  # file offset: 106 u16 DS offsets of the model descriptors, PNT-name order


def model_names(assetdir):
    """PNT basenames in the order of the EXE model table (sorted, but BOMB before BMP2)."""
    names = sorted(os.path.basename(f)[:-4].upper() for f in glob.glob(os.path.join(assetdir, "*.PNT")))
    if "BMP2" in names and "BOMB" in names:
        i, j = names.index("BMP2"), names.index("BOMB")
        names[i], names[j] = names[j], names[i]
    return names


def descriptor(name, assetdir, exe):
    """Model descriptor fields: +8 u32 bounding radius*256 (world units), +12 s8 scale shift."""
    names = model_names(assetdir)
    if len(names) != 106 or name.upper() not in names:
        return None
    off = struct.unpack_from("<H", exe, MODEL_TABLE + 2 * names.index(name.upper()))[0]
    D = MAIN_DS + off
    return {"ds": off, "radius": struct.unpack_from("<I", exe, D + 8)[0] / 256.0,
            "shift": struct.unpack_from("<b", exe, D + 12)[0]}


# --------------------------------------------------------------------------- main
def load(path, exe_path):
    p = PNT(path)
    p.desc = None
    if os.path.exists(exe_path):
        exe = load_exe(exe_path)
        find_topology(p, exe)
        p.desc = descriptor(p.name, os.path.dirname(os.path.abspath(path)), exe)
    p.shift = p.desc["shift"] if p.desc else 0
    return p


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default=DEFAULT_EXE)
    ap.add_argument("--palette", default=None)
    ap.add_argument("--lod", type=int, default=None)
    ap.add_argument("--ega", action="store_true")
    ap.add_argument("--sort", action="store_true")
    ap.add_argument("--world", action="store_true", help="OBJ in world units (apply descriptor scale shift)")
    ap.add_argument("--size", type=int, default=384)
    ap.add_argument("--all", nargs=2, metavar=("ASSETDIR", "OUTDIR"))
    ap.add_argument("cmd", nargs="?")
    ap.add_argument("args", nargs="*")
    a = ap.parse_intermixed_args(argv)
    pal_path = a.palette or (os.path.join(a.all[0], "palette.2") if a.all else DEFAULT_PAL)
    pal = load_palette(pal_path)
    if a.all:
        src, dst = a.all
        os.makedirs(dst, exist_ok=True)
        bad = []
        for path in sorted(glob.glob(os.path.join(src, "*.PNT"))):
            p = load(path, a.exe)
            write_obj(p, dst, pal, a.ega, a.world)
            n = sum(1 for s in p.subs if s.topo)
            if n != len(p.subs):
                bad.append(p.name)
            render(p, os.path.join(dst, p.name + ".png"), pal, a.size, a.lod, a.ega, not a.sort)
            print("%-10s subs=%d matched=%d %s" % (p.name, len(p.subs), n,
                                                 " ".join("%dv/%df" % (len(s.verts), s.topo.nf if s.topo else 0)
                                                          for s in p.subs)))
        if bad:
            print("no EXE faces for:", " ".join(bad))
        return 0
    if a.cmd == "info" and len(a.args) == 1:
        info(load(a.args[0], a.exe))
    elif a.cmd == "obj" and len(a.args) == 2:
        print(write_obj(load(a.args[0], a.exe), a.args[1], pal, a.ega, a.world))
    elif a.cmd == "render" and len(a.args) == 2:
        render(load(a.args[0], a.exe), a.args[1], pal, a.size, a.lod, a.ega, not a.sort)
    else:
        ap.print_help()
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
