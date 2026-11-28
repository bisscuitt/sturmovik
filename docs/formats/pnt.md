# PNT 3D models (`*.PNT` + face tables in `SU25.EXE`)

The game has 106 `*.PNT` files, and every one of them decodes. A model is split between two places:

* **`X.PNT`** (EALIB method 1, or stored for a few small files) holds only the data that
  differs between models: vertex positions, a per-vertex "derive-from" link used by the
  transform, and one 256-colour (MCGA/VGA) palette index per face. "PNT" stands for points.
* **The face topology is compiled into the EXE's data segments.** This covers which vertices make
  each polygon, the EGA colour, the fill pattern, the culling flags, and a BSP-style draw-order tree.
  There is one block per model, and each block ends with the model's lower-case name
  (`a10\0`, `su25sh\0`, ...). Most models live in DGROUP (`DS:0` = file offset `0x340B0` in
  `build/re/SU25_UNP.EXE`). Others (bridge, houses, ship, t80, truck, stars, ...) live in their
  own far segments at file offsets `0x2D000`–`0x34000`. Without the EXE, a PNT is only a
  point cloud.

Decoder: `tools/pnt.py` (`info`, `obj`, `render`, `--all`). The tool finds each model's
blocks by searching backwards from the name string for a header whose vertex count and
face count match the PNT, and then checks the face records and the tree.

Suffixes: `*SH` is a flat (y = 0) shadow drawn with a 50 % dither. `*D` is the destroyed
version. Intro scene: `SQUARE1` (Red Square layout), `SPHERES` (a 9×9 grid of small balls),
`HAMMER`, `SICKLE`, `STARS`. `EOA` is the EA logo (cube, sphere, pyramid).

All values are little endian.

## PNT file

```
u16 flags            // h0: byte k & 8 = compile sub-model k with 32-bit accumulation (model_compile):
                     //     0x0008 on CITY HILL3 OILBASE POOL SPHERES SQUARE1 TOWN, 0x0800 on RIVER/ROAD
u16 verts0  = 0x12   // h1: sub-model 0 vertex table
u16 verts1           // h2: sub-model 1 vertex table (0 if there is only one sub-model)
u16 links0           // h3: sub-model 0 link table
u16 links1           // h4
u16 cols0            // h5: sub-model 0 colour table (0 = none)
u16 cols1            // h6
u16 zero[2]          // h7, h8: always 0 (room for a third sub-model?)
```

Each table runs to the next non-zero offset, or to EOF.

* **Vertices**: `s16 x, y, z`. The count is `(links - verts) / 6`.
* **Links**: one byte per vertex. `0xFF` means "transform from scratch". Otherwise the byte is the
  index of an *earlier* vertex that this one differs from in 1–3 axes (2984 differ in one axis,
  1082 in two, 266 in three). The renderer rotates the parent and adds the rotated per-axis deltas.
  `FUN_1ec0_8747` sums pre-rotated axis vectors selected by bit flags, which looks like this, but it is not confirmed. The positions in the
  vertex table are always absolute, so a decoder can ignore the links.
* **Colours**: one byte per face, in EXE face-record order. Each is an index into `palette.2`
  (256×RGB, 8-bit). The count matches the EXE face count for every model. Models without a
  colour table (shadows, `CHAFF`, `EXPLOSIO`, `SMOKE`, `SPHERES`, `STARS`) use the EXE colour.

**Sub-models.** When there are two, sub-model 0 is the low-detail version (for example A10: 35 v/17 f
against 77 v/62 f). This fits a distance LOD. It is not always fewer polygons: HANGAR has 9 f/8 f and
TREE2 has 2 f/14 f, so the pair might also be a variant or animation frame. **Confirmed by `cull_object` 6b0f:** sub-model 0 = descriptor +0x12, drawn beyond the near-LOD distance (+0x10); sub-model 1 = +0x14, drawn when close.

