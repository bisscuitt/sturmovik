# World and mission container (`1991.w`, `1992.w`, `1993.w`, `*.S`)

The campaign worlds and the 31 mission files share one container. The game reads it in
`FUN_1068_81d2(char keep_blob, char keep_tables, char *name)`. The worlds are opened through the
pointer table at `DS:0E72`, indexed by the campaign year (`DS:E628`). All three `.w` files and
all 31 `.S` files parse to their last byte with the grammar below.

Decoder: `tools/world.py` (`dump`, `map`, `--all build/assets build/worlds`). Its output:
* `build/worlds/<file>.txt`: the structure dumps.
* `build/worlds/199x.w.png`: maps with the matching `build/png/199x_2.png` beside them.
* `build/worlds/all_worlds.png`: the three maps stacked.

Values are little endian. **s24** is a signed 24-bit integer (3 bytes). The reader `scen_read_dword`
1068:8d89 loads them into the top 24 bits of a long, so in memory every position is the file
value << 8 (8 fraction bits) and the sign comes for free.

```
u16  0x6319                magic  (bytes 19 63)
u16  0x0620                version (bytes 20 06); anything else is rejected
u16  nloc                  number of location records (sizes an 11-byte-per-entry buffer)
-- location table, ends with 0xFF
   u8 t                    0xFF = end of table
   s24 x, s24 z
   u8 name                 only when 1 <= t <= 7 (t = 0 or 8: no name byte)
-- name table
u16  nnames, u16 nbytes; nnames NUL-terminated strings (many of them empty)
u8   0xFF
-- command / object stream until 0xFF (below)
-- blobs: repeat { u8 c; c == 0: u16 len, u8 data[len]; c == 0xFF: end }
```

## Locations

Locations are random-placement anchors. In memory they are 11 bytes: `{t, name, used, s32 x, s32 z}`.
* Location type 6 is also copied into the list at `DS:B490` (`FUN_1068_7d41`). Type 6 is airbases
  ("Burg Air Base" and so on).
