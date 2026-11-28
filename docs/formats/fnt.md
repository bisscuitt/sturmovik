# `[DeluxeFont]` bitmap fonts (`*.FNT`)

There are four fonts. All of them are version-2 "DeluxeFont" files, an EA in-house format.
The tool is `tools/fnt.py` (`sheet`, `text`, `translit` and `dict` subcommands).

| file         | name in header | height | line | max w | use |
|--------------|----------------|--------|------|-------|-----|
| 4X6.FNT      | `4x6`          | 6  | 8  | 4  | small fixed-width UI and HUD text |
| CYR4X6.FNT   | `4x6`          | 6  | 8  | 4  | 4X6 with 9 lowercase slots redrawn as Cyrillic (cockpit labels) |
| PROP.FNT     | `Proportional` | 9  | 10 | 6  | main proportional UI font. 0x15-0x1F are keycap glyphs (− + SPACE ESC PgDn PgUp ↑ ↓ ↵ ← →) |
| CYRILLIC.FNT | `Cryllic` [sic] | 16 | 14 | 11 | large Russian font (clipboard glossary, copy protection) |

## Layout (little endian)

| off   | size | field |
|-------|------|-------|
| 0x00  | 12   | `[DeluxeFont]` |
| 0x0C  | 1    | 0 |
| 0x0D  | 1    | version, must be 2 (the loader checks it) |
| 0x0E  | 18   | font name, NUL padded. After the NUL it holds editor garbage (`CYRILLIC` contains "er. I unde") |
| 0x20  | u16  | line height / advance (8, 10, 14). The meaning is inferred: it is always near the glyph height |
| 0x22  | u16  | bitmap stride in bytes (64, 74, 100) |
| 0x24  | u16  | glyph height in rows |
| 0x26  | u16  | maximum glyph width |
| 0x28  | u16  | junk (a pointer slot, overwritten with the bitmap pointer at load) |
| 0x2A  | u16[257] | x offset, in pixels, of each glyph (0..255) in the bitmap strip. Width(c) = x[c+1] - x[c] |
| 0x22C | stride*height | 1-bpp bitmap strip. Each row is `stride` bytes, the MSB is the leftmost pixel, and 1 means ink |

The game copies file bytes 0x0E..0x22B (0x21E bytes) verbatim into its font struct (struct
offset = file offset - 0x0E), then allocates and reads `stride*height` bytes from 0x22C.
Text drawing advances by the glyph width only, with no kerning. Unused codes have width 0.

## Loaders (seg 2b7e)

DGROUP is 0x41d7. The immediates in the code are DGROUP offsets, which are 0x40 more than
the `_41db_` labels in the decomp.
- `FUN_2b7e_01db(name)`: generic loader. It returns a far pointer to the 0x21E-byte struct, and
  the bitmap pointer is at struct+0x1A.
- `FUN_2b7e_03d5`: loads `prop.fnt` (DS:0x212) and `4x6.fnt` (DS:0x21b).
- `FUN_2b7e_0409`: loads `CYRILLIC.FNT` (DS:0x223).
- `FUN_2b7e_0004`: loads `cyr4x6.fnt` (DS:0x202) and pre-expands glyphs 0x16-0x7F into a
  0x27C-byte table of 6 bytes per glyph, one nibble per row. Through the colour table at
  DS:0x16a it becomes the fast cockpit/HUD text path.
- `FUN_2b7e_02be(c)` gives the glyph width, and `FUN_2b7e_031c/035a` draw strings.

## Cyrillic code page (CYRILLIC.FNT, used by `strings2.bin`)

`strings2.bin` is a NUL-separated list of English/Russian pairs, 175 of them, with a binary
tail after them. It starts with a leading NUL. The Russian is ASCII-encoded as follows:

| code | glyph | code | glyph | code | glyph | code | glyph |
|------|-------|------|-------|------|-------|------|-------|
| 41 A | А | 51 Q | П | 61 a | Я | 6A j | У́ |
| 42 B | Б | 52 R | Р | 62 b | а | 6B k | Ы́ |
| 43 C | В | 53 S | С | 63 c | б | 6C l | Ю́ |
| 44 D | Г | 54 T | Т | 64 d | е | 6D m | Я́ |
| 45 E | Д | 55 U | У | 65 e | ё | 6E-7A | Latin n..z (unchanged) |
| 46 F | Е | 56 V | Ф | 66 f | А́ | 7B-7E | { \| } ~ |
| 47 G | Ё | 57 W | Х | 67 g | Е́ | 7F | Δ |
| 48 H | Ж | 58 X | Ц | 68 h | И́ | | |
| 49 I | З | 59 Y | Ч | 69 i | О́ | | |
| 4A J | И | 5A Z | Ш | | | | |
| 4B K | Й | 5B [ | Щ | | | | |
| 4C L | К | 5C \ | Ъ | | | | |
| 4D M | Л | 5D ] | Ы | | | | |
| 4E N | М | 5E ^ | Ь | | | | |
| 4F O | Н | 5F _ | Э | | | | |
| 50 P | О | 60 ` | Ю | | | | |

In short, 0x41-0x61 is the Russian alphabet in order (А..Я, including Ё). 0x66-0x6D are
capitals that carry a stress accent; `translit()` emits these as letter + U+0301.
0x20-0x40 are ASCII punctuation and digits. Examples: `_LJQAHA` = ЭКИПАЖА, `C]SPTf` = ВЫСОТА́,
`QPLJOUT^` = ПОКИНУТЬ. All 175 glossary entries transliterate to valid Russian
(`fnt.py dict build/assets/strings2.bin`).

**CYR4X6.FNT** is byte-identical to 4X6.FNT except for nine slots:
`a`→О, `d`→Ь, `e`→В, `l`→Л, `n`→С, `p`→К, `s`→Ю, `t`→Т, `w`→З (`fnt.CYR4X6`).
It is a partial set for the small Russian cockpit labels. Mixed strings use the ordinary
Latin capitals for the shared shapes (А, Е, К, М, Н, О, Р, С, Т, Х), so to transliterate
them you need context. Both 4x6 fonts also have HUD symbol glyphs at 0x16-0x1F.

## Uncertain

- The meaning of the u16 at 0x20 as "line advance" is inferred from its values, not from code.
- I haven't found the strings that use CYR4X6, so the mapping of those nine slots is read
  only from the glyph shapes.
