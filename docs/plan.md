# Plan

The approach is a faithful reimplementation that uses the disassembly as its reference, not a byte-matching decompile.
The new engine is C17 + SDL3. It renders the original 320×200, 256-colour look by default and loads data from the user's original files.

## Phase 0: Setup ✅
- git repo, `.gitignore` excludes EA data
- headless/silent DOSBox harness (`tools/dosbox-headless.sh`) for reference captures
- Ghidra 11.0.3 headless pipeline

## Phase 1: Asset tools ✅
- [x] EALIB + LZSS (`docs/formats/ealib.md`)
- [x] EXEPACK unpack (`SU25_UNP.EXE`: 2247 relocs, entry 0000:0018 = MSC crt0, DGROUP = 0x31d7)
- [x] PXPK pictures → PNG (`tools/pxpk.py`, all 51, 3 colour depths)
- [x] PNT models → OBJ + preview (`tools/pnt.py`, 106 models; faces+BSP live in the EXE)
- [x] fonts (`tools/fnt.py`), cockpit masks (`tools/msk.py`); `frg-*.bin` unused by the game
- [x] worlds `*.w` + missions `*.S` (`tools/world.py`, `tools/mission.py`; .S = placement stream + native x86 hook blob), `scenario.bin`
- [x] `su25.fmd` (live flight-model state block) / `su25.fme` (16 envelope curves): `docs/formats/fmd.md`
- [ ] music `*.SNG` + `ADLDRIVE.DRV` (play via OPL emulation)

