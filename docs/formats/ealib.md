# EALIB archives (`SU25.0` – `SU25.6`)

All little endian.

```
char  magic[5]   "EALIB"
u16   count
entry dir[count + 1]     // the last entry is a terminator: empty name, offset = end of data
  char name[13]          // NUL-padded 8.3 name (mixed case, look up case-insensitively)
  u8   method
  u32  offset            // absolute offset of the payload in the archive
```

Entry size = next entry's offset − this offset.

| method | meaning |
|---|---|
| 0 | stored |
| 1 | `u32 unpacked_size` + Okumura LZSS |
| 3 | stored (used for `PXPK` pictures and `frg-*.bin`, which have their own compression) |

## LZSS parameters
Classic Okumura LZSS (1989): ring buffer N=4096 pre-filled with `0x20`, write position starts at N−F (F=18), THRESHOLD=2.
Flag byte read LSB-first; bit 1 = literal byte; bit 0 = two bytes `a b`: `pos = a | (b & 0xF0) << 4`, `len = (b & 0x0F) + 3`.

## Contents (225 files)

| archive | contents |
|---|---|
| SU25.0, SU25.1 | `*.PNT` 3D models (aircraft, vehicles, buildings; `*SH` shadow/low LOD, `*D` destroyed) |
| SU25.2 | `palette.2`, fonts (`4X6`, `CYR4X6`, `PROP`, `CYRILLIC`), `strings.bin`, `strings2.bin` (copy-protection words), `scenario.bin` (mission menu), sound drivers `*DRIVE.DRV` (ADL/IBM speaker/Tandy/CMS) and music `*RUSSI.SNG` |
| SU25.3, SU25.4 | campaign worlds `1991.w` `1992.w` `1993.w`, mission scripts `*.S`, cockpit masks `*.MSK`, `su25.fme`/`su25.fmd` |
| SU25.5, SU25.6 | `PXPK` pictures: `*.PIC` (EGA 16 colour), `*4.PIC` (CGA), `*2.PIC` (VGA/MCGA 256), plus the cockpit frame `frg-*.bin` for each video mode |

Tool: `tools/ealib.py extract build/assets su25/SU25.[0-6]`.