**Units and axes:** y is up. +z is forward: the A-10 nose is at z = +114, and the Su-25 fin is at
+y. **PNT units are not world units.** Each model's EXE descriptor has a scale exponent at +12 (see
below), and world size = PNT units × 2^shift. Aircraft, helicopters and most vehicles have shift −1
(BMP2, M1, S23 and the ejection models −2); houses 0; HOUSE5, HANGAR, TOWER, BRIDGE, SHIP,
RIVER/ROAD/HILL3/4/POOL 1; FACTORY, HOUSE7, BARGE and RUNWAY 2; TOWN 3; CITY 4; FOREST and
SQUARE1 5. In world units the SU25 spans x ±45 and z −58..40. The world maps suggest
1 world unit ≈ 1 ft (see `world.md`), which would make the Su-25 about twice its real size, so
the absolute scale is still uncertain. The game frame is left-handed if +x is to the pilot's right.
The handedness has not been checked against an asymmetric model in-game.

`pnt.py obj` writes `(x, y, -z)` and reverses the winding. It writes raw PNT units by default, or
world units with `--world`. `pnt.py info` prints the descriptor's shift and radius. The renders
are normalised to fit the frame and ignore the scale.

## EXE model block

```
descriptor (≥ 32 bytes, word aligned, DS-relative pointers):
  +0   u16   ?     0x80 most, 0x32 shadows, 0x05 town/city/square1, 0x04 spheres ...
  +2   u16   ?     looks like a bounding radius (a10 0x89, su25 0x8C)
  +8   u32   bounding radius in world units ×256 (= 1.2 × PNT vertex radius × 2^shift
             for nearly every model; OIL and OILBASE don't fit)
  +12  s8    scale shift: world = PNT × 2^shift (−3..5); +13 is 0
  +18  u16   ptr to sub-model 0 header
  +20  u16   ptr to sub-model 1 header (0 if none)
  +22  u16   0x000D (usually)
  +30  u16   ptr to the model's name string (which ends this model's data)
  (BRIDGE's +18/+20/+30 fields differ; +4..+7 and +14..+17 are not decoded)

The descriptors are found through the u16 table at file offset 0x2E210 (DGROUP-relative). It
has 106 entries, one per PNT file, in sorted-name order except that BOMB comes before BMP2.
`pnt.descriptor()` reads it. Some of them (BARGE, BOMB, BRIDGE, the houses, ...) have their face
data in far segments, but every descriptor lives in DGROUP.

sub-model header H (in DGROUP it sits right before the faces):
  +0   u8    nf    face-record count  (== PNT colour count)
  +1   u8    nv    vertex count       (== PNT vertex count)
  +2   u8[8] usually 0 (runtime scratch?)
  +10  u16   root  pointer to the draw tree (segment-relative)
  +12  u16   ?     0x02xx / 0x03xx
  +14  face records [nf], then the tree nodes
```

Pointers are offsets into the segment that holds the block. `pnt.py` gets the segment base from
the first face's self-pointer. For blocks whose records carry no pointer, it uses the position of
the tree root.

### Face records

```
u8  type     low 3 bits = primitive, bit 0x08 / 0x10 = flags (below)
u16 ref      pointer to the face whose plane decides visibility (self, or a coplanar face)
u8  col      EGA colour 0..15 (FOREST uses 0x11, so higher values exist; meaning unknown)
u8  pat      fill pattern: 0xFF solid, 0x5A / 0xA5 = 50 % dither (shadows, rotor discs, forest canopy)
... primitive-specific:
  0 polygon: u8 0, u8 n, u8 idx[n]          (n = 3..12 seen; mostly 3 or 4)
  1 line:    u8 i0, u8 i1                   (antennas, rotor shafts, parachute cords, roads)
  2 point:   u8 i                           (STARS)
  3 sphere:  u16 radius, u8 i               (SMOKE, SPHERES, KNEEL head, CHAFF r=0)
  4 callback: +3..+6 far function pointer (off:seg, so "col" and "pat" are not colours), u8 i
             (EXPLOSIO -> 1068:3c27, RUNWAY LOD1 -> 38bf:059d)
```

