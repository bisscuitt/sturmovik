# Cockpit masks (`*.MSK`), `frg-*.bin`, `su25.fme` / `su25.fmd`

## MSK: 1-bpp cockpit cut-out masks

The files are headerless. Each row is `ceil(w/8)` bytes, the MSB is the leftmost pixel, and
rows go top-down. A **1 bit keeps the cockpit pixel. A 0 bit is a hole**, through which the
3D world (or a live gauge) shows. Width, height and screen position are **not** in the file.
They come from the EXE. Every file size equals `ceil(w/8)*h` for the dimensions below.

Tool: `tools/msk.py` (`png`, `sheet`, and `overlay` on cp_frg2).

| file        | x,y (screen) | w x h | what it is |
|-------------|--------------|-------|------------|
| FRG_M1      | 0,116   | 48x16 | dashboard top edge, far left |
| FRG_M2      | 48,104  | 48x12 | dashboard top edge, left |
| FRG_M3A     | 232,105 | 48x13 | dashboard top edge, right |
| FRG_M3B     | 280,118 | 48x13 | dashboard top edge, far right |
| FRG_M4A     | 0,7     | 16x48 | canopy frame, top-left corner (vertical part) |
| FRG_M4B     | 16,0    | 16x31 | canopy frame, top-left (diagonal) |
| FRG_M4C     | 32,0    | 32x14 | canopy frame, top-left (horizontal) |
| FRG_M5A     | 304,8   | 16x46 | canopy frame, top-right (vertical) |
| FRG_M5B     | 288,0   | 16x29 | canopy frame, top-right (diagonal) |
| FRG_M5C     | 256,0   | 32x13 | canopy frame, top-right (horizontal) |
| HZ_FRG      | 64,126  | 32x26 | round window of the attitude indicator (ADI ball) |
| RWR_FRG     | 208,158 | 64x38 | radar-warning receiver scope window |
| CMP_FRG     | 272,175 | 48x17 | compass tape window, bottom right |
| BULLETM     | n/a     | 96x38 | transparency mask for BULLET.PIC (bullet holes and cracks in the canopy) |

### Where the numbers come from

DGROUP is 0x41d7. Pointers stored in data are DGROUP offsets, which are 0x40 more than the
decomp's `_41db_` labels.

- **Canopy/dash table:** at DS:0x2d7a (= `DAT_41db_2d3a`) there are 16 records of 0x17 bytes:
  `u16 x, y, w, h; u16 mask_ptr; u8 savebuf[10]; u8 flags; u16 name_ptr`. Flag bit 0 means the
  record has a mask. Records with flags 0x0, 0x2 or 0x4 are plain rectangles; see `PLAIN_RECTS`
  in msk.py. The first record, (88,104,128x27), is the centre panel strip that is re-blitted
  on lamp changes (`DAT_41db_2eaa`).
- `FUN_1068_d63a` walks the table backwards. For each record it allocates a save buffer
  (`FUN_2ea2_0872`), copies that rectangle of the cockpit picture into it
  (`FUN_1ec0_c0f5`), and, if bit 0 is set, loads the mask with `FUN_1068_c06a(name)`.
- **Mask expansion:** `FUN_1068_c06a` reads the file, then doubles it log2(bpp) times
  (`FUN_2cc5_01c6`: each byte becomes 2 bytes with each bit duplicated). The result is a
  per-pixel AND mask in the native screen format (1 to 8 bits per pixel).
- **Gauge windows:** `FUN_1068_c6aa` sets up the in-cockpit gauges via
  `FUN_1068_c2f6(p1, mask_name, p3, rect, obj)`:
  - CMP: rect (272,175,48,17), p3 = (296,180) (centre), p1 = (272,175).
  - RWR: rect (208,158,64,38), p3 = (241,176) (scope centre), p1 = (221,158).
  - HZ: rect (64,126,32,26), p1 = (63,126).
- `FUN_1068_b8a7` loads `bulletm.msk` and then `bullet.pic`.

