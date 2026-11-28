#!/usr/bin/env python3
"""Su-25 Stormovik (EA, 1990) world / mission container decoder (*.w campaign worlds, *.S missions).

Both share one container, parsed by the game in FUN_1068_81d2 (see docs/formats/world.md):
    u16 0x6319, u16 0x0620 magic | location table | name table | object/command stream | blobs

Usage:
    world.py dump  FILE                 structure dump
    world.py map   FILE OUT.png         top-down map (objects coloured by kind, labels)
    world.py --all ASSETDIR OUTDIR      dump+map for 199x.w, dump for *.S
Options: --size N (map size, default 1024), --pnt (draw RIVER/ROAD/... footprints from the PNT
         files in ASSETDIR, default on), --ref PNG (paste a reference picture beside the map).
"""
import argparse
import glob
import math
import os
import struct
import sys

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

MAGIC = (0x6319, 0x0620)

# Object type byte -> (kind, model, display name).  From the EXE table at seg 0x3b78:0002
# (file 0x2DAC2, 3 bytes per type: u8 kind, u16 ptr).  kind 0 = object class (DS ptr to
# {u16 model descriptor, u16 ?, u16 name}), 1 = static scenery model descriptor, 2 = special.
TYPES = {
    0x00: ("special", None, "PLAYER START"), 0x01: ("special", None, "LANDING POINT"),
    0x02: ("special", None, "(no object)"),
    0x03: ("class", "A10", "A-10 THUNDERBOLT"), 0x04: ("class", "APACHE", "AH-64 APACHE"),
    0x05: ("class", "BLACK", "UH-60 BLACKHAWK"), 0x06: ("class", "BMP2", "BMP-2"),
    0x07: ("class", "BRDM", "BRDM-2"), 0x08: ("class", "BRIDGE", "BRIDGE"),
    0x09: ("class", "BTR70", "BTR-70"), 0x0A: ("class", "BUNKER", "BUNKER"),
    0x0B: ("scenery", "CAMP", None), 0x0C: ("scenery", "CANOPY", None), 0x0D: ("scenery", "CITY", None),
    0x0E: ("class", "RADAR", "COMMAND VEHICLE"), 0x0F: ("special", None, "PLACE LABEL"),
    0x10: ("class", "F117", "F-117 STEALTH"), 0x11: ("class", "F16", "F-16 FALCON"),
    0x12: ("class", "FACTORY", "FACTORY"), 0x13: ("scenery", "FOREST", None),
    0x14: ("scenery", "RUNWAY", None), 0x15: ("special", None, "?15"),
    0x16: ("class", "MANG", "MAN"), 0x17: ("scenery", "HAMMER", None),
    0x18: ("class", "HANGAR", "HANGAR"), 0x19: ("scenery", "HILL1", None),
    0x1A: ("scenery", "HILL2", None), 0x1B: ("scenery", "HILL3", None), 0x1C: ("scenery", "HILL4", None),
    0x1D: ("class", "HOKUM", "KA-34 URAGAN"), 0x1E: ("class", "HOOCH", "SHACK"),
    0x1F: ("class", "HOUSE1", "HOUSE"), 0x20: ("class", "HOUSE2", "HOUSE"),
    0x21: ("class", "HOUSE3", "HOUSE"), 0x22: ("class", "HOUSE4", "HOUSE"),
    0x23: ("class", "HOUSE5", "HOUSE"), 0x24: ("class", "HOUSE6", "OFFICES"),
    0x25: ("class", "HOUSE7", "APARTMENTS"), 0x26: ("class", "KA27", "KA-27 BOORAN"),
    0x27: ("class", "KC135", "AWACS"), 0x28: ("special", None, "WAYPOINT/STRING"),
    0x29: ("class", "M1", "M-1 ABRAMS"), 0x2A: ("class", "M113", "M-113"),
    0x2B: ("class", "M2", "M-2 BRADLEY"), 0x2C: ("class", "MANG", "MAN WITH AK-47"),
    0x2D: ("class", "KNEEL", "FIM-43 REDEYE"), 0x2E: ("class", "KNEEL", "FIM-92A STINGER"),
    0x2F: ("class", "MIG27", "MIG-27 ASAH"), 0x30: ("class", "MIG29", "MIG-29 STREKAYEA"),
    0x31: ("class", "TOWER", "CONTROL TOWER"), 0x32: ("scenery", "OIL", None),
    0x33: ("class", "OILGAS", "OIL TANK"), 0x34: ("class", "MAN", "PILOT"),
    0x35: ("scenery", "POOL", None), 0x36: ("class", "RADAR", "RADAR VEHICLE"),
    0x37: ("scenery", "RIVER", None), 0x38: ("scenery", "ROAD", None),
    0x39: ("class", "S23", "S-23"), 0x3A: ("class", "S60", "S-60"),
    0x3B: ("scenery", "SICKLE", None), 0x3C: ("scenery", "SQUARE1", None),
    0x3D: ("class", "SU25", "SU-25 STORMOVIK"), 0x3E: ("class", "T80", "T-80"),
    0x3F: ("scenery", "TOWN", None), 0x40: ("scenery", "TREE1", None), 0x41: ("scenery", "TREE2", None),
    0x42: ("class", "TRUCK", "TRUCK"), 0x43: ("special", None, "MARKER/STRING"),
    0x4A: ("special", None, "?4A"),
    0x4B: ("class", "OILBASE", "LNG GAS TANK"), 0x4C: ("class", "DUMP", "AMMO DUMP"),
    0x4D: ("class", "BARGE", "BARGE"), 0x4E: ("class", "KC135", "IL-86 AVTABOOSE"),
    0x4F: ("class", "BRDM", "SA-9 STRELLA SAM"), 0x50: ("class", "SHIP", "CARGO SHIP"),
    0x51: ("class", "HOUSE6", "BANK"),
}