Flags:

* **0x10** means back-face culled. The face (or line) is drawn only if the viewer is on the front side
  of the plane of `ref`. Lines of type 0x11 are panel lines that disappear with the face they lie on.
* **0x00** means double-sided, always drawn.
* **0x08** inverts the test. A type 0x18 face is drawn when its `ref` face is *not* visible, as in
  APACHE f48/f49, which is the same hexagon stored twice with opposite winding.
  **A record of type exactly 0x08 is an invisible separator plane.** It is used only as a
  split plane in the tree. It always has EGA 7 and VGA 0x07/0x17 colours. There are 44 such
  records: 42 are split planes, 1 is unreferenced (EJECT3 f12), and 1 is a tree leaf
  (TRUCK sub-model 1, f23). The decoder does not draw them, but that leaf might get drawn.

Winding: the Newell normal of the stored index order, computed on the raw `(x, y, z)`, points out of
the visible side. This holds for 1398 of 1598 type-0x10 faces measured against the model
centroid. The rest belong to concave parts.

### Draw tree

Nodes are pointed to from `root` and from other nodes. A pointer that lands on a face record is a
leaf, and it means "draw this face if its visibility rule passes".

```
0x03  u8 n, u16 ptr[n]                  list: draw the children in order
0x07  u8 n, u16 ptr[n]                  list (only RADAR sub-model 1, maybe the rotating dish)
0x10  u16 plane, u16 A, u16 B           split: A is on the front side of plane's face
0x18  u16 plane, u16 A, u16 B           split, sense inverted (A is behind the plane)
0x00  u16 plane, u16 A, u16 B           split; both children are coplanar with the plane, so the order hardly matters
```

The renderer paints the child on the far side of the plane first. This is inferred from
geometry: for 0x10 nodes, 311 have child A on the front side, 4 have it behind, and 5 tie;
for 0x18 nodes, 74 of 75 have it behind. With this rule the tree order renders the models without sorting errors (see
`build/models/*.png`), and plain depth sorting does visibly worse (see the SU25 pylons).

The leaves do not always cover every record. A10 sub-model 0 has four type-0x10 top faces
(f2 f3 f6 f8) that are never referenced, so its far LOD draws the double-sided underside faces
instead. F117 f17, HOKUM f94 and SU25 sub-model 0 f17 are also unreferenced. SPHERES has no tree
(its root points at garbage), so the decoder depth-sorts it.

## Rendering notes / open questions

* **Colour choice.** The VGA colour comes from the PNT and the EGA colour from the EXE. The two agree in hue
  (EGA 3 cyan ↔ VGA 0x69, EGA 2 green ↔ 0x5A/0x5B). CGA/Tandy mapping is unknown.
* **Pattern byte.** It looks like an 8-pixel dither mask. The previews approximate it with alpha = popcount/8. The
  exact screen alignment is unknown.
* **Rotors** (APACHE, BLACK, HOKUM, KA27) are fans of 12 dithered triangles around the hub,
  drawn all at once as a translucent disc. The game may rotate or animate them. Not checked.
* **RUNWAY** sub-model 1 ends with a type-4 record: a far callback to 38bf:059d at vertex 8 (the "radius" 10431 = 0x28bf is the segment). That routine is an empty stub (`push bp; pop bp; retf`), so nothing is drawn.
* **Sphere and disc semantics** (screen-space circle versus ball, what `pat` means on SMOKE: 0x28/0x14/0x41)
  are unverified.
* **Not decoded:** header bytes H+2..9 and H+12, descriptor fields +0..+17, the per-sub-model
  pre-header that sits before some H blocks (it looks like a bounding box), and the role of PNT `flags`.
* The original renderer has not been located in the decompile yet. The rules above come from
  the data, so they should be confirmed against the code once the 3-D routines are found.