## Phase 2: Analysis ✅ (first pass)
- [x] import + auto-analysis: 1002 functions, about 160 KB code
- [x] DS=DGROUP pinned, 804 strings, near-call fixups for the 64K-straddling segs (`tools/ghidra/*.py`)
- [x] runtime separated (only seg 1000 is MSC; most low-level code is EA's asm library); 747 functions + 215 globals named (`docs/re/names.tsv`)
- [x] subsystem map → `docs/re/subsystems.md` (renderer 1ec0:3e5a, flight model 34b6:1005, game_main loop order, sound driver ABI, 256 Hz timer, copy protection + `tools/patch_protection.py`)
- [ ] still open: flight-model internals, AI (1068:472a/51e0/6d20), mission hook semantics, .sng format

## Phase 3: Engine (`src/`, C17 + SDL3), started
Done: EALIB/LZSS, PXPK pictures, DeluxeFont text, 8-bit framebuffer + palette, headless screenshot mode, copy-protection screen (**pixel-identical** to DOSBox, `tools/shotdiff.sh`).
Front end (`src/gfx.c`, `text.c`, `input.c`, `rng.c`, `career.c`, `mission.c`, `frontend.c`), all **0 px** against DOSBox
(`tools/frontend_regress.sh`, 24 cases):
- [x] shared UI layer: fills/dither, transparent/opaque blits, bevel popups, prop + 4x6 text, word wrap + paging,
  report template engine (codes 0..0x14), `edit_text_line`, `popup_ask_key`, `draw_rank_and_medals`
- [x] su25.cfg + pilot records (`$XDG_CONFIG_HOME/sturmovik/su25.cfg`, `--cfg`; falls back to reading `<data>/su25.cfg`)
- [x] roster, Pravda, mission select, briefing pages, campaign map, weapons loadout; `--screen frontend` chains them
  like `game_main`, starting with the title sequence 2c44 (`src/title.c`, `--no-intro`) and, with `--protect`, the copy protection
- [x] headless testing: `--keys` (scripted DOS key codes; the frame shown when they run out is saved to `--shot`)
  and `--picks` (results of the game's RNG calls, to reproduce a capture)
- [x] debrief: solitude/funeral pictures, promotion offer, MISSION OUTCOME pages, return to mission select/roster
  (`--screen debrief`); success path (brag, square, medal, promotion) captured with a test EXE that forces
  the raw score (`build/re/SU25_SCORE10K.EXE`) and mirrored with `--raw-score`; 28 more cases, all 0 px
- [x] mission runtime (`feature/mission-runtime`): `src/mission.c` ports load_scenario_file 1068:81d2 (one
  placement for the front end and the renderer), `src/overlay.c` runs the mission code blobs on the shared 8086 core `src/x86.c` (briefing text,
  kill/event hooks, debrief score), evaluate_mission_end / score_mission / medals, apply_loadout

3D renderer (`feature/renderer`): `src/exe.c` (EXEPACK unpack of the user's SU25.EXE), `fixmath.c`, `model.c` (PNT + EXE faces/trees via descriptors), `world.c` (the renderer's view of the mission loader's objects), `render.c` (render_view: camera, frustum, grid, LOD, sort, horizon), `render_obj.c` (draw_object: shift-table/CSD vertex transform, side cache, draw tree, clip, primitives), `raster.c` (2D primitives, emulator-verified byte-identical to the original), `view.c` (`sturmovik --view`: headless `--shot` or fly-cam).
- [x] render accuracy (`feature/render-accuracy`): whole frames of the headless game equal the original's pixel for pixel. `tests/render/emugame.py` runs SU25_NOPROT.EXE under unicorn (`tests/render/dosemu.py`: a small deterministic DOS PC) with the port's `--keys/--picks/--flight` inputs; `tests/render/run.sh` compares the scenarios in `tests/render/scenarios/` (all views, night, take-off, looking around, MEDIUM/LOW in flight, target views, 41 frames: 0 px) and a seed-fixed session also against DOSBox (5 views, 0 px). What it took (subsystems.md §4 "Renderer details"): the original world lists (creation order, STARS/SPHERES, 43 group objects), the render context (stride-8 time slicing, the 50-entry view cache, skip-once/partial flags, record buffer, tracked objects, one stride-1 frame after a view switch), the image cache, the detail-level state machine, the horizon's y term, SPHERES' flags, the exact camera table / look rotation / look marker, the HUD in outside views for a fresh config (cfg bytes 7/9), lights/rotors/pre-draw hooks.
Flight model (`feature/flight-model`): `src/fm.c` is an exact port of seg 34b6 (bit-identical to the original under emulation, `tests/fm/run.sh`); `sturmovik --fly` / `--fly-script` (view.c) flies it with the renderer.
- Open: the radar dish rotation (DS:92f2 is updated each frame but its reader, probably the RADAR model's compiled vertex code, is not ported); the image cache assumes far_alloc never fails; the aircraft shadow pool and the weapon pools are created in the port's order (they sit at the tail of the global list, so this matters only while they are active); `sturmovik --view` renders with a still context (stride 1, no cache). The former "Brody residuals" (forests, river side, tower distance) were the missing groups/time slicing/cache and are gone in the game flow.
Game loop (`feature/game-loop`): `src/game.c` ports game_main's sim loop (1068:02c1..14a9) and the front end now chains roster → … → loadout → **flight** → debrief → mission select/roster (`--screen frontend`, also the default interactive launch).
- [x] clock (game_clock_tick 1068:ae28: real 256 Hz ticks, clamp 1..128, `T` doubles), the key switch 1068:046a (all in-flight keys), stick nudges/joystick/gamepad, views F1..F10 (camera table 1068:11b4), player_aircraft_update + crash/wreck/death (+4 s), ejection seat + parachute (1068:e091/e1b2), waypoint check 771a, Ctrl-P/Q/R/C, mission end (DS:cd88), end-of-mission evaluation
- [x] in-flight menu bar (seg 2d62; menu region 0 px against DOSBox, `build/shots/game/`)
- [x] collision + runway hooks (`src/collide.c`, seg 32e6 + 1068:7c52/7d7e/7cdb, emulator-verified: `tests/collide/run.sh`)
- [x] HUD (`src/hud.c`, draw_hud 1068:b1ae; 0 px in 46 captures, `tests/hud/regress.sh`) and cockpit (`src/cockpit.c`, 1068:c6aa..d884; panel 0 px, instruments fitted to 28 in-flight captures, `tests/cockpit/regress.sh`): subsystems.md §6. The game loop's first frame of the p-series session equals DOSBox p9 over the whole frame (`tests/game/inflight_regress.sh`)
- [x] tests: `tests/game/run.sh` (outcomes: Ctrl-Q, crash → funeral, hop landing, eject, menu end), `tests/game/full_run.sh` / `crash_run.sh` (frames of a whole run)
- [x] weapons (`feature/weapons`): `src/weapons.c` (stores, fire_weapon, projectiles with guidance and hit rolls, targeting + views F7/F8/F10, flares/chaff/jammers, explosions drawn by the EXPLOSIO callback, smoke, craters, projectile_detonate with kill scoring and wrecks, threat counters), `src/damage.c` (player_take_hit, damage_effects_tick), `src/geom.c`; the seeker/geometry maths and player_take_hit are bit-exact under emulation (`tests/weapons/run.sh`), explosions/flares/chaff/missile/designator compared with DOSBox (build/dosbox-weapons/shots); a headless ARTIL strike kills the five guns and gets the success debrief
- [x] AI (below)
- [x] polish (`feature/polish`): title sequence 2f5e:2c44 with its music, chained before the roster (and after Esc in the roster) like game_main, `--no-intro`/`--intro`, any key skips (`tests/title/run.sh`: credits phase 0 px, moving phases within a few px of frame-time-dependent positions); copy protection chained after the title with `--protect` (game RNG random(0x9f); three misses quit); screen shake on player hits (382d); the aircraft shadow pool 1068:9e9e; HUD "OUT OF FUEL" checked against a capture (tests/hud h30/h31). The broken-glass gauges (1068:1cf6/1d16/c688, sfx 0x0e) have no caller in the EXE: dead code, nothing to port
1. platform: window, 8-bit framebuffer + palette, input, timer, OPL audio
2. assets: C ports of the Python decoders
3. UI/career: roster, briefings, Pravda/medal/funeral screens
4. 3D software renderer, compared screenshot-by-screenshot with DOSBox
5. flight model → weapons/damage → AI → mission scripts

## Phase 4: Modern extras
Higher resolution and widescreen via an optional GL renderer, remappable controls, analogue sticks, readable save files.

## Notes
- The copy protection is a manual word lookup. Answers are in `strings2.bin` (English word + transliterated Russian in the Cyrillic font's encoding), e.g. ЭКИПАЖА = "cockpit".

## Hand-off: renderer (render accuracy)
- **Testing.** `tests/render/run.sh` (in `tests/run_all.sh` as `render`, emu). A scenario is a `--flight` script with `# picks:`/`# keys:` headers and `FRAME shot NAME` lines; the original's frames are cached in `build/shots/render/emu/<scenario>` (`--refresh` remakes them). `emugame.py --trace FRAMES` prints the original's draw list, polygons and spheres like `RDEBUG=1` does for the port (see the script headers); `RDUMPW=1` dumps the port's world lists.
- **Rules for other stages.** Objects must be created in the original's order (the renderer slices lists by position). New effect objects call `render_track()`. A view change calls `render_view_switch()` (set_view_mode does). Detail changes go through `render_set_detail(world, level)` (no rebuild). Headless menus/pauses take the keys of the current frame first.
- **Not the renderer's but found here:** fresh configs have cfg bytes 7 and 9 = 1 (HUD in outside views); after every in-flight menu choice the original also re-runs maybe_init_mission_stats (seeker effectiveness, not re-run by the port) and apply_time_of_day (done); collide.c treats every populated group as a group, the original only the first 43 (beyond 43 the original has plain objects, so collision results there may differ; not checked).

## Hand-off: front end → gameplay/renderer
- **Map positions.** Positions are file units <<8 (raw). The map uses pos>>16: x = (x>>16)*211/1031 + {3,98,61}[year] - 4, y = 0xb6 - (z>>16)*183/1031.
- **Regression.** Run `tests/run_all.sh` (everything) or `tools/frontend_regress.sh` after any front-end change (52 cases incl. the end of mission, all 0 px).

## Hand-off: mission runtime → game loop (`src/mission.h`)
- **Init.** `mission_init(file, year, tier, ticks)` = the loading part of mission_init 1068:aad5 (rand16 reseed, weather, player + shadow = objects 1 and 2, `199N.w`, the `.S` with its overlay). `g_mis` holds everything game_main needs: objects (`mis_obj`: class, descriptor, raw position, heading, global/brain/objective flags, slot, AI script), player start `start` (already 1500 units back) and `start_heading`, landing point, slots (`slot_obj`/`slot_name`/`slot_pos`), map waypoints, airfields, airbases, friend brains, variant, title, flags (no_score 0x8a, debrief_flag 0x8b). `mission_make_briefing()` runs entry 0 (the front end does both in `frontend_load_mission`).
- **Loadout.** `mission_apply_loadout(hardpoints, reset)` fills `g_stores` (station defs/rounds/per-shot, flares/chaff, selected station); `g_stores.fuel_bonus` is the drop-tank fuel for fm_create.
- **Per frame.** `mission_notify_kill(obj_id)` when an object dies (calls entry 1 only for slot objects), `mission_notify_event(code)` for the event hook. The mission end time DS:cd88 is game-loop state (0xffff at start, clock+4 s after death, 0 for Ctrl-Q).
- **End.** Set `g_career.fate` (DS:e3a3), `ditched` (DS:bab4), `damage`, `kills`, `superior`, `mission_score` (in-flight points), then `mission_evaluate_end(&in)` with the player position and FM status, then `debrief_screen()` (front end) which runs entry 3, `mission_score`, the pictures and the report; afterwards mission select if `g_career.p.active`, else the roster.
- **RNG.** All calls go through rng.c in the game's order; `--picks` needs 12 (13 without Pravda) values for mission_init before the first placement pick, see `tools/frontend_regress.sh`.

## Hand-off: flight model → game loop / HUD (`src/fm.h`)
- **Create.** After mission_init: `fm_place(&fm, start.x<<8, desc_su25+0x28, start.z<<8, heading)` then `fm_init(&fm, fmd, fme, gear = desc+0x28, extra_fuel = g_stores.fuel_bonus)`; set `world_min/max_x/z` (0 .. DS:1dfa/1e06[year]), `clock`, `+0x298` (the first dt) and the hooks: `collide` (32e6:014e, still to port; default none = flat ground), `runway_a/b` (1068:7d7e/7c52 distances to the mission's runway lists, <= 0 = on a runway; default "no runway" = every touchdown is a crash), `near_home` (7cdb), `message`, `sfx`.
- **Per frame** (game_main order: input, then player_aircraft_update): `fm_set_stick(x, y)` with the DS:d95c/d95e semantics (±110; keyboard control nudges by 36), keys the in-flight switch does not handle → `fm_key`, set `fm.clock`/`clock_sec` from the game clock and call `fm_update` (or `fm_step(ticks)`). The return value is +0x2a0: an object id means a collision (player_aircraft_update then kills/explodes). Status 1→ landing sfx, 2 → crash (`fm_status`). Damage: `fm_damage(what, pct)`, stick limits `stick_lim[]`, offsets `trim_x/y`, `ejected`.
- **Outputs.** Player object: `fm_x/y/z`, `fm_heading/pitch/roll` (1/8 deg) → renderer `robj`; `fm_gear_down` → OBJ_GEAR; shadow = x, 0, z, heading. HUD: `fm_speed_kts` (SPD), `fm_gload` (G = (v*100+0x6400)/100/256), `fm_climb`, `fm_fuel`, `fm_thrust`/`fm_throttle`, `fm_brakes`, `fm_airbrake`, `fm_ground_height`; raw fields via `fm_l/fm_w` (fmd.md).
- **Frame time matters.** The original caps updates at >= 5 ticks; with exactly 5 ticks per frame the aircraft never rotates. Feed the real elapsed ticks (as `--fly` does) rather than a constant 5.

## Hand-off: game loop → weapons / AI / sound (`src/game.h`)
- **Entry.** `game_run(fb)` after the loadout (frontend.c); it returns after the mission end with `g_career` fate/ditched/landing set (`mission_evaluate_end`), then the front end runs `debrief_screen()`. State is `g_game` (DS globals named in game.h).
- **Loop order** (game_main): `game_clock_tick` → end check (`clock_sec > mission_end`) → keys (`handle_key`, the switch 1068:046a) → `player_update` (FM, crash) → shadow → *[ai_scheduler_tick 4634, damage_effects_tick dcbf, maybe_update_player_signature 9720, player_detection_update a13f]* → `waypoint_reached_check` → *[enemy_intercept_dispatch a360, blink lights 38bf:016e]* → camera → render → `hud_draw` → cockpit → *[sound_update_frame]* → present → *[projectiles 24a4, explosions 39fd, smoke 9aeb]* → `eject_update` → *[smoke emitters 9dc4, decoys 93da]*. Bracketed calls are the stages still to port; each has a comment at its place in game.c.
- **Time.** dt = real ticks since the last frame (`g_game.frame_dt`, 1..128). Interactive play waits for >= 6 ticks per frame (`--min-ticks`; the FM cannot rotate at <= 5); headless `--flight` runs use a fixed `--ticks` (default 6).
- **Hooks for weapons (done, see the next section):** Space → `fire_weapon` 1068:33dd, D/F flares/chaff, Enter/a, '/s target cycling (`g_game.target_cycle_req/alt`, target DS:0118 = `g_game.target`, DS:011a = `target_prev`; views F7/F8/F10 need it), `g_stores` (stations, rounds; Ctrl-R rearms), `collide_segment()` for projectiles, `collide_set_dead/flags/desc/pos()` for destroyed objects, `mission_notify_kill(id)` / `mission_notify_event(0x45)` for the overlay, explosions at the crash/eject points (`player_explode` is a comment).
- **Hooks for AI:** objects are `g_mis.obj[]` (id = index+1) and their renderer copies `g_game.objmap[id]`; moving objects must update both (and `collide_set_pos`). The wreck fall (`player_wreck_update`) is AI state 7 through ai_think (done, see below). DS:e60a (player detected) feeds `mission_evaluate_end`.
- **Sound** (src/sound.h): sound_init/sound_audio_open (interactive only)/sound_set_flags at flight start, sound_shutdown at the end, mute around menu/pause/map, `sound_update_frame` each frame (lock/launch counters and the views 7/8 subject fields are still 0: AI/weapons stage), touchdown sfx 0, crash/eject sfx 9, clicks `sound_camera`, gear/airbrake `sound_gear`. Still to call: `sound_weapon_fired`, `sound_impact_near`, player-hit sfx 0x10/0x0f/9.
- **Testing.** `--flight FILE` lines `FRAME key K` (char, 0xNNNN or names: Enter Esc BS Space arrows Home End PgUp PgDn Kp5 F1..F10 sF4 sF5 sF6 sF9 CtrlC/P/Q/R), `FRAME stick X Y`, `FRAME shot OUT.ppm`, `FRAME end`; `--shot-dir DIR --shot-every N`; `SU_GAME_TRACE=1` prints the flight every 25 frames.

## Hand-off: weapons → AI (`src/weapons.h`, `src/damage.h`)
- **Objects.** Weapons address mission objects by id (g_mis index + 1, the player is 1) and read their position/attitude from the renderer copy `g_game.objmap[id]`, their runtime flags from `collide_flags(id)` (the active bit from the robj) and the class from `g_mis.obj[id-1].cls`. Moving AI objects must keep the robj and `collide_set_pos` current; weapons update the player's collision copy itself before testing projectiles. Hit points (brain +4 = class +0xb) live in weapons.c (`weapons_object_hp`).
- **Firing.** `weapons_launch(def, launcher_id, speed, pos[3], heading, pitch, target_id)` = launch_weapon 1068:2334 (speed = the launcher brain +0x1a, 24.8 raw per tick; a guided def homes on target_id; a target of 1 = the player raises the missile-warning counters DS:e673 until the missile is gone, decoyed or lost). Play `sound_weapon_fired(def model)` only where the original does (6d20: for the subject of views 7/8). `weapons_can_lock(aspect, target, launcher, def)` = 6ab6, `weapons_hit_probability(target, launcher, def)` = 28f2.
- **Warnings.** `weapons_threat_lock(def, +1/-1)` = af2c/af62 (DS:e66b, the caller checks "brain target == player, state 2/3"), `weapons_threat_illuminate(def)` = afad (DS:e64c for 3 s). The counters are `g_threat_lock/illum/missile[4]` (cockpit.h) and feed the cockpit lamps and `sound_frame_in` (radar = [0], IR = [2]). Damage byte 0x18 (RWR) clears them.
- **Effects.** `weapons_explosion(pos, smoke, big)` = spawn_explosion 389f, `weapons_crater(x, z)` = 38bf:036d, `weapons_object_wrecked(id)` = maybe_score_ground_kill b02b (wreck model, class 0x1d74, flags & 0x4aff). `weapons_flare_until()` / `weapons_chaff_until()` = DS:e623/e629; jammers are `g_game.jammer_a/b` (DS:e5f9/e5fa).
- **Hooks the AI installs** (`g_weapons_ai`, optional): `ai_kill(id, how)` = ai_kill_object(0, how, brain) 516c, called with 4 on every projectile hit of an AI-brain object and 5 when an airborne aircraft/helicopter is destroyed (kill counters and score are already done; the AI runs the falling wreck and calls `weapons_object_wrecked` + explosion/crater on impact; without the hook the object is wrecked at once); `enemy_killed(pos)` = enemy_killed_alert a2fe (DS:e62a alert, detection roll).
- **Player damage.** Hits on the player go through `damage_player_hit` (player_take_hit d901): systems, stations, engines, HUD, wounds; `damage_tick` runs damage_effects_tick dcbf in the loop. `game_player_crash(g, from_air)` is player_crash_begin for them.
- **Testing.** Flight scripts accept two test aids: `FRAME place DX DZ HEADING` (park the aircraft at the start + DX, DZ units) and `FRAME launch ID DEF` (object ID fires weapon DEF, hex, at the player). `SU_WPN_TRACE=1` logs launches, detonations and player hits; `SU_DEBRIEF_TRACE=1` the debrief decision. `tests/weapons/run.sh` (PY= unicorn python) runs the emulator comparison and the strike/hit scenarios.

## Hand-off: AI (`src/ai.h`, `src/ai_ext.h`)
- **Setup.** `ai_init(g->objmap, g_mis.nobj, &g->world)` after `collide_init` builds the brains from `g_mis` (class, the loader's +0x12 roll `brain_r12`, wake roll, resolved 0x89 script, 0x8a/0x8b flags, populated sites get small brains), sets the class objects' flags (class +2 | 0x801, no static bit for brains), runs the loader's first `ai_behaviour` pass and sorts the wake list. `ai_rebind` after `world_rebuild`; `ai_free` at the end.
- **Per frame** (game_main order): `ai_env_update` fills `g_ai_env` (clock, view, targets DS:0118/011a, last frame's camera DS:de46/de4e, jammers, flare/chaff times, the FM's brain speed, detail, weather) -> `ai_scheduler_tick` -> damage/signature -> `ai_detection_update` -> waypoints -> `ai_intercept_dispatch` (clears g_game.target/target_prev when it reuses the object). The main render_view sets `g_render_drawn = ai_wake_robj` (1ec0:42ff/6dfc -> 454a).
- **Objects.** The AI writes the robj (`g_game.objmap[id]`) and calls `g_ai_on_store(id)`: game.c moves the collision copy (`collide_set_pos`, `collide_set_dead`, `collide_set_desc`) and `g_mis.obj`. Brain bytes: `ai_brain(id)` (original layout, object/brain pointers as ids); +4 is the class hit points but weapons.c keeps its own HP table.
- **Weapons/effects** go through `src/ai_ext.c` -> `src/weapons.h` (launch, threat lock/illuminate, explosion, smoke puff, crater, wreck). The weapons stage calls `ai_kill_object(id, 4|5, 0)` (hits, shot-down aircraft fall as state 7 and are hidden on impact like the original; no wreck model) and `ai_enemy_attacked(pos)` (a2fe) through `g_weapons_ai`.
- **Player crash.** `game_player_crash`/the FM crash call `ai_player_crash_begin(smoke, speed)` (speed 0 after an FM crash, 2e81:01ed); `player_wreck_update` calls `ai_player_wreck_update` and winds FM +0x1a8.
- **Testing.** `SU_AI_TRACE=N` dumps every brain each N frames (`ai: f ... obj ... st .. eng ..`); `tests/ai/run.sh` (PY = unicorn python) compares the math, `ai_think` on random scenes and whole scheduler/detection/intercept runs with the original; `tests/ai/run.sh fly` runs headless flights (SAM sites lock and launch at the player; the CONVOY trucks drive and the airfields' aircraft take off and patrol). The AI draws random numbers in flight like the original, so RNG-dependent expectations (e.g. tests/weapons/strike.sh player_hits) shift when AI behaviour changes.
- **Open.** The blinking lights/rotating radar 38bf:016e are not ported (renderer); the aircraft shadow pool 9e9e is (game.c `ac_shadow_update`, brain +5 bit 8 = has a shadow); the DS:0e4f/garbage-template quirks are kept or documented in docs/re/ai.md.

## Housekeeping (`chore/housekeeping`)
- **One 8086 core.** `src/overlay.c` no longer has its own decoder: it runs the mission overlays on `src/x86.c` (same core as the sound drivers). x86.c gained three optional hooks (`memchk` to refuse accesses -> error 5, `opcount` histogram, `trace`); overlay.c uses them for its strict memory map, the `--overlay-test` opcode coverage and `overlay_set_trace`. Unknown opcodes still stop the run (x86 error 1). Verified: `--overlay-test -v` output byte-identical to before (31 missions, 53 briefings, debrief expectations), `tests/sound/compare.sh` identical, `tools/frontend_regress.sh` 52/52 at 0 px. Test shims that compile `overlay.c` (tests/ai, tests/collide) now also link `x86.c`.
- **One test runner.** `tests/run_all.sh [--quick] [--no-build] [--only a,b] [--list]` builds with cmake and runs frontend, game, inflight, hud, cockpit, pad, strike, ai-fly and (with unicorn and `build/re/SU25_UNP.EXE`) fm, collide, sound, weapons, ai; prints a PASS/FAIL/SKIP table, exit 1 on any failure. `--quick` skips cockpit (~100 s). Logs: `build/test-logs/`.
- **Python.** Every script that needs it sources `tests/pyenv.sh`: `$PY` (alias `$PYTHON`), else `.venv/bin/python`, else `python3`. `tools/setup-test-env.sh` creates the git-ignored `.venv` from `tests/requirements.txt` (unicorn 2.1.4, pillow 10.2.0).
- **Warnings.** `-Wall -Wextra` build of src/ is clean (the one text.c format-overflow fixed); `cmake -DSTURMOVIK_WERROR=ON` makes warnings errors (CI).

## Hand-off: polish (title, protection, shake, shadows)
- **Front-end chain.** `frontend_run` (src/frontend.c) = game_main 1068:016a..: TITLE (`title_sequence`, if `g_fe_title` = DS:00d8; also after Esc in the roster) -> copy protection (`screen_protect`, if `g_fe_protect` = DS:00d9; cleared once passed) -> roster -> ... main.c: the title is on for interactive play, off for headless/scripted runs unless `--intro` (so every key-script test is unchanged); `--no-intro`, `--protect`.
- **Title.** `src/title.c`; headless `--screen title --title-at TICKS --shot OUT [--ticks N]` writes the frame at that clock; `SU_TITLE_DUMP=dir,from,to` dumps every frame in a clock range (used to fit captures). It draws random numbers (explosion debris) and keeps its own clock; music only when interactive (audio device).
- **Shake.** `game_shake_start(g, axis, ticks)` (game.h); applied to the presented frame and to `--shot`/`--shot-dir` frames. Not compared with a capture (needs a hit in the cockpit view at a known instant).
- **Aircraft shadows.** game.c `ac_shadow_update` before render_view; `SU_SHADOW_TRACE=1` prints the slots every 100 frames. Logic port, not capture-verified.
- **Still open (front end / loop).** The ceiling message "ALTITUDE" (same path as OUT OF FUEL) has no capture; the hi-res mouse (control 4) is treated as the mouse; the in-flight FLICKER option is stored but has no effect.