# Top-level commands (byte < 0x80 is an object type).  name, payload
CMDS = {0x80: "path", 0x81: "skip1", 0x82: "set_e590", 0x83: "variant_count", 0x84: "variant_pick",
        0x85: "populate_locations", 0x86: "skip1", 0x87: "title", 0x88: "view4", 0x89: "flag_e31f=0",
        0x8A: "flag_e5d4", 0x8B: "flag_e385"}

# per-object attribute bytes before the position mode
# 0x85 sets object flag bit 2 and marks mission targets (TANKS: the 4 tanks to destroy, not the
# difficulty-gated escorts); 0x86 registers the object in mission slot n (FUN_1068_77c9) - slot 0
# is the anchor that position mode 6 offsets from, and the mission code refers to slots.
ATTRS = {0x80: "heading", 0x82: "only_if_e627==0", 0x83: "only_if_e627<3", 0x84: "variant",
         0x85: "target", 0x86: "slot", 0x87: "flag_b6", 0x88: "name", 0x89: "script",
         0x8A: "flag_38", 0x8B: "flag_26"}


class Reader:
    def __init__(self, data, pos=0):
        self.d, self.p = data, pos

    def u8(self):
        v = self.d[self.p]
        self.p += 1
        return v

    def s8(self):
        v = self.u8()
        return v - 256 if v & 0x80 else v

    def u16(self):
        v = struct.unpack_from("<H", self.d, self.p)[0]
        self.p += 2
        return v

    def s24(self):
        b = self.d[self.p:self.p + 3]
        self.p += 3
        v = b[0] | b[1] << 8 | b[2] << 16
        return v - (1 << 24) if v & 0x800000 else v

    def cstr(self):
        e = self.d.index(b"\0", self.p)
        s = self.d[self.p:e].decode("latin1")
        self.p = e + 1
        return s

    def blob(self, n):
        b = self.d[self.p:self.p + n]
        self.p += n
        return b