* Type 1 is the towns (several anchors per town, each carrying the town's name index).
* Types 2, 5 and 7 are not identified yet.
* Command `0x85` (`FUN_1068_904b`) takes each unused location, rolls `random(10) > 0`, and
  places a random object for its type from the probability table at `DS:1024 + 4*t`. That table
  is indexed by difficulty `DS:E627 >> 1`.
* The object position mode `2` takes a random unused location of a given type. Missions use it
  to put the player start and landing point (type 0x00 and 0x01) on a random airbase.

Each `.w` has about 135 locations (1991: 92 of type 1, 21 of type 5, 19 of type 7, 4 of type 2,
3 of type 6). The `.S` files have none.

## Command / object stream

A byte of 0x80 or above is a command. A byte below 0x80 is an object type.

| op | payload | effect |
|----|---------|--------|
| 0x80 | `u8 a, u8 b, u8 nseg, u8 npts (<0x15), u16, npts×(s24,s24), nseg×(u16, s8 n, \|n\| bytes)` | skipped by this loader (`FUN_1068_8dac`). Probably a path; no file uses it |
| 0x81, 0x86 | u8 | skipped |
| 0x82 | u8 | stored in `DS:E590` (the `.w` files use 0x5E) |
| 0x83 | u8 n | variant count: `DS:B464 = n`, `DS:B462 = random(n)` (used by position mode 3) |
| 0x84 | u8 n | `DS:B466 = random(n)`. Objects with attribute `0x84 v` exist only if `v == DS:B466` |
| 0x85 | – | populate the locations with random objects (see above) |
| 0x87 | cstring | mission title (`DS:E59E`, for example "FREE FLIGHT") |
| 0x88 | 4 × s24 | stored in `DS:E5DF/E5E5/E5EB`; the fourth value is read and dropped. The `.w` files use `0, 232320, 0, 264000` (1992: `0, 237600, 0, 264000`). It looks like a map rectangle (x0, x1, z0, z1), but this is unverified |
| 0x89 / 0x8A / 0x8B | – | flags (`E31F = 0` / `E5D4 = A0 = 1` / `E385 = 1`) |
| 0xFF | – | end of stream |

### Object record

```
u8 type
[type 0x43: u8, cstring]     [type 0x28: cstring]           (text markers)
attributes, any number, each a byte >= 0x80:
   0x80 u16 heading      0x84 u8 variant (see 0x84)    0x86 u8 mission slot    0x88 u8 name index
   0x89 u16 len + bytes  per-object script/data (FUN_1068_8074 / FUN_1ec0_4a8e)
   0x82 only if tier DS:E667 >= 1   0x83 only if tier >= 3   (difficulty gates: harder = more escorts)
   0x85                  mission target (sets object flag bit 2; TANKS marks exactly the vehicles
                         the briefing asks for, not the difficulty-gated extras)
   0x87 0x8A 0x8B        flags (FUN_1068_6688 / object flags bit 0 / bit 1)
   (0x86 slot: FUN_1068_77c9 registers the object in a slot the mission code refers to; slot 0
    is the group anchor that position mode 6 offsets from)
position mode (byte < 0x80):
   0   s24 x, s24 y, s24 z
   1   s24 x, s24 z                  (y = 0; every object in the .w files uses this)
   2   u8 t                          random unused location of type t
   3   3 × n × (x, y, z)             n = 0x83 count; picks [year DS:E628][variant DS:B462]
   4   s24 dx, dy, dz                relative to the previous object
   5   s24 dx, dy, dz                relative to the player start (type 0x00 position)
   6   u8 slot, s24 dx, dy, dz       relative to the object registered in mission slot `slot` (attr 0x86)
```

Heading: 2880 units per revolution (1/8°). The values range from 16 to 2864, and 720, 1440 and
2160 are the most common. The sign was chosen empirically: with heading treated as a rotation
by `-h`, RIVER/ROAD segments line up with their neighbours (mean |cos| 0.86–0.92 against
0.61–0.66 for the other sign). On the map (+x east, +z north) a positive heading turns the
model's +z axis towards the west. **Unverified against code.**

### Object types

The type byte indexes the 3-byte table `{u8 kind, u16 ptr}` at `seg 3b78:0002` (Ghidra
segment; file offset 0x2DAC2). `pnt.py`/`world.py` use the rule file = 0x2180 + (seg − 0x1000 + 0x1C)·16.
* kind 0: an object class (vehicles, buildings, anything that can be destroyed). `ptr` → DS record
  `{u16 model descriptor, u16 ?, u16 display-name ptr, ...}`.
* kind 1: static scenery. `ptr` is the model descriptor itself.
* kind 2: handled specially by the loader.

The full list is `TYPES` in `tools/world.py`. Highlights:

* Specials: 0x00 player start (class ptr 0xFFFF, position copied to `DS:B4BC` with z moved back
  1500 units); 0x01 landing point (0xFFFE, `DS:E5D2`); 0x02 no object (a position only); 0x0F
  airfield: a RUNWAY object (descriptor DS:941C) plus an airfield record named by attribute 0x88
  or `<no location>` (the .w files place the enemy/other air bases this way); 0x28 marker string
  (kept in a list nothing reads); 0x43 `u8 index, name`: map waypoint `index`; 0x4A unused.
* Classes: 0x03 A-10, 0x04 AH-64, 0x05 UH-60, 0x06 BMP-2, 0x07 BRDM-2, 0x08 bridge, 0x09 BTR-70,
  0x0A bunker, 0x0E command vehicle, 0x10 F-117, 0x11 F-16, 0x12 factory, 0x16 man, 0x18 hangar,
  0x1D KA-34, 0x1E shack, 0x1F–0x23 houses, 0x24 offices, 0x25 apartments, 0x26 KA-27,
  0x27 AWACS, 0x29 M-1, 0x2A M-113, 0x2B M-2, 0x2C man with AK-47, 0x2D/0x2E Redeye/Stinger,
  0x2F MiG-27, 0x30 MiG-29, 0x31 control tower, 0x33 oil tank, 0x34 pilot, 0x36 radar,
  0x39 S-23, 0x3A S-60, 0x3D Su-25, 0x3E T-80, 0x42 truck, 0x4B LNG tank, 0x4C ammo dump,
  0x4D barge, 0x4E IL-86, 0x4F SA-9, 0x50 cargo ship, 0x51 bank.
* Scenery: 0x0B CAMP, 0x0C CANOPY, 0x0D CITY, 0x13 FOREST, 0x14 RUNWAY, 0x17 HAMMER, 0x19–0x1C
  HILL1–4, 0x32 OIL, 0x35 POOL, 0x37 RIVER, 0x38 ROAD, 0x3B SICKLE, 0x3C SQUARE1, 0x3F TOWN,
  0x40/0x41 TREE1/2.

The display names come from the class records ("KA-34 URAGAN" uses HOKUM.PNT, "COMMAND VEHICLE"
uses RADAR.PNT, and "SA-9 STRELLA SAM" uses BRDM.PNT).

### Model scale (affects PNT too)

The model descriptor table lives at file 0x2E210: 106 u16 DS offsets in PNT-name order, except
that BOMB comes before BMP2. **Descriptor +12 (s8) is a scale exponent**: world size =
PNT units × 2^shift. This is confirmed by descriptor +8 (u32, a bounding radius ×256), which equals
1.2 × the PNT vertex radius × 2^shift for nearly every model. Examples:
* aircraft, helicopters and most vehicles −1 (BMP2, M1, S23 and the ejection models −2)
* houses 0, HOUSE5 1, HOUSE7 2
* RIVER/ROAD/HILL3/HILL4/POOL 1, RUNWAY 2, TOWN 3, CITY 4, FOREST and SQUARE1 5

With the shifts applied, RIVER segments (2 × 4096 long, spaced about 7500 apart) and ROAD
segments (2 × 8192 long, spaced about 12000 apart) join into continuous lines on the map. That is
the evidence for the shift. The PNT header word h0 (0x0800 on RIVER/ROAD, 0x0008 on the ground
patches) does **not** match the shift, so its meaning is still open. (`pnt.py` renders raw PNT
units; it does not apply this shift.)

## World geography and units

1991 is the Cottbus area of Lusatia. 1992 and 1993 use other German towns (Lübben, Luckau,
Finsterwalde / Herzberg, Jüterbog, Wurzen ...). Each world has 7 named air bases, which double
as type-6 locations.
* Orientation: +x is east and +z is north. Calau (x ≈ 25k) is west of Cottbus (x ≈ 120k), and
  Hoyerswerda (z ≈ 60k) is south of Cottbus (z ≈ 165k).
* The theatre is about 0..0x40000 units on each axis. A few objects sit far outside it (1991 has
  67 houses at x ≈ 450k; 1992 has 10 and 1993 has 4 off-map objects).
* Scale: Cottbus to Hoyerswerda is about 36 km in reality and about 107k units in the world, so
  roughly **1 unit ≈ 1 ft**. With the −1 shift, the Su-25 spans about 90 units, which does not
  fit 1 ft per unit well; the terrain may be compressed. Unverified.

Compared with `build/png/199x_2.png`: the reference pictures are stylized, 209×181-pixel views of
the theatre, with rivers in blue, roads as dark lines, red town dots and blue air-base squares.
The decoded maps show the same ingredients at similar density: rivers, roads, ring-shaped lakes
(1992's large POOL south-east of the centre is in the same place as the picture's lake), forest
and towns. I could not establish an exact pixel-to-world correspondence, so the pictures may be
artwork rather than a projection of the data.

## The .S missions

The mission files have the same header, `nloc = 0` and no names. Their stream is typically:
* `0x87` title
* player start / landing point as type 0x00 / 0x01 with mode 2, location type 6 (a random airbase)
* the TAKEOFF / LANDING markers (types 0x28 and 0x43, mode 4 at offset 0)
* targets and defenders, often grouped under a `0x84 n` random variant (`attr 0x84 v`) and
  placed with modes 0/4/6, many carrying a 15-byte `0x89` per-object blob
* `0x85` to populate the world's locations

After the closing 0xFF there is a single type-0 blob (922–6763 bytes). It begins with a small
table of offsets (`07 02 2c 02 43 02 75 03 00 00`), followed by the briefing and debriefing text,
and then **8086 code** (`55 8b ec 56 57 ...`, MS C prologues). The loader keeps it in a far segment
when `keep_blob` is set (far pointer DS:0E80; "DS:0E40" was the Ghidra label). The code layer is
described in missions.md and docs/re/subsystems.md sec. 5.

## Open questions

* Location types 2, 5 and 7. The per-type random object tables at `DS:1024` and the lookup
  tables at `DS:0F6A/0F86` for types 0x44–0x56 are not decoded.
* Command 0x88's values; commands 0x81, 0x82 and 0x86.
* Object flags 0x85/0x87/0x8A/0x8B, and the contents of the 0x89 blob.
* Mode 3 (unused by the shipped files). The loader itself is ported (`src/mission.c`), see
  docs/re/subsystems.md sec. 5 for the slot table, picks and populate.
* Real scale and heading sign, which would need the game's object transform.