The cockpit picture itself is loaded by `FUN_1068_c195`. It is `cp_frg2.pic` for mode 4 (MCGA/VGA),
`cp_frg4.pic` for mode 0 (CGA) and `cp_frg.pic` otherwise. EGA (mode 1) is unpacked into a
temporary buffer and blitted.

## frg-{mcga,ega,cga,tndy}.bin: unused by this EXE

`FUN_1068_d63a` begins by choosing a name by video mode (`[0x15c]`: 0→cga, 1→ega,
4→mcga, 5→tndy, via the pointer table at DS:0x2eec). It stores the name in a local and
**immediately overwrites it with 0**. Nothing else references the names (the only other hits
are mislabelled `s_frg_*` strings in the decomp, which are really other data). The files
still ship on disk 5/6 (see the disk manifest at `41db:1fd4`).

Their format is not decoded. Each starts with two u16s that always differ by 86
(mcga 3969/3883, ega 778/692, cga 858/772, tndy 1931/1845), followed by
palette-index-looking data. Plain LZSS from offsets 0, 2 or 4 doesn't produce a sensible
size. They are probably an older encoding of the masked cockpit regions, which
`cp_frg*.pic` plus the MSK files replaced. The port can ignore them.

## su25.fmd: aircraft flight-model / state template (698 bytes)

`FUN_2e81_0007` calls `FUN_34b6_0042("su25.fmd")`, which loads the whole file verbatim and
uses the buffer **as the live player-aircraft object** (`DAT_41db_e5bb`, also `e73e`).
Runtime fields are then patched in:
`+0x29c` owner pointer, `+0x284`, `+0x1fa/0x1fc` (from `+0x202` plus a difficulty term),
`+0x154`, `+0x26c`, `+0x2b4` flags (|4, &~2), and `+0x2b6/0x2b7 = +0x1a1`.

At `+0x288` it holds the string `"su25"`. `FUN_34b6_147d` takes that base name, appends
`".fme"` and loads the result into the far pointer at `+0x2a2/0x2a4`. Other visible
content is mostly constants: s16 limits like 0x7800/0x8800 (±30720), percentages (0x64),
angles, and a table at `+0x166` indexed by 0x31..0x35. There is too much to map
field by field yet; it needs a dedicated flight-model pass.

## su25.fme: performance curves (576 bytes = 16 x 36-byte records)

`FUN_34b6_1502(key, obj)` finds the record whose first byte equals `key`. The flight
loop (around `all.c:42582`) calls it with `key = obj[+0x23f] + 1`, then walks the record's
breakpoints against `obj[+0xed]` (×1.5 when `obj[+0x1a7]` is set), probably airspeed. It
interpolates with `FUN_34b6_1136`.

Record: `s8 key; u8 npoints; u8 ?; u8 ?; (u16 x, u16 y)[6]; u8 tail[8]`.

| key | x breakpoints (speed?) | y values |
|-----|------------------------|----------|
| -4, 6 | 210 320 470 605 740 730 | 0 3000 5000 4875 4375 0 |
| -3, 4 | 150 300 470 635 800 790 | 0 3625 5750 5437 4375 0 |
| -2, 2 | 90 250 470 675 860 850 | 0 4000 6500 5812 4375 0 |
| -1, 1 | 60 235 470 710 890 880 | 0 4312 6875 6125 4375 0 |
| 0 | 40 205 410 500 730 890 | 0 4812 7625 7500 6437 4375 |
| 3 / 5 | ... | ... |
| 7, 8, 9 | 120 400 700 890 880 720 | 0 5750 5625 4375 1812 218 |
| 10 | 500 550 600 550 | 0 4375 1750 0 |

The curves rise from 0 at low speed, peak at about 400-500, and fall off at about 900.
That shape fits **available lift/g (or turn rate) against airspeed**, with the key being a
signed configuration step (flap/gear or throttle?). It is symmetric about 0 except
3 and 5. This is a hypothesis: `+0x23f` and `+0xed` have not been named yet.
