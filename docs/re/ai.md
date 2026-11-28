# AI (seg 1068:4234..7494, a0f8..a759)

Port: `src/ai.c`, `src/aimath.c` (engine math), interface to the weapons stage `src/ai_ext.h`.
Verification: `tests/ai/run.sh` runs the original code under unicorn against the port
(math helpers, `ai_think` on random scenes, whole scenes through the scheduler, detection and
intercept). All addresses are 1068:xxxx unless noted.

## Objects and brains

- **Object header** (object segment DS:00ec, 0x18 bytes; 0x12 with flag 2 = no angles):
  +0 descriptor, +2 flags, +4 list link, +6/+a/+e x/y/z (s32 raw), +12/+14/+16 yaw/pitch/roll.
  Flags: 1 active/visible, 2 no angles, 8 queued for drawing (renderer, cleared after the frame),
  0x800 class object, 0x10 cleared by `world_create_object` except for class kind 5.
  The port's object header is the renderer object `robj` (`g_game.objmap[id]`).
- **Brain** right after the header (`obj_brain_ptr` 214f: obj+0x12 or obj+0x18), 0x2b bytes, or
  0x16 for "small" brains (+5 bit 0x20: populated sites/statics of class kind >= 4, no script).
  Working copy at DS:e378 (`ai_load_state` 219e / `ai_store_state` 2220, which also copy the
  header to DS:e360 and the class performance words to DS:e347).

| brain | DS | field |
|---|---|---|
| +0 | e378 | class record (DS) |
| +2 | e37a | object |
| +4 | e37c | hit points (class +0xb) |
| +5 | e37d | flags: 1 fight while scripted (attr 0x8a), 2 a hit stops the script (0x8b), 4 arrived, 8 always awake, 0x10 use the weapon's sensor (else DS:114a), 0x20 small brain, 0x40 not targetable (script f1/f2) |
| +6 | e37e | wake list link |
| +8 | e380 | last think (clock low word) |
| +a | e382 | wake time (clock_sec) |
| +c | e384 | state |
| +d | e385 | engagement phase 0 search, 1 tracking, 2 locked, 3 fired |
| +e | e386 | timeout (clock_sec; 0xfffe = until arrived, 0xffff = never) |
| +10 | e388 | weapon system 0/1 (0xff = out of ammunition) |
| +11 | e389 | rounds left in it (class +0x10/+0x11) |
| +12 | e38a | engagement timer (clock_sec; initial rand_bits(4)) |
| +14 | e38c | target object |
| +16/+18 | e38e/e390 | script segment / offset (0xffff = no script) |
| +1a | e392 | speed (s32, 24.8 units per tick) |
| +1e | e396 | helicopter nose-down offset (s8, from the speed) |
| +1f | e397 | terrain-following floor (units >> 4) |
| +20.. | e398.. | state parameters: goal packed in 5 bytes (x hi16, y >> 12 byte, z hi16) at +20, the alternate goal at +25, octant of the goal at +2a; or a target object + offset words (states 4/5), a leader brain + offset (0x15), timers |

- **Class record** (DS): +0 descriptor, +2 object flags, +6..+9 signature per seeker type,
  +0xb hit points, +0xc/+0xe weapon definitions, +0x10/+0x11 rounds, +0x12 kind (0 aeroplane,
  1 helicopter, 2 ground vehicle with a brain, 4 site (SAM/AAA), 5 static target), +0x13 pointer to
  6 words (kind <= 2; else 1): turn rate, max/cruise/slow speed, acceleration, cruise altitude
  (units), +0x16 flags (2 enemy, 4 has a brain, 8 aims in pitch). The player is class DS:1d06
  (copied to DS:e44b), never scheduled.
- **Weapon definition** (DS): +0 sensor type (0 radar, 1, 2 IR, 3 optical/gun), +1 detection gain,
  +2 detection range (<<8 raw), +4 elevation shift, +5 search retry (s), +6 seeker of the lock,
  +7 lock gain, +9 lock range, +0xb lock elevation shift, +0x10..+0x13 timers (lock, track,
  after-lock, reload), +0x14 max off-boresight angle, +0x16 model, +0x1c lead divisor, +0x21 guided,
  +0x22 firing range, +0x2a flags (8 lead the player, 0x40 slow reload).

## Scheduler (`ai_scheduler_tick` 4634)

The wake list DS:e345 is sorted by wake time (`sched_insert` 2261; while loading DS:0e4f = 0 and
inserts prepend, `FUN_1068_443e` sorts once after `mission_load_world`). Each frame all brains
with wake <= clock_sec are popped: a head in state 0x15 first pulls its leader to the front;
inactive objects ((flags & 0x801) != 0x801) are dropped from the list (`FUN_1068_736e`: lock lost,
target cleared, flag 1 off); class brains think unless DS:e35f == 0 (stream command 0x89, unused)
and the class is an enemy. Re-scheduled brains go to a pending list merged at the end
(`ai_sched_commit` 4478). The wake time is clock_sec + DS:b464 (the state's delay, clamped to
0x7ff0; the 16-bit add loses the carry, so a delay of 0xffff wakes a second early) or "now" when
the object is drawn (flag 8), brain flag 8, an aircraft with object flag 0x4000, or the viewed
object of views 7/8.

