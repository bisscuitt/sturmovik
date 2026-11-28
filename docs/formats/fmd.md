# su25.fmd / su25.fme: the flight-model state block and its curves

`su25.fmd` (698 bytes) is loaded verbatim by `fm_create` 34b6:0042 and *is* the live state of the
player's flight model (far pointer DS:e5fb; `fm_update` keeps it in DS:e77e). `su25.fme` (576 bytes)
holds 16 envelope curves. Both are read by the C port in `src/fm.c` (exact port, emulator-verified,
see `tests/fm/`). Everything below was established from the code of seg 34b6; offsets are block
offsets, "L" = s32, "W" = s16, "B" = s8. Values are 24.8 fixed point unless noted.

## Records (0x20 bytes)

Most dynamic quantities are records:

| +   | meaning |
|-----|---------|
| +0  | value |
| +4  | target (31ac moves the value toward it) |
| +8  | max (also the upper wrap bound for angles) |
| +0c | min (lower wrap bound) |
| +10 | rate: approach rate / positive accel limit / stick authority |
| +14 | return rate (26be: centre at this rate) / negative accel limit |

Record helpers: 31ac approach (value moves toward +4 by rate·dt/256, snapping), 26be centre
(target 0 at rate +0x14), 2750 pull back into [min,max] at rate +0x10, 27c7 clamp, 280c/28ce
stick·rate/110·dt (280c negated), 2990 = 2a5b clamp the target to [min, max·stick/110] (or
[min·stick/−110, max]), 26df scale by sin(speed·8/256 deg) below speed 90 (control authority),
3239 wrap between max and min, 1ff2 integrate an acceleration clamped to [−(+0x14), +0x10] and
then 2750.

| off | record | notes |
|-----|--------|-------|
| 000 | roll input / body roll rate p | stick x via 28ce into the target, rate 0x10; damage 4 lowers +8 (min 0x0a00) |
| 020 | pitch input / body pitch rate q | stick y (negated, 280c); on the ground the value itself |
| 040 | yaw input / body yaw rate r | stick x (negated); 1666 sets it to the coordinated value sin(roll)·L(48)·cos(pitch) |
| 060 | Euler rates: +0 roll, +4 pitch, +8 heading (3 longs, 3364) | |
| 06c | turn heading rate (1666, record bounds +8/+0c) | copied to +0x68 every frame |
| 08c | roll angle, deg, wraps ±180 | object +0x16 = roll>>5 (1/8 deg) |
| 0ac | pitch angle, wraps ±90 (looping mirrors pitch and flips roll/heading) | object +0x14 = (pitch + B1a1<<8)>>5 |
| 0cc | heading, wraps ±180 | object +0x12 = −heading>>5 |
| 0ec | forward airspeed (+0xed = int part used everywhere) | min −32 (tail slides), copied to brain +0x1a |
| 10c | side speed | |
| 12c | vertical body speed, + = down | 0x12d int part checked at touchdown |
| 21e | angle of attack, deg | driven by the G record (2331) |
| 23e | load factor − 1 (G record; HUD shows G = (v·100+0x6400)/100/256) | +0x23f+1 selects the .fme curve |

## Scalars

