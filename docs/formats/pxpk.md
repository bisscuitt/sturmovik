# PXPK picture format (`*.PIC`)

Full-screen pictures and sprite sheets in Su-25 Stormovik. Each picture ships in three
variants: `NAME2.PIC` (VGA, 256 colours), `NAME.PIC` (EGA/Tandy, 16 colours), and
`NAME4.PIC` (CGA, 4 colours). `cp_frg*.pic` (cockpit front) follows the same scheme.
`BULLET.PIC` and `bullet.pic` are identical 16-colour files, and there is no 256-colour
version. Inside the EALIB archives these entries use method 3 (stored), because the picture
does its own compression.

Decoder: `tools/pxpk.py`.

## Header (20 bytes, little endian)

| off | type    | field          | notes |
|-----|---------|----------------|-------|
| 0   | char[4] | magic          | `PXPK` |
| 4   | u16     | colours        | 256 = VGA, 16 = EGA, 4 = CGA |
| 6   | u16     | width          | pixels |
| 8   | u16     | row_words      | `width * bpp / 16` (stride in 16-bit words) |
| 10  | u16     | height         | pixels |
| 12  | u16[2]  | reserved       | always 0 in every shipped file |
| 16  | u32     | unpacked_size  | `row_words * 2 * height` |

The values "0x4000/0x4001/0x6000" in the first notes were not flags. They are the
little-endian width bytes (0x0040 = 64, 0x0140 = 320, 0x0060 = 96).

## Compression

Bytes 20..EOF are a standard Okumura LZSS stream. It is the same algorithm as EALIB
method 1 (`ealib.lzss_decode`):
N = 4096, F = 18, THRESHOLD = 2, the ring buffer is pre-filled with `0x20`, and r starts
at 0xFEE. Each flag byte is read LSB first: 1 means a literal byte, 0 means a 2-byte
reference with `pos = b0 | (b1 & 0xF0) << 4` and `len = (b1 & 0x0F) + 3`. Decoding stops
after `unpacked_size` bytes. In the EXE this is `FUN_3940_1141` (the same LZSS core also
appears in `FUN_3940_12b1`).

There is no embedded palette. The "0x0F-stepped table" at the start of BRAG2 is just LZSS
references (`xx 0F` means copy 18 bytes) running over a solid area.

## Pixel layout (rows top-down, stride = row_words*2)

- **256 colours:** 1 byte per pixel, linear. Use the game palette `palette.2` (768 bytes,
  8-bit RGB). Its first 16 entries are the standard EGA colours.
- **16 colours:** 4 bpp packed, with the high nibble as the left pixel. Use the standard
  EGA/IRGB palette.
- **4 colours:** 2 bpp packed, with the MSBs as the left pixel (CGA mode 4 style). The
  stored data has no interlacing.

## Inventory

| picture  | size    | content |
|----------|---------|---------|
| 1991_-1993_ | 320x200 | campaign maps (map plus snow scene) |
| BRAG     | 320x200 | pilot group photo |
| CLIPB    | 320x200 | clipboard (copy protection / roster) |
| cp_frg   | 320x200 | cockpit front view |
| ENROLL   | 320x200 | clipboard + uniform (enrolment) |
| FACES    | 96x96   | 3x3 grid of 32x32 pilot portraits (FACES4 is 320x200, see below) |
| FUNERAL  | 320x200 | memorial |
| LOAD     | 320x200 | Su-25 on the ground at sunset (loading screen) |
| MEDAL    | 320x80  | medal/ribbon sprites |
| MISC     | 64x60   | cockpit gauge/light sprites |
| PRAVDA   | 320x200 | Pravda newspaper frame |
| SOLITUD  | 320x200 | soldier in snow |
| SQUARE   | 320x200 | Red Square parade |
| WEAPONS  | 224x64  | weapon loadout tiles |
| BULLET   | 96x38   | bullet-hole/glass crack and debris sprites, 16 colours only |

## Verified

- Every one of the 51 files decodes to exactly `unpacked_size` bytes.
- `cp_frg2.pic` matches the cockpit, and the CLIPB2/BRAG2 art matches the clipboard
  screen in `build/shots/05b.png`.
- The EGA and CGA versions of cp_frg render correctly with the packed layouts above.

## Uncertain

- **CGA palette:** `tools/pxpk.py` assumes palette 1, high intensity
  (black/cyan/magenta/white). It looks right on cp_frg4, but I have not checked it
  against the game's mode setup.
- **FACES4.PIC:** its header says 320x200 while FACES/FACES2 are 96x96. It decodes
  fine, but I did not check how the game crops it.
- **reserved fields:** what the two zero u16s at offset 12 mean is unknown. They might be
  a hotspot or origin.
- **sprite sheets:** the sub-rectangle coordinates for MISC, MEDAL, WEAPONS, BULLET and
  FACES are stored in the EXE, not in the PIC file.
