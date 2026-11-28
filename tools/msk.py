#!/usr/bin/env python3
"""Cockpit 1-bpp masks (*.MSK) for Su-25 Stormovik (EA, 1990).  See docs/formats/msk.md.

MSK files have no header: rows of ceil(w/8) bytes, MSB = leftmost pixel.  Width, height
and screen position come from tables in the EXE (reproduced in LAYOUT below).

Usage: msk.py png  IN.MSK OUT.png [--size WxH]     (size defaults from LAYOUT by filename)
       msk.py sheet ASSETDIR OUT.png               all masks, scaled, labelled
       msk.py overlay COCKPIT.png ASSETDIR OUT.png  rectangles + masks drawn over cp_frg2
"""
import argparse
import os

from PIL import Image, ImageDraw

# name: (x, y, w, h)  -- from DGROUP 0x2d7a (0x17-byte records, 16 entries, flag bit0 = has mask)
# and the three gauge windows set up in FUN_1068_c6aa.  BULLETM matches BULLET.PIC (96x38).
LAYOUT = {
    "FRG_M2":  (48, 104, 48, 12),
    "FRG_M1":  (0, 116, 48, 16),
    "FRG_M3A": (232, 105, 48, 13),
    "FRG_M3B": (280, 118, 48, 13),
    "FRG_M4A": (0, 7, 16, 48),
    "FRG_M4B": (16, 0, 16, 31),
    "FRG_M4C": (32, 0, 32, 14),
    "FRG_M5A": (304, 8, 16, 46),
    "FRG_M5B": (288, 0, 16, 29),
    "FRG_M5C": (256, 0, 32, 13),
    "CMP_FRG": (272, 175, 48, 17),
    "RWR_FRG": (208, 158, 64, 38),
    "HZ_FRG":  (64, 126, 32, 26),
    "BULLETM": (None, None, 96, 38),
}
# Unmasked rectangles in the same table (flags 0x0/0x2/0x4): saved/restored whole.
PLAIN_RECTS = [(88, 104, 128, 27), (216, 104, 16, 19), (48, 116, 48, 16), (232, 118, 48, 5),
               (256, 123, 24, 8), (216, 123, 48, 10)]


def decode(data: bytes, w: int, h: int):
    stride = (w + 7) // 8
    if len(data) != stride * h:
        raise ValueError(f"size {len(data)} != {stride}*{h}")
    return [[(data[y * stride + (x >> 3)] >> (7 - (x & 7))) & 1 for x in range(w)] for y in range(h)]


def to_image(bits):
    h, w = len(bits), len(bits[0])
    img = Image.new("L", (w, h))
    img.putdata([255 if b else 0 for row in bits for b in row])
    return img


def load(path):
    name = os.path.splitext(os.path.basename(path))[0].upper()
    x, y, w, h = LAYOUT[name]
    return name, (x, y), to_image(decode(open(path, "rb").read(), w, h))


def find(assets, name):
    for f in os.listdir(assets):
        if f.upper() == name + ".MSK":
            return os.path.join(assets, f)
    raise FileNotFoundError(name)


def sheet(assets, out, scale=4):
    tiles = []
    for name in LAYOUT:
        _, _, img = load(find(assets, name))
        img = img.resize((img.width * scale, img.height * scale), Image.NEAREST).convert("RGB")
        t = Image.new("RGB", (img.width + 8, img.height + 20), (40, 40, 48))
        t.paste(img, (4, 16))
        ImageDraw.Draw(t).text((4, 2), f"{name} {LAYOUT[name][2]}x{LAYOUT[name][3]}", fill=(255, 255, 120))
        tiles.append(t)
    W = 1100
    rows, row, x = [], [], 0
    for t in tiles:
        if x + t.width > W and row:
            rows.append(row); row, x = [], 0
        row.append(t); x += t.width + 6
    rows.append(row)
    H = sum(max(t.height for t in r) + 6 for r in rows)
    img = Image.new("RGB", (W, H), (24, 24, 30))
    y = 0
    for r in rows:
        x = 0
        for t in r:
            img.paste(t, (x, y)); x += t.width + 6
        y += max(t.height for t in r) + 6
    img.save(out)


def overlay(cockpit, assets, out, scale=3):
    base = Image.open(cockpit).convert("RGB")
    over = base.copy()
    for name, (x, y, w, h) in LAYOUT.items():
        if x is None:
            continue
        _, _, m = load(find(assets, name))
        # mask bit 0 -> outside world shows through (tinted magenta here)
        clear = Image.eval(m, lambda v: 255 - v)
        over.paste((255, 0, 255), (x, y), clear)
    img = Image.blend(base, over, 0.6).resize((320 * scale, 200 * scale), Image.NEAREST)
    d = ImageDraw.Draw(img)
    for name, (x, y, w, h) in LAYOUT.items():
        if x is None:
            continue
        d.rectangle([x * scale, y * scale, (x + w) * scale - 1, (y + h) * scale - 1], outline=(255, 255, 0))
        d.text((x * scale + 2, y * scale + 2), name, fill=(255, 255, 0))
    for (x, y, w, h) in PLAIN_RECTS:
        d.rectangle([x * scale, y * scale, (x + w) * scale - 1, (y + h) * scale - 1], outline=(0, 255, 255))
    img.save(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["png", "sheet", "overlay"])
    ap.add_argument("args", nargs="+")
    ap.add_argument("--size")
    a = ap.parse_args()
    if a.cmd == "png":
        if a.size:
            w, h = map(int, a.size.lower().split("x"))
            img = to_image(decode(open(a.args[0], "rb").read(), w, h))
        else:
            img = load(a.args[0])[2]
        img.save(a.args[1])
    elif a.cmd == "sheet":
        sheet(a.args[0], a.args[1])
    else:
        overlay(a.args[0], a.args[1], a.args[2])


if __name__ == "__main__":
    main()
