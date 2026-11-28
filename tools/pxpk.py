#!/usr/bin/env python3
"""PXPK picture decoder for Su-25 Stormovik (EA, 1990).

See docs/formats/pxpk.md.  Header (20 bytes, little endian):
    char magic[4] = "PXPK"
    u16  colours          # 256 (VGA), 16 (EGA/Tandy), 4 (CGA)
    u16  width            # pixels
    u16  row_words        # width * bpp / 16
    u16  height           # pixels
    u16  reserved[2]      # always 0
    u32  unpacked_size    # row_words * 2 * height
then Okumura LZSS (same as EALIB method 1) up to EOF.

Usage: pxpk.py IN.PIC OUT.png [--palette palette.2] [--ega-layout packed|planar]
       pxpk.py --all ASSETDIR OUTDIR [--palette palette.2]
"""
import argparse
import glob
import os
import struct
import sys

from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ealib import lzss_decode  # noqa: E402

# Standard EGA/Tandy 16-colour palette (IRGB, brown fix) and CGA palette 1 high intensity.
EGA16 = [(0, 0, 0), (0, 0, 170), (0, 170, 0), (0, 170, 170), (170, 0, 0), (170, 0, 170),
         (170, 85, 0), (170, 170, 170), (85, 85, 85), (85, 85, 255), (85, 255, 85),
         (85, 255, 255), (255, 85, 85), (255, 85, 255), (255, 255, 85), (255, 255, 255)]
CGA4 = [(0, 0, 0), (85, 255, 255), (255, 85, 255), (255, 255, 255)]


class Pic:
    def __init__(self, colours, width, height, row_words, pixels):
        self.colours, self.width, self.height, self.row_words = colours, width, height, row_words
        self.pixels = pixels  # bytes of palette indices, width*height


def parse(data: bytes) -> Pic:
    if data[:4] != b"PXPK":
        raise ValueError("not a PXPK picture")
    colours, width, row_words, height, r0, r1, size = struct.unpack_from("<HHHHHHI", data, 4)
    raw = lzss_decode(data[20:], size)
    if len(raw) != size:
        raise ValueError(f"short LZSS stream: {len(raw)} of {size} bytes")
    stride = row_words * 2
    px = bytearray(width * height)
    if colours == 256:
        for y in range(height):
            px[y * width:(y + 1) * width] = raw[y * stride:y * stride + width]
    elif colours == 16:  # 4 bpp packed, high nibble = left pixel
        for y in range(height):
            row = raw[y * stride:(y + 1) * stride]
            o = y * width
            for x in range(width):
                b = row[x >> 1]
                px[o + x] = (b >> 4) if not x & 1 else (b & 15)
    elif colours == 4:  # 2 bpp packed, MSBs = left pixel
        for y in range(height):
            row = raw[y * stride:(y + 1) * stride]
            o = y * width
            for x in range(width):
                px[o + x] = (row[x >> 2] >> (6 - 2 * (x & 3))) & 3
    else:
        raise ValueError(f"unsupported colour count {colours}")
    return Pic(colours, width, height, row_words, bytes(px))


def load_palette(path):
    d = open(path, "rb").read()[:768]
    return [tuple(d[i:i + 3]) for i in range(0, 768, 3)]


def to_image(pic: Pic, vga_pal=None) -> Image.Image:
    img = Image.frombytes("P", (pic.width, pic.height), pic.pixels)
    if pic.colours == 256:
        pal = vga_pal or [(i, i, i) for i in range(256)]
    elif pic.colours == 16:
        pal = EGA16
    else:
        pal = CGA4
    flat = [c for rgb in pal for c in rgb]
    img.putpalette(flat + [0] * (768 - len(flat)))
    return img


def convert(src, dst, vga_pal):
    pic = parse(open(src, "rb").read())
    to_image(pic, vga_pal).save(dst)
    return pic


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("inp")
    ap.add_argument("out")
    ap.add_argument("--all", action="store_true", help="convert every *.PIC in INP dir into OUT dir")
    ap.add_argument("--palette", help="768-byte 8-bit RGB palette (default: palette.2 next to input)")
    a = ap.parse_args()
    if a.all:
        pal_path = a.palette or os.path.join(a.inp, "palette.2")
        vga = load_palette(pal_path) if os.path.exists(pal_path) else None
        os.makedirs(a.out, exist_ok=True)
        seen = set()
        for f in sorted(glob.glob(os.path.join(a.inp, "*"))):
            if not f.lower().endswith(".pic") or f.lower() in seen:
                continue
            seen.add(f.lower())
            name = os.path.splitext(os.path.basename(f))[0].upper() + ".png"
            try:
                p = convert(f, os.path.join(a.out, name), vga)
                print(f"{os.path.basename(f):14s} {p.colours:3d} col {p.width}x{p.height} -> {name}")
            except ValueError as e:
                print(f"{os.path.basename(f)}: {e}", file=sys.stderr)
    else:
        pal_path = a.palette or os.path.join(os.path.dirname(a.inp), "palette.2")
        vga = load_palette(pal_path) if os.path.exists(pal_path) else None
        p = convert(a.inp, a.out, vga)
        print(f"{p.colours} colours, {p.width}x{p.height}")


if __name__ == "__main__":
    main()
