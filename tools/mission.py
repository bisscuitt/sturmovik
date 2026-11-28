#!/usr/bin/env python3
"""Su-25 Stormovik mission (*.S) report: title, objectives, briefing text, placed objects.

The container is decoded by world.py (docs/formats/world.md).  This tool adds:
  * scenario.bin: the mission list (60-byte records: char name[45], char file[13], u8 0,
    u8 campaign-year mask 1=1991 2=1992 4=1993 0xFF=practice)
  * the trailing blob: 4 x u16 entry offsets (into the blob) followed by data + 8086 code.
    Text (briefings, debriefings) is NUL-terminated, with control bytes: 0x01 paragraph,
    0x05 = insert location name, other < 0x20 bytes printed as {xx}.
  * optional: far calls (9A oo oo ss ss) in the code, via objdump -m i8086.

Usage:  mission.py [--asm] ASSETDIR OUTDIR        writes OUTDIR/<NAME>.txt + summary.md
"""
import argparse
import collections
import glob
import os
import re
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import world  # noqa: E402

YEARS = {1: "1991", 2: "1992", 4: "1993", 0xFF: "practice"}


def read_scenarios(path):
    d = open(path, "rb").read()
    out = []
    for i in range(0, len(d) - 59, 60):
        r = d[i:i + 60]
        name = r[:45].split(b"\0")[0].decode("latin1")
        fn = r[45:58].split(b"\0")[0].decode("latin1")
        out.append({"index": i // 60, "name": name, "file": fn.upper(), "pad": r[58], "years": r[59]})
    return out


def show_text(b):
    s = []
    i = 0
    while i < len(b):
        c = b[i]
        if c == 1:
            s.append("\n\n")
        elif c == 5 and i + 1 < len(b):
            s.append("<LOCATION %d>" % b[i + 1])  # 05 nn: insert location/place name nn
            i += 1
        elif c == 0x0A:
            s.append("\n")
        elif c < 0x20 or c > 0x7E:
            s.append("{%02x}" % c)
        else:
            s.append(chr(c))
        i += 1
    return "".join(s)


def clean(t):
    """Cut a text at the first byte that is not printable / 01 / 0A / 05 nn."""
    i = 0
    while i < len(t):
        c = t[i]
        if c == 5:
            i += 2
            continue
        if not (32 <= c < 127 or c in (1, 0x0A)):
            return t[:i]
        i += 1
    return t


def briefings(blob, e0):
    """Parse entry 0 (copy briefing to a far buffer): either
         mov si,imm16 ... mov cx,imm16 ; rep movsb               (one text)
       or  mov si,cs:[bx+TBL] ... mov cx,cs:[bx+LEN] ; rep movsb  (bx = 2*variant)"""
    code = blob[e0:e0 + 0x40]
    i, j = code.find(b"\x2e\x8b\xb7"), code.find(b"\x2e\x8b\x8f")
    if i >= 0 and j >= 0:
        tbl = struct.unpack_from("<H", code, i + 3)[0]
        ln = struct.unpack_from("<H", code, j + 3)[0]
        n = (ln - tbl) // 2
        return [(struct.unpack_from("<H", blob, tbl + 2 * k)[0], struct.unpack_from("<H", blob, ln + 2 * k)[0])
                for k in range(n)]
    i, j = code.find(b"\xbe"), code.find(b"\xb9")
    if i >= 0 and j >= 0:
        return [(struct.unpack_from("<H", code, i + 1)[0], struct.unpack_from("<H", code, j + 1)[0])]
    return []


def debrief_pool(blob, ents):
    """Text runs between the end (first RETF) of entry 2 and entry 3.  Messages are separated by
    0x07 and/or trailers like 02 06 02 08 02 09 00 (formatting/state codes, not decoded)."""
    e2, e3 = ents[2], ents[3]
    end = blob.find(b"\xcb", e2)
    if end < 0 or end > e3:
        return []
    out = []
    i, start = end + 1, None
    while i <= e3:
        c = blob[i] if i < e3 else 0
        ok = 32 <= c < 127 or c in (1, 0x0A) or (c == 5 and i + 1 < e3)
        if ok and start is None:
            start = i
        if not ok and start is not None:
            t = blob[start:i]
            if sum(32 <= x < 127 for x in t) >= 20 and b" " in t:
                out.append((start, t))
            start = None
        i += 2 if (ok and c == 5) else 1
    return out


def far_calls(code, base):
    """objdump the code region linearly and collect lcall targets (noisy: data is mixed in)."""
    with tempfile.NamedTemporaryFile(suffix=".bin", delete=False) as f:
        f.write(code)
        tmp = f.name
    try:
        r = subprocess.run(["objdump", "-D", "-b", "binary", "-m", "i8086", "--adjust-vma=%#x" % base, tmp],
                           capture_output=True, text=True)
    finally:
        os.unlink(tmp)
    calls = collections.Counter()
    for line in r.stdout.splitlines():
        m = re.search(r"\t(l?call)\s+(.*)$", line)
        if m:
            calls["%s %s" % (m.group(1), m.group(2).strip())] += 1
    return calls


def report(w, scen, asm=False):
    L = []
    title = next((a[0] for _, n, a in w.cmds if n == "title"), "?")
    L.append("%s  title %r" % (w.name, title))
    if scen:
        L.append("scenario.bin #%d: %r  campaign %s (mask %#04x)" % (scen["index"], scen["name"],
                                                                      YEARS.get(scen["years"], "?"), scen["years"]))
    var = [a[0] for _, n, a in w.cmds if n == "variant_pick"]
    if var:
        L.append("random variants: %d (objects tagged 'variant' exist only in the picked one)" % var[0])
    L.append("commands: " + ", ".join("%s%s" % (n, a if a else "") for _, n, a in w.cmds if n != "title"))
    # objectives
    targets = collections.Counter()
    wps = []
    for o in w.objects:
        if o["attrs"].get("target"):
            targets[world.TYPES.get(o["type"], (None, None, "?"))[2] or world.tname(o["type"])] += 1
        if o["type"] == 0x28 and o["text"] not in ("TAKEOFF", "LANDING"):
            wps.append(o["text"])
    L.append("objective waypoints: %s" % (", ".join(dict.fromkeys(wps)) or "-"))
    L.append("targets (attr 0x85): %s" % (", ".join("%s x%d" % kv for kv in targets.items()) or "-"))
    L.append("")
    L.append("== objects")
    for o, p in w.resolved():
        a = dict(o["attrs"])
        if "script" in a:
            a["script"] = a["script"].hex()
        if p is not None:
            where = "(%d, %d, %d)" % p
        elif "loc_class" in o:
            where = "random location type %d" % o["loc_class"]
        elif "rel_idx" in o:
            where = "slot %d + %s" % (o["rel_idx"], o["rel"])
        elif o.get("mode") == 5:
            where = "start + %s" % (o["rel"],)
        else:
            where = "prev + %s" % (o.get("rel"),)
        k = world.TYPES.get(o["type"], (None, None, None))
        nm = k[2] or k[1] or "type%02x" % o["type"]
        L.append("  %02x %-18s %-34s %s%s" % (o["type"], nm, where, a or "",
                                              (" %r" % o["text"]) if o["text"] else ""))
    # blob
    for off, b in w.blobs:
        if len(b) < 8:
            continue
        ents = struct.unpack_from("<4H", b, 0)
        code0 = min(ents)
        L.append("")
        L.append("== trailer blob @%#x, %d bytes; entry offsets %s (code from %#x)"
                 % (off, len(b), " ".join("%#x" % e for e in ents), code0))
        L.append("   entry 0 (copy briefing #variant to a far buffer), 1 and 2 (small handlers that set"
                 " state bytes at cs:000A..), 3 (main mission logic).  Saved DS at cs:0008.")
        bs = briefings(b, ents[0])
        for i, (o, n) in enumerate(bs):
            L.append("")
            L.append("-- briefing %d @%#x (%d bytes)" % (i, o, n))
            L.append(show_text(clean(b[o:o + n])))
        for i, (o, t) in enumerate(debrief_pool(b, ents)):
            L.append("")
            L.append("-- debriefing/message %d @%#x (text pool before entry 3)" % (i, o))
            L.append(show_text(t))
        if asm:
            calls = far_calls(b[code0:], code0)
            L.append("")
            L.append("-- call instructions in the code (objdump -m i8086 linear from %#x): %s" % (
                code0, ", ".join("%s x%d" % kv for kv in calls.items()) or "none - the overlay is "
                "self-contained (entries switch DS=CS and return with RETF)"))
    return "\n".join(L) + "\n", title, targets, wps, var


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--asm", action="store_true", help="list far calls via objdump")
    ap.add_argument("assetdir")
    ap.add_argument("outdir")
    a = ap.parse_args(argv)
    os.makedirs(a.outdir, exist_ok=True)
    scens = {s["file"]: s for s in read_scenarios(os.path.join(a.assetdir, "scenario.bin"))}
    rows = []
    for f in sorted(glob.glob(os.path.join(a.assetdir, "*.S"))):
        w = world.World(f)
        sc = scens.get(os.path.basename(f).upper())
        txt, title, targets, wps, var = report(w, sc, a.asm)
        out = os.path.join(a.outdir, os.path.splitext(os.path.basename(f))[0] + ".txt")
        open(out, "w").write(txt)
        rows.append((sc["index"] if sc else 99, sc, os.path.basename(f), title, targets, wps, var))
    rows.sort(key=lambda r: r[0])
    md = ["| # | mission (scenario.bin) | file | campaign | in-game title | variants | targets (attr 0x85) | waypoints |",
          "|---|---|---|---|---|---|---|---|"]
    for idx, sc, fn, title, targets, wps, var in rows:
        md.append("| %s | %s | `%s` | %s | %s | %s | %s | %s |" % (
            idx, sc["name"] if sc else "?", fn, YEARS.get(sc["years"], "?") if sc else "?", title,
            var[0] if var else "-", ", ".join("%s ×%d" % kv for kv in targets.items()) or "–",
            ", ".join(dict.fromkeys(wps)) or "–"))
    open(os.path.join(a.outdir, "summary.md"), "w").write("\n".join(md) + "\n")
    print("\n".join(md))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