class World:
    def __init__(self, path):
        self.path = path
        self.name = os.path.basename(path)
        d = open(path, "rb").read()
        self.data = d
        r = Reader(d)
        m = (r.u16(), r.u16())
        if m != MAGIC:
            raise ValueError("%s: bad magic %04x %04x" % (path, *m))
        # ---- locations
        self.nloc = r.u16()
        self.locations = []
        while True:
            t = r.u8()
            if t == 0xFF:
                break
            if t >= 9:
                raise ValueError("bad location type %#x at %#x" % (t, r.p - 1))
            x, z = r.s24(), r.s24()
            b = r.u8() if 0 < t < 8 else None
            self.locations.append((t, x, z, b))
        # ---- names
        self.nnames, self.names_bytes = r.u16(), r.u16()
        self.names = [r.cstr() for _ in range(self.nnames)]
        # ---- command / object stream
        self.cmds = []      # (offset, name, args)
        self.objects = []   # dicts
        start = r.u8()
        if start != 0xFF:
            raise ValueError("expected 0xFF before object stream, got %#x" % start)
        self.variants = 0
        while True:
            off = r.p
            op = r.u8()
            if op == 0xFF:
                break
            if op >= 0x80:
                self._cmd(r, op, off)
                continue
            self.objects.append(self._object(r, op, off))
        # ---- trailing blobs
        self.blobs = []
        while r.p < len(d):
            off = r.p
            c = r.u8()
            if c == 0xFF:
                break
            if c == 0:
                n = r.u16()
                self.blobs.append((off, r.blob(n)))
            else:
                self.blobs.append((off, bytes([c])))  # ignored by the game
        self.end = r.p

    def _cmd(self, r, op, off):
        name = CMDS.get(op, "?%02x" % op)
        if op in (0x81, 0x82, 0x84, 0x86):
            args = [r.u8()]
        elif op == 0x83:
            args = [r.u8()]
            self.variants = args[0]
        elif op == 0x87:
            args = [r.cstr()]
        elif op == 0x88:
            args = [r.s24() for _ in range(4)]
        elif op == 0x80:
            # FUN_1068_8dac: u8 a, u8 b, u8 nseg, u8 npts(<0x15), u16, npts*(s24,s24),
            #                nseg*(u16, s8 n, |n| bytes)
            a, b, nseg, npts = r.u8(), r.u8(), r.u8(), r.u8()
            w = r.u16()
            pts = [(r.s24(), r.s24()) for _ in range(npts)]
            segs = []
            for _ in range(nseg):
                v = r.u16()
                n = r.s8()
                segs.append((v, n, r.blob(abs(n))))
            args = [a, b, w, pts, segs]
        elif op in (0x85, 0x89, 0x8A, 0x8B):
            args = []
        else:
            raise ValueError("%s: unknown command %#x at %#x" % (self.name, op, off))
        self.cmds.append((off, name, args))

    def _object(self, r, t, off):
        o = {"off": off, "type": t, "attrs": {}, "text": None}
        if t == 0x43:
            o["text_arg"] = r.u8()
            o["text"] = r.cstr()
        elif t == 0x28:
            o["text"] = r.cstr()
        while True:
            a = r.u8()
            if a >= 0x80:
                key = ATTRS.get(a)
                if key is None:
                    raise ValueError("%s: bad attribute %#x at %#x" % (self.name, a, r.p - 1))
                if a == 0x80:
                    o["attrs"][key] = r.u16()
                elif a in (0x84, 0x86, 0x88):
                    o["attrs"][key] = r.u8()
                elif a == 0x89:
                    n = r.u16()
                    o["attrs"][key] = r.blob(n)
                else:
                    o["attrs"][key] = True
                continue
            o["mode"] = a
            if a == 0:
                o["pos"] = (r.s24(), r.s24(), r.s24())
            elif a == 1:
                x, z = r.s24(), r.s24()
                o["pos"] = (x, 0, z)
            elif a == 2:
                o["loc_class"] = r.u8()
            elif a == 3:
                o["choices"] = [(r.s24(), r.s24(), r.s24()) for _ in range(3 * self.variants)]
            elif a in (4, 5):
                o["rel"] = (r.s24(), r.s24(), r.s24())
            elif a == 6:
                o["rel_idx"] = r.u8()
                o["rel"] = (r.s24(), r.s24(), r.s24())
            else:
                raise ValueError("%s: bad position mode %#x at %#x" % (self.name, a, r.p - 1))
            return o

    # resolve absolute positions where possible (mode 4 = relative to previous object)
    def resolved(self):
        prev = None
        out = []
        for o in self.objects:
            p = o.get("pos")
            if p is None and o.get("mode") == 4 and prev is not None:
                p = tuple(a + b for a, b in zip(prev, o["rel"]))
            if p is not None:
                prev = p
            out.append((o, p))
        return out