`ai_wake_object` 454a (called by the renderer for every object it queues in the main world,
1ec0:42ff / 6dfc): wake = 0, last think = now, moved to the front. So visible brains think every
frame with the frame's dt; invisible ones every few seconds with a long dt (positions jump).

`ai_kill_object` 516c (brain, event, delay): load, `ai_behaviour(event)`, store, wake =
now + delay and re-queue (or deactivate). The loader calls it with event 0 for every brain right
after creating it (before the 0x8a/0x8b flags are set).

## ai_think 472a (asm only)

dt DS:b462 = clock - last think. Movement is kinematic (no flight model): speed approaches a
target speed at the class acceleration (`6192`: 60fa max, 6102 cruise, 610a slow, 6112 stop),
heading approaches a bearing at the turn rate (`angle_approach` 2cb1), pitch/roll approach
targets at fixed rates (626e clamps pitch to +-30 deg, 62c4), and the object moves speed*dt
along yaw/pitch (`maybe_add_heading_vector` 2d2c:000c). Helicopters add the nose offset e396
around each step (65c6/65e4). Flyers without a script below 0x500 units keep above the obstacle
heights of their grid cell (`63b4`, seg 2e1c) and above their cruise altitude.

| state | name | behaviour |
|---|---|---|
| 0 | idle | wait for the timeout |
| 1 | site | turn toward the target (6600); never wakes by itself (delay 0xffff) |
| 2 | goto | fly to the goal (max speed beyond 4000 units, cruise near); arrived when the goal passes behind (octant test 5cbc) |
| 3 | goto slow | the same at the slow speed |
| 4 | attack | chase the target object + offset (max speed beyond 1500, slow within 500, else match its speed 611a); arrived within 2000 |
| 5 | follow | the same at the slow speed (escort) |
| 6 | patrol | fly between the goal and the alternate goal, swapping them |
| 7 | wreck | falling: aeroplanes pitch down and roll, helicopters spin; smoke puff every 0.5 s; on the ground: inactive, crater, explosion (sfx 9 if viewed) |
| 8 | climb | climb at 30 deg to the cruise altitude |
| 9 | wait | face the camera when near; arrived when the player has landed within 0x3c00 and is slow (rescue / meeting) |
| 0xa | take off | helicopters climb vertically to 0xfa00; aeroplanes taxi a quarter circle (10 s), line up 150 units west, roll 1000 units and climb |
| 0xb | land | descend to the touchdown z, flare, slide to the runway x, stop; arrived when stopped |
| 0xc | weave | alternate banks every 3 s |
| 0xd / 0xe | break right / left | half turn rate, pitch from 6442, bank 75 deg |
| 0xf / 0x10 | climb | 30 deg (0x10 slow) |
| 0x11 / 0x12 | pitch / dive | to the 6442 choice / 45 deg down |
| 0x13 / 0x14 | hard turn right / left | full turn rate, bank 75 deg |
| 0x15 | ride | glued to a leader brain + offset (carried objects, formation); falls back to its script when the leader dies or its state lacks flag 4 |
| 0x16 | burning | smoke every 2 s, turn east |

Epilogue: y < 0 -> 0; if the state's flag (DS:0e38[state] bit 0) allows, the weapon engagement
(6d20); then one event for `ai_behaviour`: 6 out of ammunition, 2 engagement began, 3 ended,
0 timeout, 1 arrived with timeout 0xfffe.

## Weapon engagement (6d20, named `ai_vehicle_move` before)

Only without a script or with brain flag 1. Per weapon system (switching to the second, then
e388 = 0xff): phase 0 every few seconds looks for a target (`66b2`: the current one, or the
nearest friendly brain DS:e353; detection from range, the sensor gain, the target's signature,
jammers (DS:e5f9 radar / e5fa IR), chaff/flares (DS:e629 / e623 for 10 s), difficulty, the
year/weather factors DS:e650/e655, an elevation cone, the alertness DS:e66a and line of sight;
illuminates the player's RWR, afad); phase 1 after +0x11 s tries the lock (`weapon_can_lock`
6ab6; +1 lock counter af2c); phase 2 after +0x10 s fires when within +0x22, inside +0x14 of the
nose (and of the pitch unless class flag 8) and with line of sight (`launch_weapon` 2334 with a
lead on the player, 714c); sites (kind 4) hold fire with probability DS:0e56[difficulty]/256;
phase 3 reloads (+0x13 s). Losing the lock: -1 (af62).

## ai_behaviour 51e0: events and scripts

States 7 and 1 ignore events. Event 5 (destroyed) -> state 7. Event 6 sends unscripted flyers to
the nearest airfield's landing script (`7b69`). Events 2/3 do nothing for scripted brains (2 ends
the script when brain flag 1 is set), 4 ends it with flag 2. Otherwise a scripted brain runs its
script when the timeout passed (or on "arrived" with 0xfffe):

