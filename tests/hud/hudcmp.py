#!/usr/bin/env python3
"""Compare the HUD pixels of a reference capture and a port frame.

    hudcmp.py REF.png NEW.(png|ppm) [--rect x0,y0,x1,y1] [--color R,G,B] [--newcolor R,G,B] [--out CMP.png]

A pixel counts as HUD if it has the HUD colour (default the yellow 255,255,85) in either image,
inside the rectangle (default: the 3D view of the cockpit layout 0,0,319,130). Prints
"<differing> <hud pixels in ref> <hud pixels in new>". --out writes a 2x side-by-side
(ref | new | diff: red = only in ref, green = only in new, grey = both)."""
import argparse
from PIL import Image

ap = argparse.ArgumentParser()
ap.add_argument('ref')
ap.add_argument('new')
ap.add_argument('--rect', default='0,0,319,130')
ap.add_argument('--color', default='255,255,85')
ap.add_argument('--newcolor', help='HUD colour in NEW (default: --color)')
ap.add_argument('--out')
ap.add_argument('--tol', type=int, default=12)
a = ap.parse_args()
ref = Image.open(a.ref).convert('RGB')
new = Image.open(a.new).convert('RGB')
x0, y0, x1, y1 = map(int, a.rect.split(','))
col = tuple(map(int, a.color.split(',')))
ncol = tuple(map(int, (a.newcolor or a.color).split(',')))


def hud(p, c=col):
    return all(abs(p[i] - c[i]) <= a.tol for i in range(3))


R = ref.load()
N = new.load()
diff = nr = nn = 0
dimg = Image.new('RGB', ref.size)
D = dimg.load()
for y in range(y0, y1 + 1):
    for x in range(x0, x1 + 1):
        hr, hn = hud(R[x, y]), hud(N[x, y], ncol)
        nr += hr
        nn += hn
        if hr != hn:
            diff += 1
            D[x, y] = (255, 0, 0) if hr else (0, 255, 0)
        elif hr:
            D[x, y] = (90, 90, 90)
print(diff, nr, nn)
if a.out:
    W = Image.new('RGB', (ref.size[0] * 3 + 8, ref.size[1]))
    W.paste(ref, (0, 0))
    W.paste(new, (ref.size[0] + 4, 0))
    W.paste(dimg, (2 * ref.size[0] + 8, 0))
    W.resize((W.size[0] * 2, W.size[1] * 2), Image.NEAREST).save(a.out)