def tname(t):
    k = TYPES.get(t)
    if not k:
        return "type%02x" % t
    return k[1] or k[2]


def dump(w):
    print("%s: %d bytes, %d locations (header says %d), %d names, %d objects, %d cmds, %d blobs, end %#x"
          % (w.name, len(w.data), len(w.locations), w.nloc, len(w.names), len(w.objects),
             len(w.cmds), len(w.blobs), w.end))
    print("-- locations (type, x, z, name)")
    for i, (t, x, z, b) in enumerate(w.locations):
        nm = w.names[b] if b is not None and b < len(w.names) else ""
        print("  L%-3d t%d %8d %8d  %s" % (i, t, x, z, ("%d:%s" % (b, nm)) if b is not None else ""))
    print("-- names")
    print("  " + " | ".join("%d:%s" % (i, n) for i, n in enumerate(w.names) if n))
    print("-- commands")
    for off, name, args in w.cmds:
        if name == "path":
            a, b, wv, pts, segs = args
            print("  %#06x %s a=%d b=%d w=%#x pts=%s segs=%s" % (off, name, a, b, wv, pts,
                                                              [(v, n, s.hex()) for v, n, s in segs]))
        else:
            print("  %#06x %s %s" % (off, name, args))
    print("-- objects")
    for o, p in w.resolved():
        attrs = {k: (("<%d bytes>" % len(v)) if isinstance(v, bytes) else v) for k, v in o["attrs"].items()}
        if "name" in attrs and attrs["name"] < len(w.names):
            attrs["name"] = "%d:%s" % (attrs["name"], w.names[attrs["name"]])
        if p is not None:
            where = p
        elif "loc_class" in o:
            where = "random location of type %d" % o["loc_class"]
        elif "rel_idx" in o:
            where = "slot %d + %s" % (o["rel_idx"], o["rel"])
        elif o.get("mode") == 5:
            where = "player start + %s" % (o["rel"],)
        else:
            where = o.get("choices") or o.get("rel")
        print("  %#06x %02x %-16s mode %s %s %s%s" % (o["off"], o["type"], tname(o["type"]), o.get("mode"),
                                                     where, attrs or "", (" %r" % o["text"]) if o["text"] else ""))
    for off, b in w.blobs:
        print("-- blob @%#x %d bytes: %s" % (off, len(b), b[:24].hex()))


# --------------------------------------------------------------------------- map
STYLE = {  # model -> colour, marker size (world units for footprint-less ones)
    "TOWN": ((230, 60, 60), "town"), "CITY": ((230, 60, 60), "town"), "SQUARE1": ((230, 60, 60), "town"),
    "FOREST": ((40, 140, 40), "forest"), "TREE1": ((70, 190, 70), 2), "TREE2": ((70, 190, 70), 2),
    "HILL1": ((150, 120, 70), "hill"), "HILL2": ((150, 120, 70), "hill"), "HILL3": ((150, 120, 70), "hill"),
    "HILL4": ((150, 120, 70), "hill"), "POOL": ((60, 90, 230), "pool"), "RUNWAY": ((200, 200, 200), "runway"),
}
CLASS_COL = {
    "house": (245, 220, 120), "air": (90, 200, 255), "armor": (255, 140, 40), "infantry": (255, 100, 200),
    "aaa": (255, 60, 60), "struct": (230, 230, 230), "ship": (120, 120, 255),
}