| off | type | meaning |
|-----|------|---------|
| 14c,150,154 | L×3 | world velocity z (north), x (east), −y (329d body→world through matrix_from_angles); DS:010a = −0x154 (climb) |
| 158 | L | vertical gust offset (2cfa) |
| 15c | L | cleared on touchdown |
| 166+2k | W | throttle presets for keys '1'..'5' (k = key): 0, 15, 30, 45, 100 % |
| 16c | L | gravity |
| 178,17c,180 | L×3 | this frame's displacement z, x, −y (35cf, applied by 2b26) |
| 184 | L | turbulence height band; +0x185 W used as percentage above it |
| 188 | W | turbulence strength |
| 18a | W | current gust (random(a) − a/2) |
| 18c,190 | L | next gust time, gust end time (game clock) |
| 194,196 | W | wind direction (random(8)·360) and strength (random(10)), set by 2e81:005f; unused by 34b6 |
| 198,19a,19c | W | touchdown limits: |speed| < 200, |side| < 20, |vertical| < 40 |
| 19e,19f | B | touchdown limits: |pitch| < 35°, |roll| < 10° |
| 1a0 | B | gear geometry slope (ground pitch limit; 0716 subtracts 1a1 at create) |
| 1a1 | B | pitch trim/incidence offset, deg (slews by 4 toward 2b7 each frame in flight) |
| 1a2 | L | wheel travel: airborne above gear height + 0x1a2 |
| 1a6 | B | gear down ('g', only in the air, not when damage bit 8) — renderer OBJ_GEAR |
| 1a7 | B | airbrake ('v', not with damage bit 0x10): drag d/2, stall speed ×½ curve, +50 % speed in stall check |
| 1a8 | record-like | engine thrust %: +0x1a8 value, +0x1ac throttle (target), +0x1b0 max (100), +0x1b4 min, +0x1b8 spool-up rate, +0x1bc spool-down rate, +0x1c0 max when engine damaged (damage 1 subtracts), +0x1c4 '6'-key cap when damaged, +0x1d2 spool timer, +0x1d6 spool delay |
| 1e2 | L | reference force (thrust/drag scale) |
| 1fa | L | fuel (= +0x202 base 750 + DS:2cc2 extra, 500 per drop tank); burn every 256 ticks: (L20a>>8)·ticks/256·thrust/100; empty → message 3bc8:01ce, throttle 0 |
| 1fe | L | fuel burn tick accumulator |
| 20a | L | fuel flow |
| 21a | W | thrust coefficient |
| 21c | W | mass (forces / mass = accelerations DS:e7ca..) |
| 25e,260 | W | induced drag divisor; altitude below which the stall check is relaxed |
| 262 | L | lift coefficient (damage 0x20 lowers it) |
| 266 | L | drag coefficient (damage 2 raises it; doubled while overspeed, saved in 26c) |
| 26a,270 | W | engine factor (0 above the ceiling = flame-out, restored from 270) |
| 272 | W | stall: pitch target (deg) for 0xb0 |
| 276,278 | W | stall duration (ticks) / remaining |
| 27a | W | wheel-brake coefficient |
| 27c | L | height of the surface under the aircraft (landable object top or 0) |
| 284 | L | gear height = model descriptor +0x28 (Su-25 0x1000) |
| 288 | char[] | "su25": base name, +".fme" (DS:2cc4) for the curve file |
| 298 | L | clock of the previous update (dt = clock − this, ≥ 1) |
| 29c | far | player object |
| 2a0 | W | collision result returned by fm_update: 0, −1 on the ground, or the hit object |
| 2a2 | far | the .fme curves |
| 2a6 | W | status: 0 off, 1 on ground, 2 crashed, 6 flying, 7 stalled (8 = engine frozen) |
| 2a8,2aa,2b0 | W,W,B | previous status, the one before, "changed this frame" (also 2b4 bit 0) |
| 2b2 | W | damage bits (1 engine, 2 drag, 4 roll, 8 gear stuck, 0x10 airbrake stuck, 0x20 lift) |
| 2b4 | B | flags: 1 status changed, 4 set by player_aircraft_create, 8 engine damaged (thrust scaled by 1c0/1b0), 0x10 wheel brakes ('b') |
| 2b6,2b7 | B | trim (1a1) at create: on-ground value / flight target |
| 2b8 | W | trim slew counter |

## su25.fme

16 curves of 0x24 bytes: `+0 id (s8), +1 points, +2 index of the stall/max-speed split, +3 index
of the ceiling point, +4.. 8 × (W speed, W altitude)` where altitude is raw y >> 11. The id is the
load factor: curve `G+1` (G = +0x23f) is used, ids −4..10. Each curve is the flight envelope for
that G: points 0..[2] the stall boundary (speed rising with altitude), [2]..[3] the ceiling, [3]..
the maximum speed. 1596 returns 1 stall (1168), 2 above the ceiling (127f, engine flames out:
message 3bc8:0246), 3 overspeed (138a, drag doubled). Interpolation 1136:
`(x − xa)·(yb − ya)/(xb − xa) + ya` with muldiv. Curve 1's first speed (150) is the minimum
speed for lift (1d93).
