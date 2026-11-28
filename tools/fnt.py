#!/usr/bin/env python3
"""[DeluxeFont] bitmap font reader for Su-25 Stormovik (EA, 1990).  See docs/formats/fnt.md.

Usage: fnt.py sheet IN.FNT OUT.png [--scale N]   render a 16x16 glyph sheet
       fnt.py text  IN.FNT OUT.png "string" [--scale N]
       fnt.py translit "game-encoded text"     print Russian (CYRILLIC.FNT code page)
       fnt.py dict strings2.bin                print the English/Russian glossary
"""
import argparse
import struct
import sys

from PIL import Image, ImageDraw

HDR = 0x0E          # file offset of the 0x21E-byte header struct the game memcpy's
BITMAP = HDR + 0x21E  # 0x22C


class Font:
    def __init__(self, data: bytes):
        if data[:12] != b"[DeluxeFont]" or data[0x0D] != 2:
            raise ValueError("not a version-2 [DeluxeFont]")
        self.name = data[0x0E:0x20].split(b"\0")[0].decode("latin1")
        (self.line_height, self.stride, self.height, self.max_width,
         _ptr) = struct.unpack_from("<HHHHH", data, 0x20)
        self.xoff = struct.unpack_from("<257H", data, 0x2A)
        self.bits = data[BITMAP:BITMAP + self.stride * self.height]

    def width(self, c):
        return self.xoff[c + 1] - self.xoff[c]

    def pixel(self, x, y):
        return (self.bits[y * self.stride + (x >> 3)] >> (7 - (x & 7))) & 1

    def glyph(self, c):
        x0, w = self.xoff[c], self.width(c)
        return [[self.pixel(x0 + x, y) for x in range(w)] for y in range(self.height)]


# Game code page for CYRILLIC.FNT / CYR4X6.FNT (ASCII 0x20-0x7F slots redrawn as Cyrillic).
# Built by reading the glyph sheets; see docs/formats/fnt.md.
CYR = {
    **{chr(0x41 + i): ch for i, ch in enumerate("АБВГДЕЁЖЗИЙКЛМН")},   # 'A'..'O'
    **{chr(0x50 + i): ch for i, ch in enumerate("ОПРСТУФХЦЧШЩЪЫЬЭ")},  # 'P'..'_'
    "`": "Ю", "a": "Я", "b": "а", "c": "б", "d": "е", "e": "ё",
    # 'f'..'m': capitals carrying a stress mark (combining acute U+0301)
    **{chr(0x66 + i): ch + "\u0301" for i, ch in enumerate("АЕИОУЫЮЯ")},
    "\x7f": "Δ",
}
# CYR4X6.FNT is 4X6.FNT with nine lowercase slots redrawn (cockpit labels only):
CYR4X6 = {"a": "О", "d": "Ь", "e": "В", "l": "Л", "n": "С", "p": "К", "s": "Ю", "t": "Т", "w": "З"}


def translit(s: str, table=None) -> str:
    table = CYR if table is None else table
    return "".join(table.get(ch, ch) for ch in s)


def sheet(font: Font, scale=4):
    cw, ch = max(font.max_width, max(font.width(c) for c in range(256))) + 2, font.height + 10
    img = Image.new("RGB", (16 * cw * scale, 16 * ch * scale), (40, 40, 48))
    d = ImageDraw.Draw(img)
    for c in range(256):
        gx, gy = (c % 16) * cw, (c // 16) * ch
        d.text((gx * scale + 1, gy * scale), f"{c:02X}", fill=(110, 110, 130))
        for y, row in enumerate(font.glyph(c)):
            for x, p in enumerate(row):
                X, Y = (gx + x) * scale, (gy + 9 + y) * scale
                d.rectangle([X, Y, X + scale - 1, Y + scale - 1],
                            fill=(255, 255, 255) if p else (60, 60, 72))
    return img


def render(font: Font, text: bytes, scale=4):
    w = sum(font.width(c) for c in text) or 1
    img = Image.new("L", (w, font.height))
    x = 0
    for c in text:
        for y, row in enumerate(font.glyph(c)):
            for i, p in enumerate(row):
                if p:
                    img.putpixel((x + i, y), 255)
        x += font.width(c)
    return img.resize((w * scale, font.height * scale), Image.NEAREST)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["sheet", "text", "translit", "dict"])
    ap.add_argument("args", nargs="+")
    ap.add_argument("--scale", type=int, default=4)
    a = ap.parse_args()
    if a.cmd == "translit":
        print(translit(" ".join(a.args)))
        return
    if a.cmd == "dict":
        parts = open(a.args[0], "rb").read().decode("latin1").split("\0")[1:]
        for en, ru in zip(parts[0::2], parts[1::2]):
            print(f"{en:24s} {translit(ru)}")
        return
    f = Font(open(a.args[0], "rb").read())
    if a.cmd == "sheet":
        sheet(f, a.scale).save(a.args[1])
    else:
        render(f, a.args[2].encode("latin1"), a.scale).save(a.args[1])
    print(f"{f.name}: height {f.height}, line {f.line_height}, max width {f.max_width}")


if __name__ == "__main__":
    main()