def class_group(model, label):
    if model is None:
        return None
    if model.startswith("HOUSE") or model in ("HOOCH",):
        return "house"
    if model in ("A10", "APACHE", "BLACK", "F117", "F16", "HOKUM", "KA27", "KC135", "MIG27", "MIG29", "SU25"):
        return "air"
    if model in ("BMP2", "BRDM", "BTR70", "M1", "M113", "M2", "T80", "TRUCK", "RADAR"):
        return "aaa" if label and "SAM" in label else "armor"
    if model in ("MAN", "MANG", "KNEEL"):
        return "infantry"
    if model in ("S23", "S60"):
        return "aaa"
    if model in ("BARGE", "SHIP"):
        return "ship"
    return "struct"


def model_shifts(assetdir, exe_path):
    """Per-model world scale exponent (descriptor +12), via pnt.descriptor."""
    import pnt
    exe = pnt.load_exe(exe_path)
    return {n: pnt.descriptor(n, assetdir, exe)["shift"] for n in pnt.model_names(assetdir)}


def load_footprints(assetdir):
    """2-D outlines (x, z) of scenery models in world units, from the PNT + EXE faces."""
    fp = {}
    try:
        import pnt
    except ImportError:
        return fp
    shifts = model_shifts(assetdir, pnt.DEFAULT_EXE)
    for m in ("RIVER", "ROAD", "FOREST", "TOWN", "CITY", "POOL", "RUNWAY", "HILL1", "HILL2", "HILL3", "HILL4",
              "SQUARE1", "TREE1", "TREE2"):
        path = os.path.join(assetdir, m + ".PNT")
        if not os.path.exists(path):
            continue
        p = pnt.load(path, pnt.DEFAULT_EXE)
        sub = p.subs[-1]
        prims = []
        if sub.topo:
            for f in sub.topo.faces:
                if f.type == 0x08:
                    continue
                k = 2.0 ** shifts.get(m, 0)
                pts = [(sub.verts[i][0] * k, sub.verts[i][2] * k) for i in f.idx]
                prims.append((f.kind, pts))
        fp[m] = (prims, p.flags)
    return fp


def rot(pt, heading):
    # heading u16, 2880 per revolution (1/8 degree; values 16..2864, mostly 720/1440/2160).
    # Sign chosen empirically: with this convention RIVER/ROAD segments (model axis +z) line up
    # with their neighbours (|cos| 0.86-0.92 vs 0.61-0.66 for the opposite sign).  In map terms
    # (+x east, +z north) a positive heading turns the model's +z axis towards west.
    a = -heading * 2 * math.pi / 2880.0
    c, s = math.cos(a), math.sin(a)
    x, z = pt
    return (x * c + z * s, -x * s + z * c)