script record = `u16 delay` (to `ai_set_wake_delay` 5104), `u8 op`, arguments:

| op | args | meaning |
|---|---|---|
| 0 | | idle (state 0) |
| 2 / 3 | 3x u24 | goto x, y, z (state 2 / 3) |
| 6 | 6x u24 | patrol between two points |
| 8, 9 | | climb, wait for the player |
| 0xa | | take off from here |
| 0xb | 2x u24 | land at x, touchdown z |
| 0x15 | u16 leader, 3x s16 | ride (offsets in units) |
| 0x16 | | burning |
| 0xee | u16 slot | destroy the slot object (explosion; ground objects: wreck, crater, score) and continue |
| 0xef | string | HUD message (4 s), continue |
| 0xf0 | u16 | mission overlay event (`mission_notify_event`), continue |
| 0xf1 / 0xf2 | | set / clear brain flag 0x40, continue |
| 0xfe | | hide the object (flag 1 off) |
| 0xff | | end: the default behaviour |

The 24-bit values are raw >> 8. The loader's resolver (`scen_resolve_script` 8074, ported in
mission.c) rewrites slot references once when attr 0x89 is read: 0xf3..0xf7 -> op 0xb at slot n
x/z (+ the stored offsets), 0xf8..0xfc -> op 2 at slot n x/0/z, 0xfd -> op 2 at the previous
object, op 0x15 slot n -> the slot object's brain. The resolver does not skip the arguments of ops
1, 3..8 and 0xc..0x14 (none of the shipped scripts use them). Airfield landing scripts (7a54):
goto 1000 units high 10000 south of the runway, land, wait 30 s, hide.

Default behaviour (no script): sites -> state 1; other non-flyers -> idle forever; flyers in
state 0 -> take off; flyers without a target -> patrol 10000-unit legs in a random direction at
0x56400 (or climb first); enemy flyers whose target left the mission rectangle -> go to it,
clamped; otherwise a dogfight choice by distance, mutual aspect and random numbers (DS:0e50
difficulty): attack with a random offset (4), break turns, weaves, climbs, dives (0xc..0x14).

## Detection and intercepts

`player_detection_update` a13f (every 2 s): DS:e60a = player inside the 0x88 rectangle
(x/z min/max DS:e61f/e625/e62b/e633; when it leaves, enemy attackers go to the clamped last known
position DS:e659). Any radar illumination (e64c) or lock (e66b) on the player sets DS:e64b (alert)
and e654 (tracked) and records the position; when no longer tracked, all attackers of the player
go to the last known position. `FUN_1068_a2fe` (a friendly object attacked) raises the alertness
and may set tracked with probability DS:1dd8[difficulty].

`enemy_intercept_dispatch` a360 (every DS:1dde[difficulty] s while alerted): if fewer than
DS:1de4[year*5+difficulty] brains are after the player, the nearest unscripted enemy flyer on
patrol (state 6) is sent: attack the player if tracked and in the zone, else go to the last known
position at 0x56400. If an airfield (not within 4000 units of the player) is 10000 units closer, a
dead aircraft on the global list is reused instead: a random fighter class (917b, far table
2b78:0133 by difficulty), at the runway, through `ai_kill_object` -> take off.

## Random numbers

All AI draws use the game RNG (1ec0:8f08). **Mission init:** besides the loader's rand_bits(4)
for brain +0x12 (`maybe_ai_init_brain` 4336) and for the wake time (overwritten by
`ai_kill_object`), the first `ai_behaviour` pass draws nothing: no-script brains take the default
branch in state 0 (take off / idle / site), scripts start with movement ops. Draws in flight:
target search (66b2: rand8, rand_bits(5) retries), engagement (site hold fire), the dogfight
choice and offsets (55ee..5a34, 5a3c), 6442 altitudes, the intercept spawn class (917b) and its
brain roll, a2fe.

## The player's wreck

`player_crash_begin` 9862(smoke): DS:d974 = 1, the player's brain gets state 7 with the yaw/pitch,
smoke timer (or never), a negative speed is reversed; after an FM crash 2e81 sets the brain speed
to 0 first. `player_wreck_update` 98e1 runs `ai_think` every frame (last think = now - dt), winds
the FM's +0x1a8 up to 0x6400 and calls `player_death_finalize` 97e8.

## Port notes

- Object/brain pointers in brain fields hold mission ids; script "segments" are indices into the
  port's script table. Everything else is byte-exact (tests/ai compares the working copy field by
  field, the RNG state, the threat counters and every weapon/effect call).
- Known stray reads kept: out-of-ammunition brains read the weapon table past its end (lands on
  DS:0118/011a, modelled); the intercept spawn copies a stack template for brain +0x1e/+0x2a
  (zero here).
- `src/ai_ext.h` lists what the AI needs from the weapons stage (launch, threat counters,
  explosions, smoke, craters, ground kills, messages, sounds).