def render_map(w, out_png, size=1024, footprints=None, ref=None, extent=None):
    objs = [(o, p) for o, p in w.resolved() if p is not None]
    xs = [p[0] for _, p in objs] + [x for _, x, _, _ in w.locations]
    zs = [p[2] for _, p in objs] + [z for _, _, z, _ in w.locations]
    if extent is None:
        extent = (-8000, 0x40000 + 8000, -8000, 0x40000 + 8000)
    x0, x1, z0, z1 = extent
    offmap = [(o, p) for o, p in objs if not (x0 <= p[0] <= x1 and z0 <= p[2] <= z1)]
    objs = [(o, p) for o, p in objs if (o, p) not in offmap]
    span = max(x1 - x0, z1 - z0) * 1.02
    pad = 30
    S = size - 2 * pad
    img = Image.new("RGB", (size + (420 if ref else 0), size), (34, 74, 34))
    dr = ImageDraw.Draw(img)
    try:
        font = ImageFont.truetype("DejaVuSans.ttf", 11)
        bfont = ImageFont.truetype("DejaVuSans-Bold.ttf", 14)
    except OSError:
        font = bfont = ImageFont.load_default()

    def P(x, z):  # world -> pixel; +z is north (up), +x east (right) - assumed
        return (pad + (x - x0) / span * S, pad + (1 - (z - z0) / span) * S)

    # world bounds 0..0x40000
    dr.rectangle([P(0, 0x40000), P(0x40000, 0)], outline=(20, 50, 20))
    scale = S / span
    fps = footprints or {}
    # layer order: hills, forests, pools, rivers/roads, towns, runways, objects, labels
    order = ["HILL1", "HILL2", "HILL3", "HILL4", "FOREST", "POOL", "RIVER", "ROAD", "TOWN", "CITY", "SQUARE1",
             "RUNWAY"]
    for layer in order:
        for o, p in objs:
            m = (TYPES.get(o["type"]) or (None, None, None))[1]
            if m != layer:
                continue
            h = o["attrs"].get("heading", 0)
            col = STYLE.get(m, ((200, 200, 200), 3))[0]
            if layer == "RIVER":
                col = (70, 110, 240)
            if layer == "ROAD":
                col = (25, 25, 25)
            prims = fps.get(m, ([], 0))[0]
            for kind, pts in prims:
                q = [P(p[0] + a, p[2] + b) for a, b in (rot(pt, h) for pt in pts)]
                if kind == 0 and len(q) >= 3:
                    dr.polygon(q, fill=col)
                elif kind == 1 and len(q) == 2:
                    wdt = 4 if layer == "RIVER" else 2
                    dr.line(q, fill=col, width=wdt)
            if not prims:
                x, y = P(p[0], p[2])
                dr.ellipse([x - 3, y - 3, x + 3, y + 3], fill=col)
    counts = {}
    for o, p in objs:
        t = o["type"]
        kind, m, label = TYPES.get(t, ("?", None, None))
        if m in order:
            continue
        x, y = P(p[0], p[2])
        if m in ("TREE1", "TREE2"):
            dr.ellipse([x - 2, y - 2, x + 2, y + 2], fill=(90, 210, 90))
            continue
        if kind == "special":
            if t == 0x0F:
                nm = o["attrs"].get("name")
                txt = w.names[nm] if nm is not None and nm < len(w.names) else "?"
                dr.text((x + 3, y - 6), txt, fill=(255, 255, 255), font=font)
                dr.rectangle([x - 2, y - 2, x + 2, y + 2], fill=(255, 255, 255))
            else:
                dr.line([x - 5, y - 5, x + 5, y + 5], fill=(255, 0, 255), width=2)
                dr.line([x - 5, y + 5, x + 5, y - 5], fill=(255, 0, 255), width=2)
            continue
        g = class_group(m, label)
        col = CLASS_COL.get(g, (255, 255, 255))
        r = 2 if g == "house" else 3
        dr.rectangle([x - r, y - r, x + r, y + r], fill=col, outline=(0, 0, 0))
        counts[label or m] = counts.get(label or m, 0) + 1
    # locations (random-placement anchors), coloured by location type
    LOC_COL = {1: (255, 255, 0), 2: (255, 160, 0), 5: (0, 255, 255), 6: (120, 220, 255), 7: (255, 120, 255)}
    groups = {}
    for t, x, z, b in w.locations:
        px, py = P(x, z)
        c = LOC_COL.get(t, (255, 255, 255))
        dr.ellipse([px - 4, py - 4, px + 4, py + 4], outline=c)
        if b is not None and b < len(w.names) and w.names[b]:
            groups.setdefault(w.names[b], []).append((px, py, t))
    for nm, pts in groups.items():
        px = sum(p[0] for p in pts) / len(pts)
        py = max(p[1] for p in pts)
        c = (120, 220, 255) if any(p[2] == 6 for p in pts) else (255, 255, 255)
        tw = dr.textlength(nm, font=bfont)
        dr.text((px - tw / 2, py + 6), nm, fill=c, font=bfont, stroke_width=2, stroke_fill=(0, 0, 0))
    title = "%s  (%d objects on map, %d off map, %d locations)" % (w.name, len(objs), len(offmap),
                                                                   len(w.locations))
    dr.text((pad, 6), title, fill=(255, 255, 255), font=bfont)
    # scale bar: 32768 units
    bx, by = pad, size - 14
    dr.line([bx, by, bx + 32768 * scale, by], fill=(255, 255, 255), width=2)
    dr.text((bx + 32768 * scale + 4, by - 7), "32768 units (~10 km?)", fill=(255, 255, 255), font=font)
    if ref:
        lx = size + 10
        ry = 40
        im = Image.open(ref).convert("RGB")
        im = im.resize((400, 250), Image.NEAREST)
        img.paste(im, (lx, ry))
        dr.text((lx, ry - 18), "reference: " + os.path.basename(ref), fill=(255, 255, 255), font=font)
        ly = ry + 270
        legend = [("house", "houses/offices"), ("air", "aircraft/helicopters"), ("armor", "armour/vehicles"),
                  ("aaa", "AAA / SAM"), ("infantry", "infantry"), ("ship", "ships"), ("struct", "structures")]
        for g, txt in legend:
            dr.rectangle([lx, ly, lx + 8, ly + 8], fill=CLASS_COL[g])
            dr.text((lx + 14, ly - 2), txt, fill=(255, 255, 255), font=font)
            ly += 16
        for col, txt in (((70, 110, 240), "river"), ((25, 25, 25), "road"), ((230, 60, 60), "town/city"),
                         ((40, 140, 40), "forest"), ((150, 120, 70), "hill"), ((60, 90, 230), "pool"),
                         ((255, 255, 0), "location t1 (town)"), ((255, 160, 0), "location t2"),
                         ((0, 255, 255), "location t5"), ((120, 220, 255), "location t6 (airbase)"),
                         ((255, 120, 255), "location t7"), ((255, 255, 255), "place label (type 0x0F)")):
            dr.rectangle([lx, ly, lx + 8, ly + 8], fill=col)
            dr.text((lx + 14, ly - 2), txt, fill=(255, 255, 255), font=font)
            ly += 16
        ly += 8
        for k, v in sorted(counts.items(), key=lambda kv: -kv[1])[:28]:
            dr.text((lx, ly), "%4d  %s" % (v, k), fill=(220, 220, 220), font=font)
            ly += 13
    img.save(out_png)


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--all", nargs=2, metavar=("ASSETDIR", "OUTDIR"))
    ap.add_argument("--size", type=int, default=1024)
    ap.add_argument("--ref", default=None)
    ap.add_argument("--assets", default=os.path.join(os.path.dirname(HERE), "build", "assets"))
    ap.add_argument("cmd", nargs="?")
    ap.add_argument("args", nargs="*")
    a = ap.parse_intermixed_args(argv)
    if a.all:
        src, dst = a.all
        os.makedirs(dst, exist_ok=True)
        fps = load_footprints(src)
        pngdir = os.path.join(os.path.dirname(os.path.abspath(src)), "png")
        files = sorted(glob.glob(os.path.join(src, "*.w"))) + sorted(glob.glob(os.path.join(src, "*.S")))
        for f in files:
            w = World(f)
            base = os.path.basename(f)
            with open(os.path.join(dst, base + ".txt"), "w") as out:
                old = sys.stdout
                sys.stdout = out
                try:
                    dump(w)
                finally:
                    sys.stdout = old
            ref = os.path.join(pngdir, os.path.splitext(base)[0] + "_2.png")
            render_map(w, os.path.join(dst, base + ".png"), a.size, fps, ref if os.path.exists(ref) else None)
            print("%-12s locs=%3d names=%3d objects=%4d cmds=%2d blobs=%s" % (
                base, len(w.locations), len(w.names), len(w.objects), len(w.cmds), [len(b) for _, b in w.blobs]))
        return 0
    if a.cmd == "dump" and len(a.args) == 1:
        dump(World(a.args[0]))
    elif a.cmd == "map" and len(a.args) == 2:
        render_map(World(a.args[0]), a.args[1], a.size, load_footprints(a.assets), a.ref)
    else:
        ap.print_help()
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
