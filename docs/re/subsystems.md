# Su-25 Stormovik: subsystem map

Reverse-engineering map of `SU25.EXE` (EA 1990, MS C 5.x medium model plus a lot of hand-written asm), built from the Ghidra decompile.
Function names are in `docs/re/names.tsv` (747 functions and 215 globals; `maybe_` marks unconfirmed ones) and are applied to the Ghidra project, so `build/re/decomp/all.c` carries them.

## 0. Conventions, tooling, Ghidra pitfalls

- **Addresses.** `SSSS:OOOO` is a Ghidra address. The image is loaded at segment 0x1000, so the unpacked-EXE file offset is `0x2340 + (SSSS-0x1000)*16 + OOOO`, and the `build/re/img.bin` offset is `(SSSS-0x1000)*16 + OOOO`. The world agent's formula `0x2180 + (SSSS-0x1000+0x1C)*16` is the same thing (0x2180 + 0x1c0 = 0x2340). DGROUP DS:0 is at file offset 0x340b0.
- **Globals.** `DS:xxxx` is a true DGROUP offset (DGROUP = Ghidra seg 0x41d7 = img offset 0x31d70). In `all.c`, unnamed `DAT_41db_XXXX` / `s_..._41db_XXXX` are at **DS:XXXX+0x40**, because Ghidra split a block at 41db. Bare numeric constants in the decompile and `[0x....]` operands in `listing.txt` are already true offsets.
- **Ghidra near-call bug (fixed).** Ghidra 11.0.3's real-mode SLEIGH computes near CALL/JMP targets inside the instruction's 64 KB *linear* page instead of CS. In segments that straddle a 64 KB boundary (1ec0 crosses 0x20000; 2f5e crosses 0x30000), those calls landed 64 KB away. That created bogus functions such as `FUN_1ec0_174f` (really 2f5e:0d6f) and `FUN_3f4f_00f2` (really 2f5e:0002).
  - `tools/ghidra/FixNearCalls.py` adds override references for the 21 affected sites, creates the real callees, removes 10 bogus functions, and clears the far-data segments 3ab9..41d6 that Ghidra had disassembled.
  - Still wrong: the switch at 2f5e:044e (inside `expand_report_template` 2f5e:0415). Ghidra read its jump table from the wrong page, so read that switch from the raw bytes.
- **Pipeline** (each step is a headless post-script; run them in this order on the project):
  1. `FixNearCalls.py`
  2. `ApplyNames.py docs/re/names.tsv`
  3. `ExportDecomp.py build/re/decomp`
  4. `DumpGraph.py build/re/decomp`, which writes `calls.tsv` (caller→callee), `dataref.tsv` (function → true DS offset) and `listing.txt` (flat disassembly).
- **Decompile failures.** These five do not decompile: `game_main` 1068:0006, `ai_think` 1068:472a, 1068:8074, `player_take_hit` 1068:d901 and `kbd_isr` 33da:0056. Read their asm in `listing.txt`. `sound_update_frame` 3402:059d decompiles, but the output is wrong.
- **Calling conventions.** Most code is cdecl far, with arguments at [bp+6]. The asm libraries (1ec0 graphics, 2cc5, 3940) are often Pascal, so Ghidra shows their arguments in reverse.

## 1. Segment map

| seg | size | module | contents |
|---|---|---|---|
| 1000 | 0x660 | MSC runtime | crt0, exit, setargv, long math, stricmp/strupr/memmove, int86, dos alloc. A stripped MSC 5.x runtime with no stdio, malloc or printf. |
| 1066 | 0x26 | main.c | `main(argc,argv)` calls `game_main` |
| 1068 | 0xe57a | game (C) | `game_main` and the sim loop; player weapons, projectiles, explosions, smoke, decoys, eject; HUD, cockpit; AI scheduler and behaviours; mission/scenario loader; briefing/debrief glue; damage effects |
| 1ec0 | 0xcbe0 | engine lib (asm+C) | video modes and pages, 2D primitives, polygon fill, heaps, trig/atan/sqrt/RNG, matrices, the entire 3D renderer, model loader/compiler, world grid |
| 2b7e | 0x424 | fonts | DeluxeFont loader, 4x6 glyph cache, font select |
| 2bc0, 2c29 | | text render | 4x6 and proportional text blitters, per-mode |
| 2c67 | 0x460 | blit | `blit_rect` between bitmap descriptors |
| 2cad, 2cbc | | Tandy | video-RAM setup |
| 2cc5 (+2d3d, 2d51, 2d5a in Ghidra) | ~0x900 | EA asm lib | keyboard front end, 32-bit math, sprintf/itoa, palette, CPU benchmark, MCB tricks, mouse glue, driver-call thunk, joystick, fatal exit |
| 2d2c | | | vector helper |
| 2d62 | 0xba0 | in-flight menu | pull-down menu bar, popups, About box |
| 2e1c | 0x470 | world | per-cell neighbour lists of tall objects (obstacle height) |
| 2e63 | | | load a whole DOS file |
| 2e74 | 0xd7 | DOS file I/O | open/creat/read/write/lseek/close/unlink/size |
| 2e81 | 0x214 | player aircraft | `fm_create`/`fm_update` wrapper |
| 2ea2 | 0xbc0 | resources/errors | archive loads, PIC loads, palette.2, disk-swap prompts, popups, fatal error screens |
| 2f5e | 0x3888 | front end | title, copy protection, roster, Pravda, mission select, briefing/debrief text engine, map, weapons loadout, scoring/medals |
| 32e6 | 0xf40 | collision | segment vs world/objects, height map |
| 33da | 0x282 | keyboard | INT 9 handler and scancode ring |
| 3402 | 0xb48 | sound | `*.drv` loader and call interface, music, sfx wrappers, per-frame sound state |
| 34b6 | 0x3770 | flight and damage model | su25.fmd/.fme, per-frame dynamics, damage, "CANNON DAMAGED" messages |
| 382d | 0x2a9 | timer | INT 8 at 256 Hz, frame pacing, screen shake |
| 3857 | 0x68a | config | su25.cfg (incl. pilot roster), argv options, hardware defaults |
| 38bf | 0x670 | models/effects | built-in model table load (3bed:0000), blinking lights, effect pool |
| 3926 | 0x1a1 | mouse | INT 33h, mouse→stick |
| 3940 | 0x16b0 | files | INT 24 handler, EALIB archives, LZSS, PXPK decode, findfirst |
| 3aab | 0xe0 | AdLib detect | OPL timer test |
| 3ab9..41b3 | | far data | atan table 3ab9:0003; sin table 3af9:0005 (721 words, Q14, quarter wave in 1/8 deg); damage strings 3bc8; built-in model descriptor table 3bed:0000; model data (e.g. "eject2" at 41b3) |
| 41d7 | 0xef50+ | DGROUP | data, BSS from DS:b268 (0x3708 bytes zeroed by crt0), stack |

**Runtime vs game.** Only seg 1000 is the Microsoft runtime. 2cc5/2e74/3940/33da/382d/3926 and most of 1ec0 are EA's in-house assembly library (shared with other EA titles of the time). Everything else is game C code.

## 2. Game flow (`game_main` 1068:0006, asm only)

```
crt0 1000:0018 -> main 1066:000e -> game_main 1068:0006
init (order approximate):  dos_free_paragraphs 1ec0:36b8 -> DS:bab9 (mem_init 1ec0:364c takes the largest DOS block, far heap DS:066c); srand; detect_video_adapter 1ec0:350e
       open_main_archive 2ea2:04a0 (SU25.0, "DISK ONE"); parse_config_and_args 3857:0302
       memory check per video mode (fatal msg 0x140); gfx_init_mode 1ec0:000a(DS:015c)
       control device 2ea2:0a51(DS:d956); fonts 2b7e:03d5/0004; load_palette 2ea2:0472 (palette.2)
       sound_init 3402:0002 + music; load_strings_bin 2f5e:0cfd; kbd_install 33da:000e; timer_install 382d:0008
front: if DS:00d8 title_sequence 2f5e:2c44; if DS:00d9 copy_protection_quiz 2f5e:2574 (returns only when passed: three misses
       fatal_exit; a 0 return would go back to the title); Esc in the roster also goes back to the title (1068:0171)
  loop: roster_screen 2f5e:2266 (if no active pilot or DS:00da; Esc -> title) -> Pravda 2f5e:1cf1 (if !pilot_pravda_ok or DS:00db;
        Esc -> roster) -> mission_select_screen 2f5e:111e (scenario.bin; Esc -> Pravda). Flags 00d8..00dc start as 1,1,0,0,1
setup: game_clock_reset 1068:ae00; pools (projectiles, explosions, smoke, decoys, eject);
       mission_init 1068:aad5 -> mission_load_world 7e8e -> load_scenario_file 81d2 (199N.w, then the mission .S)
       world grid build 1ec0:b80a/4c71/54dd; time of day 1068:ac81; render ctx 1068:154e
       mission_briefing 1068:7494 (calls mission code hook +0; Esc -> cleanup 173b -> mission select)
       player_aircraft_create 2e81:0007 (su25.fmd); cockpit_load 1068:c6aa (*.msk, cp_frg*.pic); hud_init 1068:b0c0
SIM LOOP:
  game_clock_tick 1068:ae28        exit when clock DS:e67d > DS:cd88 (mission end time; Ctrl-Q or the menu sets it to 0)
  input: autorepeat fire DS:0104/0105, key queue 1068:dca5, kbd_get_key_nowait 2cc5:000b -> big key switch (sec. 6)
         joystick 2d3d:007d -> stick DS:d95c/d95e (mouse ISR and keyboard nudges write the same)
  player_aircraft_update 2e81:00bc -> fm_update 34b6:1005   (player flight + damage model)
  player shadow object DS:0120 = player x,z,heading, y=0
  ai_scheduler_tick 1068:4634; damage_effects_tick 1068:dcbf; 1068:9720;
  player_detection_update 1068:a13f; waypoint_reached_check 1068:771a; enemy_intercept_dispatch 1068:a360; blink lights 38bf:016e
  camera by view mode DS:d970 (jump table at 1068:11b4) -> camera pos DS:cd8a/8e/92, angles DS:cd96/98/9a
  aircraft shadows ac_shadow_update 1068:9e9e(camera x, z); camera matrix 1ec0:b174
  render_view 1ec0:3e5a (3D; targeting callback 1068:2d2f)
  draw_hud 1068:b1ae; cockpit 1068:d790 / draw_cockpit c7b3 / d748 (order depends on DS:dcf3&2)
  gfx_copy_page 1ec0:c55b; sound_update_frame 3402:059d; page flip/present 1ec0:052d/0466; frame_wait 382d:028c
  projectiles 1068:24a4; explosions 39fd; smoke 9aeb; eject e1b2; smoke emitters 9dc4; decoys 93da
end:   shake_shutdown 382d:01dd; cockpit_free c759; evaluate_mission_end 2f5e:0b48
       mission_debrief 1068:7529 (mission hook +6 = score) -> score_mission 2f5e:0e2f -> brag/solitude/funeral/Pravda
       -> roster or mission select
exit:  config_save 3857:056e (su25.cfg incl. pilots); remove timer/kbd; sound_shutdown; restore video; exit
```

**Sim loop details** (ported in `src/game.c`):
- Before the loop: player_aircraft_create + one player_aircraft_update (1068:02c6), view 1, panel on, zoom 7, terrain detail 9, apply_loadout(1), cockpit_load, hud_init, menubar_layout, sound, flush the keyboard, game_clock_reset, DS:cd88 = 0xffff.
- `game_clock_tick` 1068:ae28: dt = (DS:e605 timer ticks − last) << DS:e665, clamped to 1..128; DS:e67f += dt; DS:e67d = e67f >> 8 (also clears expired threat counters DS:e60c[4] against DS:b676). The 256 Hz counter DS:e605 is incremented by the INT 8 ISR. **On MCGA nothing caps the frame rate**: `frame_wait_min_ticks` 382d:028c only runs from `gfx_present` on page-flip hardware (DS:dcf3 bit 1: EGA/Tandy), so dt is simply the real frame time of the machine. `game_clock_resync` aeae (after menus, pause, map) discards the elapsed ticks.
- Exit: `clock_sec > DS:cd88` (unsigned; also clock_sec >= 0x7ff0). Ctrl-Q (0x11) jumps straight out of the loop; the menu's END MISSION sets DS:cd88 = 0 (so it ends once clock_sec >= 1); death sets clock_sec + 4 (player_death_finalize 1068:97e8, not when ejected); the parachute landing sets clock_sec + 4 if still 0xffff, a seat that hits the ground before the chute opened sets fate 5 and DS:cd88 = 0 (eject_update 1068:e1b2).
- Keys come from the autofire counters DS:0104 (Space) / 0105 (Enter), then the key queue 1068:dca5 (F3 in the cockpit queues BS, F3, BS), then `kbd_get_key_nowait`. After death (DS:d974 >= 2, not ejected) keys are ignored. The switch 1068:046a (jump table 1068:0a9b for 'D'..'q'): 03 confirm exit, 08 panel, 0d/'a' next target, 10 pause (kbd_get_key), 11 end, 12 rearm (DS:d95a = 1, apply_loadout(0)), 1b menu, ' ' fire, '\''/'s' target (alt), '+'/'='/kp+ zoom in, '-'/'_'/kp- zoom out, ',' / '.' terrain detail ±, '/'/kp5 centre the stick (joystick: look reset), shift-kp5 look reset, 'C' eject, D/d flare, F/f chaff, E/e jammer b, R/r jammer a, h/H HUD colour, Q/q W/w station, T/t time x2, z/Z waypoint, F-keys = views (sec. 6), arrows: with keyboard control `kbd_stick_nudge` 16fc(dx, dy) ±0x24 per press (Home/PgUp/End/PgDn diagonals; a nudge that leaves ±110 is undone), otherwise and with ctrl (scan|1) they pan DS:d967/d96d by ±0x50 (clamped to keep out of the cockpit's blind band when DS:d95b); anything else → `fm_handle_key` via 2e81:0095.
- Stick: joystick → `joy_read_axes` every frame (control 1); DS:d957 suppresses it for one frame. `player_aircraft_update` 2e81:00bc: status 1 after ≠1 → sfx_0; status 2 after ≠2 or a hit (+0x2a0 ≠ 0): -1 (ground) while status 1 is ignored, an object with flag 0x800 → mission_notify_kill + maybe_score_ground_kill; then sfx_09, player_explode, brain speed 0, fate 4 unless ejected, `player_crash_begin(1)` (DS:d974 = 1, brain → wreck state 7; `player_wreck_update` 98e1 runs ai_think for it until `player_death_finalize` sees it on the ground: DS:d974 = 2, explosion, player and shadow hidden).
- Cockpit decision per frame (1068:05c7): DS:d960 = panel DS:b276 && DS:d95b (cockpit view, not ejected); viewport DS:b26e = DS:2d72 {0,0,320,131} with the cockpit, else {0,0,320,199}. The view subject DS:bab5 (player, or the seat after ejecting) is hidden in view 1 and its object in view 8.
- `set_view_mode` 1593: 2 (track) places the camera once at subject + rotate(yaw)(100, 2500), y = 0xf00 raw; 3 (satellite) again adds `overhead_zoom_step` 1504 (250/1000/2500/5000 by altitude), else starts at 1000; 6/7/8 only with a target (DS:011a); always: DS:d95b = (view 1 and not ejected), look offsets 0, view cache flushed.
- Camera table 1068:11b4 (zoom bias bp-0x12: 1 for 0/5/6/7/0xb/0xc/0xe, 2 for track): 0 chase (0,−150) behind, same y; 1 cockpit; 2 track (bearing from the fixed point); 3 satellite (y = max(alt, subject y + 100 units), pitch 0x870); 5 orbit (DS:015a += 0x28 per frame); 6/7 behind the player/target on the line to the other (200 units, y >= 5 units); 8 target cockpit (+5 units up); 0xb/0xc/0xe side/side/front at 150 units, y −5 units; 0xf reverse M·(0,10,−3).
- Ejection (`eject` 1068:e091, `eject_update` e1b2): seat (desc 0xaa2e, DS:ba71) and canopy (0x527c, DS:ba75) start at player + R·(0,20,0); velocity records {cur, target, rate} per axis, approached by rate·dt/256 (min 1, FUN_1068_e4dd) and integrated pos += v·dt/16 (e534): seat v = R·(0, 0xc80, speed>>4) with y target −4000 at 0x640, x/z targets 0 at |v|/8; canopy v = R·(0, 800, speed−0xc80), y target −16000. Chute: 2 s after ejecting if alive (phase 1, the seat pitches toward 0x780 and yaws at dt·0x2d0/256/2), below 15·65536 raw and descending → phase 2 (desc 0xac6c), +1 s phase 3 (0xacb6), +1 s phase 4 (0xad00, y target −800 at 800). The camera subject is the seat.
- Menus, map (F3), pause: `game_clock_resync`, `cockpit_reset`.

## 3. Video, 2D and fonts

- **No loadable video driver.** All modes live in the EXE. The mode index is DS:015c (copied from the cfg/argv value DS:ba46): 0 CGA (BIOS 04h), 1 EGA (0Dh, planar, 4 HW pages A000/A200/A400/A600), 4 MCGA/VGA (13h), 5 Tandy (09h). 2 and 3 are unused EGA variants (0Eh, 10h).
- **Dispatch.** Code switches on the mode by explicit `cmp [015c]` branches and by near jump tables in DS indexed by mode*2:

  | DS table | Purpose |
  |---|---|
  | 01e7 | fill rows |
  | 01f3 | clip/viewport |
  | 02f0 | pixel |
  | 045c | hline |
  | 028a / 0296 / 02a2 | 4x6 text |
  | 05ca | proportional glyph |
  | 064a | rect blit |
  | 0656 | log2 pixels per byte |
  | 065c | pixel mask |
  | 017c | caps (bit 1 = HW page flip) |

- **MCGA path (port this first).**
  - `gfx_init_mode` 1ec0:000a sets 320x200 (DS:0162/0164), stride DS:d985 = 320, row table DS:d995[200] = y*320, and page segments DS:db27[4] with page 0 = A000.
  - `gfx_alloc_backbuffer` 1ec0:03d7 allocates a 64000-byte far back buffer (DS:db29).
  - `gfx_set_draw_page` 1ec0:04dc sets the draw segment DS:db25. The game draws to page 1 and `gfx_present` 1ec0:0466 copies to A000 only the rows marked dirty.
  - Row-state caches DS:db63[200] (this frame) and DS:dc2b[200] (last frame) hold either the solid colour a row was filled with or 0xff/0xd7 for "drawn on". The row fill (1ec0:0c08, `rep stosw`) skips rows that already have that colour.
  - The palette comes from `palette.2` via 2ea2:0472 and `vga_set_palette256` 2cc5:0205 (vblank wait, 3C8/3C9, values >>2).
- **Bitmap descriptor** (10 bytes): `{u16 flags, w, h, stride, seg}`. DS:db2f is the draw page and DS:db39 / db43 are copies. It is used by PXPK loads and `blit_rect` 2c67:0004.
- **Clip and viewport.** `gfx_set_clip` 1ec0:140f(x,y,w,h) sets the clip rect DS:dcf4/dcf6/dcf8/dcfa, the view size DS:d975/d977 and the projection centre DS:d979/d97b. `gfx_reset_clip` is 1ec0:0590.
- **Primitives (1ec0):**
  - colour: `gfx_set_color` 1ca1 (dither patterns for 4/16-colour modes)
  - lines and spans: `gfx_span` 2a30, `gfx_hline` 05a2, `gfx_line` 1d40, `gfx_put_pixel` 28ac
  - fills: `gfx_fill_rect` 31b8, `gfx_rect_outline` 0633, `gfx_fill_circle` 08e0, fill rows 0a26, `gfx_fill_split_rows` 0d92 (horizon)
  - polygons: **`gfx_fill_polygon` 14d7(int pts[], n, colour)**, a convex scanline fill and the only polygon filler
  - blits: `bitmap_blit` c0f5, `bitmap_blit_masked` c2ed, page copy c55b
  - screen shake: CRTC start-address tweak 1ec0:1404
- **Fonts (2b7e).**
  - A `.fnt` file starts with the magic "[DeluxeFont]", then a 0, then type 2 at +0xd. The header at +0xe holds stride (+0x14), height (+0x16) and `u16 xoff[257]` (+0x1c). A 1bpp strip follows at +0x22c. Glyph c spans columns xoff[c]..xoff[c+1]-1.
  - Font files: prop.fnt 74x9, 4x6.fnt 64x6, CYRILLIC.FNT 100x16. Pointers: DS:dd01 prop, DS:dcfd 4x6, DS:dd05 cyrillic, DS:dd09 current.
  - `font4x6_build_cache` 2b7e:0004 pre-renders cyr4x6 chars 0x16..0x7f as 6 nibble rows each (seg DS:020e).
  - `draw_text` 2b7e:031c(x,y,str). Colours: fg DS:0210, bg DS:0211; DS:dcfc enables the background box.
- **Pictures.** `load_pic_or_die` 2ea2:088f builds "name"+suffix+".pic", where the suffix is "4" for CGA, "2" for MCGA and empty for EGA/Tandy. `pxpk_load` 3940:038f picks a row writer by colour count and mode (0x1648 linear, 0x145e EGA planar, 0x150d CGA dither, 0x15fb MCGA from 16 colours).

## 4. 3D pipeline (1ec0)

- **Angles.** 1/8 degree units (2880 = 360°). `angle_norm` 49c0, `angle_add` 49a6.
- **Trig and math.**
  - `sin_q14` 788e and `cos_q14` 78db use the quarter-wave table 3af9:0005 (16383 = 1.0); 7936/794c return the same value in 16.16.
  - `atan2_angle` 5b56 uses table 3ab9:0003.
  - `isqrt32` 7a8d; heading and pitch between points 7afc/7b6b/7c35; 2D rotation 79f5.
- **Matrices.** 3x3 Q14. `matrix_from_angles` 453a(yaw,pitch,roll), mat*mat adbe, mat*vec af61/af51, camera matrix plus inverse aff7.
- **RNG.** LFSR, seed DS:0796, taps 0xb400. `random(n)` 8f5e returns 0..n-1 by rejection; also rand_bits 8f08, rand16 8f46, rand8 8f52, srand 8ed8.
- **`render_view` 1ec0:3e5a** (Pascal). Arguments: world, camera xyz s32 (DS:de46/4a/4e), yaw/pitch/roll (DS:de52/54/56), viewport, zoom shift (DS:de5a), draw-record buffer (DS:cd9e, 3000 bytes), view (DS:cd2e, 0x5a bytes) and flags.
  1. **Projection.** Self-modifying `project_vertex` 8362, patched by 851e: `sx = cx + (x<<zoom)/z`, `sy = cy - (y<<zoom)/z`, so the focal length is 2^zoom (zoom DS:cd9c 6..12). An overflow gives 0x7f00.
  2. **View setup.** Frustum slopes 64f0; camera matrix 6e18 (DS:de66/de78, aspect factors DS:0690/0694 from 53b0); planes 6f8c.
  3. **Grid cell.** `world_cell_at` 58a6 from the camera's x/z.
  4. **Culling.** `cull_object_list` 6cf6 is time-sliced: view+6 is the stride and the start offset is frame & (stride-1). It recurses into groups, re-tests last frame's visible objects from the view cache (view+0xc, 6-byte entries), and always tests up to 5 tracked objects (3c1e, DS:b27c).
  5. **`cull_object` 6b0f.**
     - Distance is Manhattan.
     - LOD = (d+1 <= desc+0xe) - (desc+0x10 < d+1). A result of -1 culls the object, 0 picks the low model (desc+0x12), 1 the high model (desc+0x14).
     - An optional far callback at desc+0x18 can override.
     - Then it does the view transform 67bf (14 precision shifts, jump table DS:071a) and the frustum test 65f0.
  6. **Sort (painter's).** Quicksort c5f0/c652 with compare 6ca1, merged into DS:df2b by 3c5e. Descriptor byte 0 is the layer: values ≥0x80 sort by distance far-to-near; lower values are fixed layers (shadows 0x32 draw first).
  7. **Horizon.** 7cf6 does a sky/ground split rotated by -roll; pitch between 90 and 270° swaps the two.
  8. **`draw_object` c6fa.**
     - It pages in far model data (646f) and builds the object matrix.
     - It transforms vertices with the model's *compiled x86 code* (model+6) or 86dc/8747. Vertex records are 16 bytes at DS:06c0, with screen xy at +c/+e; 0x7ffe means not yet projected.
     - `model_reset_poly_flags` 97dd clears every face's side cache (+5) before the walk. Faces are laid out back to back, each `7 + [+6]` bytes long.
     - **`draw_bsp` 98f7** walks the draw tree that follows the face block in the EXE's data segments (see `docs/formats/pnt.md`). It is called with AX = the node:
       - **Node byte bit 0 clear: split node** (0x00/0x10/0x18). It runs the visibility test `8f94` on the node itself, then recurses into the children at +3 and +5. When the test is true (carry set) the order is +5 then +3; otherwise +3 then +5, so the far side is drawn first.
       - **Bit 0 and bit 1 set: list node** (0x03). +1 is a count, followed by that many near pointers to faces. Each face runs `8f94`; if visible, it is dispatched by `type & 7` through **DS:07ae** = {0 polygon 9da4, 1 line a365, 2 point a4b4, 3 sphere a513, 4 far callback a5a7, 5/6 none, 7 0x97d1 (lands mid-routine, so unused)}. The polygon path goes to 9e14 (unclipped) or 9ee2 (Sutherland-Hodgman b37e/b498/b5c7), and both end in `gfx_fill_polygon`.
       - Bit 0 set and bit 1 clear means an empty leaf.
     - **Visibility test `8f94`** (face or node, BX = record) uses `flags & 0x18`:
       - 0x00 always draw;
       - 0x08 never;
       - 0x10 / 0x18 draw if the side of the *reference face* (pointer at +1) equals 0x10 / 0x18.
       The reference face's side is computed lazily by the plane test `ac54` and cached in its byte +5 (0 = not yet computed). This matches the PNT agent's "0x10 = cull by ref face plane, 0x08 = inverted".
     - Face record as the code reads it: +0 type|flags, +1 ref face pointer (near, DS or the model's far segment), +3 colour, +4 fill pattern, +5 runtime side cache, +6 data length, then the primitive data.
     - Image cache (987c/97f7): see "Renderer details" below.
  9. **Models.**
     - `model_load` 4cfb reads `<desc+0x1e>.pnt` via the archive and compiles both LODs with `model_compile` 5c42 into x86 shift-add multiply code.
     - 5a20 remaps colours for VGA.
     - Built-in descriptors live in DS (kc135 DS:7894, mig27 DS:849e, su25 DS:9ea0, ...); the far table 3bed:0000 is loaded by 38bf:000a.
     - The face blocks and draw trees are compiled into the EXE's data segments: DGROUP, and the far segments at file 0x2d000-0x34000. Each block ends with the model's lower-case name. The `.pnt` files supply only vertices, link bytes and per-face 256-colour indices (`docs/formats/pnt.md`).
- **Structs.**
  - **Object** (in object seg DS:00ec / DS:de64; 0x18 bytes, or 0x12 if static): +0 descriptor*, +2 flags, +4 next, +6/+a/+e x/y/z s32 (8 fraction bits; y is altitude), +12/14/16 yaw/pitch/roll.
    - Flags: 1 active, 2 static, 8 queued, 0x10 cacheable, 0x20 group, 0x40 skip once, 0x80 visible last frame, 0x200 no cache, 0x400 objective, 0x800 targetable.
    - A group object is 0x24 bytes (+18 children, +22 parent).
  - **Descriptor** (about 0x48 bytes): +0 layer, +2 radius, +4/+6 scaled radius, +8 cache distance, +c position shift, +e cull distance, +10 LOD distance, +12/+14 low/high model, +18 LOD callback, +1e name, +20/22 far data, +26 size, +2a default flags.
  - **Model header:** +0 total face-record count, +1 vertex count, +2 far pre-draw hook (off:seg), +6 far compiled transform code (flags&2) or the EXE vertex array, +a BSP root (or custom near draw routine if flags&1), +c polygon count (polygons come first), +d flags (1 custom draw, 2 PNT vertices/compiled, 4 s8 vertices), +e face records, tree nodes follow. The PNT file format itself is documented separately (`docs/formats/pnt.md`).
  - **Draw record** (0x16 bytes, allocated downward from DS:e021): +0 model, +2 next, +4 clip flags, +5 shift, +6/8/a view position, +c distance, +10 cached image, +12 parent, +14 object.
  - **World** (DS:00e2): +0 ground / +1 sky colour (draw_horizon gets world+1 as its first colour; the earlier "sky/ground" order was swapped), +4/+6 grid width/height (also DS:00e6/00e8), +8 cells (4 bytes each: object list and extra list), +a object seg, +c global list, +e grid seg. Built by `world_build_grid` 1ec0:b80a and freed by bef6.
- **Renderer details established by the C port (`src/render*.c`, `src/raster.c`).** Everything here was traced from the asm and is verified whole-frame, pixel for pixel, against the original running under unicorn with the same inputs (`tests/render/run.sh`: views, night, take-off, looking around, MEDIUM/LOW in flight, target views) and against DOSBox for a seed-fixed session (`tests/render/scenarios/seed1.txt`).
  - **Camera** (`camera_matrices` aff7): angles are negated, then F = full world→camera matrix (row 2 = depth +z, screen y = cy − Y·f/Z). `set_aspect_ratio(20,23)` (game_main) makes DS:0690 = 20/23, DS:0694 = 23/20 (16.16) and DS:0699 = 1; `camera_build_matrix` 6e18 then scales row 1 (y) of the full and no-yaw matrices by `((e>>1)*28493)>>14` (×20/23). The transpose of the unscaled matrix (DS:de96) maps frustum corners back to the world.
  - **Projection** `project_vertex` 8362 (generated by 851e/84d0): sx = cx + N(X)/Z, sy = cy − N(Y)/Z with N(v) = v<<zoom for zoom<6, and for zoom ≥ 6 the quirk ((v<<8)|(v&0xff)) shifted by zoom−8 (low byte not cleared). Quotient overflow gives ±0x7f00, Z = 0 gives ±10000 (y not negated). `project_long` 857c (DS:e023 set when desc+8 ≥ 0x80000 and the object is within that distance, e.g. RUNWAY) normalises a 48-bit numerator. Viewport centre = ((x + x+w−1)>>1, (y + y+h−1)>>1): 159,99 for the full 320×199 view, 159,65 for the cockpit 320×131.
  - **Per object** (`cull_object` 6b0f → `object_to_view` 67bf): d = obj − cam (s32 raw = units·256), shifted by the descriptor scale (+0xc) and ·256 → model units in the high word. Precision n = 13 − ⌊log2((|x|∣|y|∣|z|) + radius + 1)⌋ (OR of the absolute values; the last compares are byte compares), rec+5 = n, view position = F·(d<<n) (Q14, high words).
  - **LOD/cull:** D = hi16(|dx|+|dy|+|dz|)+1 (raw Manhattan, so 1 = 256 units); lod = 1 − (cull+0xe < D) − (lod+0x10 < D); −1 culls, 0 draws the +0x12 (low) model, 1 the +0x14 (near) model. Detail: `desc_init_lod` 5aa7 copies the templates +0x46/+0x48 to +0xe/+0x10, then cull = cull·k/255 (k = DS:06ef), floored at min(template, max(8, hi16(radius<<3))), and LOD = min(LOD, cull). `set_detail_level` 2ea2:0a1d calls 38bf:05a0(level > 1): only when that differs from DS:34ce (initially 1) are the 38 built-in near-LOD templates (3bed:0122) zeroed (0) or restored from 3bed:00d6 (1), each followed by desc_init_lod; it also walks the world with 2ea2:09d1 (six descriptors active unless LOW). `model_load` (all built-ins once, after the config's set_detail_level) copies the current +0xe/+0x10 into the templates. `apply_detail_level` 1068:ad02 sets k (0xff at HIGH, else 0x7f) and runs desc_init_lod for every object in the world (1ec0:5b39). game_main calls both after the mission's world is built (1068:0325/032d), the menu on a change. Consequences: a game started at MEDIUM keeps its near LODs (the config zeroes the templates, model_load copies them back, DS:34ce already says 0), switching to MEDIUM in flight loses them; LOW = MEDIUM except the six 09d1 descriptors and SPHERES; the grid's neighbour lists keep the distances from before the mission's apply_detail_level (the port reproduces all of this; the world is not rebuilt).
  - **World XZ band test** 9958 (before the view transform): the frustum corner rays (±W·2^(9−zoom), ±H·2^(9−zoom)·23/20, 1024) rotated to the world give, for band i = (desc+0x16) − 10 (0..9), the XZ box of the view pyramid out to 1024·2^i units; objects whose ±radius box misses it are culled. DS:06a1 is set when all four rays point up (y > 10): objects with flag 4 (shadows, ground patches) are then skipped.
  - **Sphere frustum test** 65f0: slopes from `view_setup_frustum` 64f0 (f/√(f²+hw²) etc., Q14). Clip bits in rec+4: 1 top, 2 bottom, 4 left, 8 right; 0 = fully inside.
  - **Render context** (DS:cd2e, `alloc_render_context` 1ec0:4142(view, world, cache flag, stride, cache size, images, image age, angle)): the game uses (0, 8, 50, 1, 25, 16), the title (1, 1, 0, 1, 25, 80), the attitude ball (0, 1, 0, 1, 25, 16). +2 frame counter; +6 stride: the camera cell and the global list test every stride-th object from (frame & (stride−1)), the neighbour cells every stride-th *cell* from that entry (each completely); +0xc the cache of last frame's draw list ({obj, image, parent}, up to +8 entries), re-tested every frame without the band test and merged sorted only on odd frames; objects keep flag 8 while cached (cache flag 0), so the grid walk skips them. With cache flag 0 a failed distance/band test sets 0x40 (the next test fails and clears it) and a frustum-crossing object sets 0x80 (the next test skips the frustum test and clips all four planes). Draw records come from a 3000-byte buffer (records down from the end, the batch's pointers up from the start; culling stops when they meet). `set_view_mode` flushes the cache and stores the stride in DS:0102 with stride 1 for the next frame (restored after it, 1068:1379). Tracked objects (3c1e, 5 slots, 8 frames) are tested every frame: new projectiles with def +0x2a & 2, explosions, smoke, craters, decoys, the ejection seat/canopy, the overhead view's subject.
  - **World lists:** creation order = list order, so it decides what each slice tests: game_main's pools (projectiles, explosions, smoke, seat/canopy, craters, aircraft shadows, decoys), mission_init's STARS (0x9e56, flags 0x201) and SPHERES (0x9a7c, same template so 0x201: ground dots, cull 9 from 38bf:04d0, active from MEDIUM, snapped to the camera on a 1024-unit grid every frame by 38bf:0516), then mission_load_world's player, shadow and objects. The global list is push-front; the grid is the creation-ordered chain binned with push-head. Populated groups (populate_group 1068:8fa5) are group objects (group_begin 4e6c / group_end 4efa: 0x24-byte object, 0x4a-byte descriptor near_alloc'd at DS:ef70+0x60k, box/radius/cull from the children) placed in the chain at their first member; the near heap holds 43 descriptors, later groups' members are plain objects (group_begin returns 0). cull_object_list recurses into a visible group with stride 1; group_visibility 445e caches the clip byte per frame (0 = fully inside: the children skip the frustum test, 0xff: invisible).
  - **Image cache** (draw_object c6fa, 97f7/987c): an unclipped object with flag 0x10 farther than 4·hi16(desc+8)+0x13 gets an image (the faces it dispatched, the vertices' screen offsets from its projected centre DS:0d14, the camera angles, zoom, frame and shift); while it is at most 25 frames old, the camera angles are within 16, the zoom/desc/model are unchanged and the distance passes desc+8 (hi greater, or equal hi and lower word below), the next frames only re-project the centre, move the vertices and redraw the recorded faces (a sphere then uses the vertex buffer's stale z). Images live with the cache entries and are freed with them.
  - **Draw order:** grid cell of the camera, then each neighbour cell listed for it, then the global list (dynamic objects), each batch sorted (`drawrec_compare` 6ca1: descriptor byte 0 ascending; for layer ≥ 0x80 larger Manhattan distance first; layers < 0x80 compare equal) with the original quicksort c652 and merged into the list (new elements go before equal ones). Layers: 04 SPHERES, 05 CITY/TOWN/SQUARE1/OIL/STARS, 06 RUNWAY/CAMP, 14 ROAD, 1E CRATER, 28 RIVER/POOL, 32 shadows, 80 everything else.
  - **World grid:** `world_build_grid(world, list, 0x43080, 0x43080)` = 5×5 cells of 2^24 raw (65536 units); cell lists are in reverse insertion order; each cell gets a list of the other cells holding an object whose cull distance reaches it (`maybe_obj_within_range` 7962).
  - **Vertex transform:** shift tables T[axis][j] = hi16(E14) >> (14−j) with E14 = (Cam·Obj) column·4 (Obj = identity if the object is static or has zero angles). Compiled (PNT) models: each vertex = its link vertex (or the object origin for link 0xff) + Σ CSD digits of (v − v_link) · T[axis][k+n] (`codegen_to_csd` c050 / `codegen_optimize_csd` bfd4, digits above e069 = log2(max |coord|) are folded into digit e069 with weight k−e069+1). PNT header word h0 byte k & 8 selects 32-bit accumulation for sub-model k. Non-PNT models use the plain binary bit sum (86dc/8747).
  - **Face side** `poly_facing` ac54: N = (A−B)×(C−B) of the first three view-space vertices (halved on 16-bit overflow, then scaled down by 16 until it fits, then >>2), side = N·B ≥ 0 ? 0x10 : 0x18, cached in face+5.
  - **Polygon clip** 9e55: guard-band planes scaled by the `calc_norm_shift` 3dde shifts (DS:e024/e026, dirs e028/e029). y planes first (b37e/b498), then a vertex-safety check; only if a vertex is unsafe are the x planes clipped — and clip bit 8 calls the left-plane clipper b5c7 a second time (the right-plane clipper b6f3 is never used for polygons).
  - **Primitive 4 is a far callback**, not a disc: face +3..+6 is a far function pointer (EXPLOSIO → 1068:3c27, the explosion animation; RUNWAY LOD1 → 38bf:059d, an empty stub), +7 the vertex. Sphere a513: radius<<n projected at the centre depth, skipped if the screen radius exceeds 1000. SPHERES uses a custom draw (c9fc) that draws its 81 spheres in order.
  - **Colour word:** face +3 (colour, remapped to the PNT VGA colour by 5a20 except type 4) and +4 (pattern) are passed as one word to `gfx_set_color`. MCGA pattern: even rows use the low nibble, odd rows the high nibble, pixel drawn iff bit (x&3) is set; 0 bits are transparent.
  - **Time of day** is random per mission (`mission_init`: rand_bits(3) against {3,4,5,6,7}: 0 day 4/8, 1 evening, 2 night, 3 haze, 4 fog). `apply_time_of_day` 1068:ac81 sets world+1 (sky) / +0 (ground) from DS:1e18/1e22 (MCGA: day 73/5a, evening e1/54, night 00/08, haze 6a/52, fog 07/07) and enables STARS at evening/night with HIGH detail. The STARS object follows the camera every frame.
  - **Polygon clip detail:** if every vertex is inside the top/bottom planes the polygon is projected unclipped whatever the left/right bits say, so big ground polygons rely on the projection's overflow clamping; x clipping shifts vertices right and back (low bits lost). Lines are clipped only against top/bottom.
  - **Pre-draw hooks** (model header +2/+4, far, called before the image check) switch tree nodes between 0x03 (list) and 0x01 (empty leaf): Su-25 near model a007 node a487 (gear, the player with FM +0x1a6), KC135 0270 (nodes 7cf4/7a30/7cb3/7ca8 for class 0x1b50), BRDM 02a6 (4cd8/4b4e for class 0x19ce), HOKUM 02d8 (near model 6672: node 6b87 via 0647 below 100 units unless obj+0x24 = 7); seg 1068 hooks are gameplay (flare, smoke, ejection seat).
  - **Animation** (`maybe_blink_lights_update` 38bf:016e, every frame before the camera): MAN's light faces (DS:830c..8349, type 8 = never / 0 = always) by clock/64 (00a9); rotor nodes of HOKUM, KA27, BLACK and APACHE show one of three blade positions (DS:34b5), HELL/BLACK/APACHE two alternate nodes (DS:34b4); the radar angle DS:92f2 += 0x78 at HIGH (0 otherwise). Draw-tree type 0x07 is walked as a list (bit 2 is not tested).
  - **Camera table** (1068:0c35): offsets by rotate2d 79f5 on 16-bit units then << 8 (chase/orbit (0,−150), side/front (150,0)); the reverse view is subject + M(subject)·(0, 10, −3) (af51, >> 8) with −pitch/−roll unnormalised; the track view's bearing is 1ec0:5854 → 7b6b from the camera fixed by set_view_mode (subject + rotate2d(yaw)(100, 2500), y 15 units); the chase view's roll is DS:d965 (2ea2:03cf). Then `maybe_rotate_vector_angles` b174 composes the look offsets (none: the angles pass unchanged). `update_look_marker` b2f0 rebuilds the camera matrix for the look angles, sends (0, 0, 30000) through it and projects it with project_vertex (10000 if behind); it runs when DS:e6e5 is set (view change, look keys, Backspace, zoom, menu).
  - **Horizon point**: (0, view+0x50, 30000) with view+0x50 = (world+2 · 30000) >> zoom and world+2 (DS:00e4) = 1.
  - **Player start** (1068:8a23): mission start position, z −= 1500 units, yaw = attribute 0x80 (0 = north). y on the runway = ground + desc+0x28 (0x1000 raw = 16 units); parked pitch fits 8 (1° nose up) against captures (set by the flight model, not traced). The cockpit camera is exactly the player object's position and angles (no eye offset); default zoom DS:cd9c = 7, outside views add 1 (chase, side, front, orbit) or 2 (track).
- **Memory.** Paragraph first-fit heaps with a rover.
  - Block header: +0 tag 0xb used / 0xf free, +2 paragraphs, +4 prev, +6 next, +8 owner, +a 0xabcd, +c 0xeaea.
  - Far heap DS:066c: `far_alloc` 3747 (bytes → seg), `far_free` 3762, `far_realloc` 377e.
  - Also an EGA VRAM heap DS:0678 and a near heap DS:0684 (`near_alloc` 37e5, `near_free` 3819).

## 5. World, missions and "scripts"

- **Scenario list.** `scenario.bin` holds 31 records of 0x3c bytes: +00 title, +2d script file name ("recon.s"), +3b campaign mask (1/2/4 = 1991/92/93, 0xff = practice). `mission_select_screen` 2f5e:111e filters it (12 per page) and copies the chosen name to DS:e5c3.
- **Placement files.** `load_scenario_file(keep_blob, keep_tables, name)` 1068:81d2 parses the world file `199N.w` (name table DS:0e72[year], keep_tables=1) and then the mission `.S` (keep_blob=1). It reads them with 8d66/8d78/8d89; `scen_read_dword` puts the 3 file bytes into the top 24 bits of a long, so every position in memory is file units << 8. Ported in `src/mission.c` (`mission_init`/`mission_load`); `src/world.c` only converts its object list for the renderer.
  - The header is magic 0x6319, version 0x620.
  - Then comes a location table of 11-byte records {type, name, used, long x, long z} (types 0..8; name byte only for 1..7) terminated by 0xFF, then a string table. The per-type index DS:b4e8 (count) / DS:b4fa (first) is built from runs of equal type in table order (the shipped worlds are sorted by type). Type-6 locations also go to the airbase list DS:b4d0 (7d41).
  - **Directives** (handled where they appear in the stream): 0x83 n: DS:b4a4 = n, DS:b4a2 = random(n) (position mode 3); 0x84 n: variant DS:b4a6 = random(n); 0x85 populate (904b); 0x87 title DS:e5de; 0x88 4 longs (3 kept at DS:e61f/e625/e62b); 0x89 DS:e35f = 0; 0x8a DS:e614 = DS:00e0 = 1 (FREE.S: no scoring); 0x8b DS:e3c5 = 1 (SHIP.S); 0x82 byte -> DS:e5d0; 0x81/0x86 byte skipped; 0x80 path skipped (8dac).
  - **Object records:** attributes 0x80 heading, 0x82 kept only if tier DS:e667 >= 1, 0x83 kept only if tier >= 3 (the higher difficulties add escorts; earlier docs had these inverted), 0x84 v kept only in variant v, 0x85 objective (object flags |= 0x400), 0x86 slot, 0x87 brain into the friend list DS:e353 (6688), 0x88 name index, 0x89 per-object AI script (8074 resolves slot references), 0x8a/0x8b brain +5 |= 1 / 2. A dropped object makes no random pick and does not move the "previous" position.
  - **Position kinds:** 0 xyz, 1 xz, 2 random location of type t, 3 per year x variant3, 4 previous kept object + d, 5 player start (already moved back) + d, 6 slot position + d.
  - **Random location** (mode 2): `random(count of type t)` from the type's first location, then probe forward (wrapping inside the run) to the first unused one; fatal 0x2c/0x2d/0x2e for no table/no location/all used. If the object has a slot, the location's name byte becomes the slot name.
  - **Special types:** 0x00 player start (class 0xffff): DS:b4bc = pos with z - 0x5dc00, heading DS:0e84; 0x01 landing (0xfffe): DS:e5d2; 0x02 position only; 0x0f airfield: a RUNWAY object (desc 0x941c) plus a record in DS:e468[7] (7a54) named by attr 0x88 or "<no location>"; 0x28 marker {pos, name} in the far list DS:0e88 (7e34; nothing reads it); 0x43 `u8 index, name`: map waypoint DS:e3d7[index] / DS:e407[index] (7699), so the order on the map is the index order (TAKEOFF 0, objectives, LANDING last); 0x4a falls through to the class path with a bogus pointer (unused).
  - **Objects:** kind-0 class records: y += desc+0x28, then `world_create_object` 1068:4234: classes without class+0x16 & 4 are static (world_add_object_auto); with it the object gets a brain (maybe_ai_init_brain: `rand_bits(4)`), a scheduled wake time (`rand_bits(4)`), the global list if category class+0x12 < 4, the 0x89 script, and one `ai_behaviour` pass (516c; whether that draws random numbers is open). The player (class DS:1cc6, desc su25) and its shadow are created by `mission_load_world` before the files, so mission_init makes 12 RNG calls (rand16 for the reseed, the player brain, 2 for each of the 5 trucks of the world files) before the first placement pick, 13 if the weather is still to be picked.
  - **Populate (0x85, 904b):** every unused location in table order: `random(10) > 0` marks it used, then `random(100)` against the 4-byte rows of DS:1024[type] (column tier>>1, last byte the object type); types 0x44..0x49 / 0x52..0x56 are groups (DS:0f86 / 0f6a) whose members get `random(200)-100` for x then z; objects face DS:0ea0[year] (+180 degrees unless class+0x16 & 2).
- **Object type table.** 3b78:0002 (file 0x2dac2) holds 3-byte entries {u8 kind, u16 ptr} indexed by object type. It is read by `scen_read_object_type` 1068:8e67 and by 1068:917b.
  - kind 0: ptr is a single object descriptor (DS near pointer).
  - kind 1: ptr goes to the caller's first output (the alternate group/class form).
  - any other kind (e.g. type 2, the "no object" anchor): nothing is created.
  - Types 0/1 have the special ptrs 0xffff/0xfffe (player start / landing).
- **Mission overlays: there is no script interpreter. Each `.S` ends with native 8086 code.**
  - **Loading.** `load_scenario_file` reads the trailer blobs `{0x00, u16 len, data}` up to 0xFF. With `keep_blob` set it `far_alloc`s `len` bytes and `far_memcpy`s the blob to offset 0 of the new segment. The far pointer `seg:0000` is stored at **DS:0e80**. `mission_code_free` releases it.
  - **No fixups.** The code is position-independent: it only uses CS-relative data and near jumps/tables.
  - **Entry table.** The blob starts with `u16 entry[4]`; then the mission state bytes, among them the saved game DS word (cs:0008 in most missions, cs:000a in ESCORT and IL86, cs:000b in AWAC and PILOTS).
  - **ABI.** The EXE does `les bx,[0e80]; mov ax,es:[bx+2k]` and then `call far DX:AX`, with the segment = blob seg.
    - The calls are MS C cdecl far: the caller pops the arguments, and the result comes back in AX.
    - On entry DS = game DGROUP. Every entry starts `push bp; mov bp,sp; push si; push di; mov cs:[n],ds; mov ax,cs; mov ds,ax`, then restores DS before `retf`.

    | entry | called by | arguments ([bp+6]...) | returns | typical body |
    |---|---|---|---|---|
    | 0 briefing | `mission_briefing` 1068:7494 | `char far *dst` (0x578-byte buffer), `int *` DS:e3c6 (the slot table), `int variant` (DS:b4a6), `int` rand16() (the year is pushed before the rand16 call and stays on the stack as the next argument), `int year` (DS:e668) | - | stores variant and copies briefing text #variant into dst. All 31 overlays read only dst and the variant. |
    | 1 kill | `mission_notify_kill` 1068:762a | `int index`: position of the destroyed object in the slot table DS:e3c6[5] (`mission_target_index` 7826); not called for objects outside the table | - | sets a state flag or counts (RECON: index 0 -> cs:000d = 1; TANKS: any slot kill counts) |
    | 2 event | `mission_notify_event` 1068:765e (Pascal) | `int code` | - | 0x45 = camera photo of a locked objective (`fire_weapon` 1068:3448; RECON needs 8). AI scripts send their own codes through `ai_behaviour` 1068:5340 (a word of the attr-0x89 script; ESCORT: code 0 = pickup done). 0x46 is sent by `mission_debrief` for a dead pilot in a 0x8b mission. Other senders: `fire_weapon`, `projectile_detonate`, `ai_behaviour`, `player_aircraft_update`. |
    | 3 debrief | `mission_debrief` 1068:7529 | `char far *dst`, `int landing` (DS:e5f8), `int year` (DS:e668) | `int raw_score` (1000 success, 500 partial, 0 fail), sign-extended for `score_mission` | `jmp cs:[variant*2+tbl]`, branch on the state bytes, copy the matching debrief text, then the template tail `02 06 02 08 02 09 00` (score, promotion/medals, damage report); the texts begin with code 07 (fate/landing story) |

  - **The DS:e3c6 table is the mission's slot table** (attr 0x86; the Ghidra label is DAT_41db_e386, so earlier notes called it "DS:e386"). It holds the slot objects (0 for a type-2 anchor); DS:e3d0[5] holds the slot names (template code 05 nn); DS:b466/b47a/b48e[5] the positions.
  - **No callbacks into the EXE.** The entries execute only `push pop mov(8b 89 c7 c6 8c 8e a1) les cmp(80 83) jcc(74 75 7d 7e) jmp(e9 eb, ff /4 cs:[bx+tbl]) inc(fe) shl(d1) rep movsb retf` (`sturmovik --overlay-test` runs every entry of every mission over its argument range and lists the opcodes it executed). There are no call/int instructions and no access to game memory except the caller's buffers.
  - **Port.** `src/overlay.c` runs them on the shared 8086 core of `src/x86.c` (the one that runs the sound drivers) over a four-segment memory map (blob, read-only DS slot table, text buffer, stack, enforced through x86's `memchk` hook); unknown opcodes or other memory stop the run. Briefings equal the old static extraction for all 53 mission/variant pairs; hand-derived debrief scores (RECON, TANKS, ESCORT) are checked by `--overlay-test`.
- **Obstacles.** 2e1c builds per-grid-cell lists of tall objects for terrain/obstacle height (`maybe_query_obstacle_height` 2e1c:033d). Collision is in 32e6 (`maybe_collide_segment_world` 014e: AABB outcodes plus height map).
  - **Collision (32e6), ported: `src/collide.c`, emulator-verified (`tests/collide/run.sh`).** `maybe_collision_init` builds two quadtrees (pool 0x2710 bytes each, DS:e696 for objects with flag 0x1000, DS:e698 for 0x100) over the world grid's top-level objects (groups as one object): node {0, mid x, mid z (hi16 units), 4 children}, leaf {1, object list}; a node splits at its 10th object unless it is ≤ 8 hi16 units wide; objects enter a node when their descriptor box (+0x2c..+0x42, ±0xc8 raw) overlaps it. Lookups compare unsigned.
  - Query 014e (Pascal far: exclude, p0*, p1*, radius, hit*, mask, all, terrain, global, friends): leaves of p0 and p1, then the global list DS:00ee, the friendly brains DS:e353 (no checks), then the ground plane (-1). An object needs (flags & (mask|1)) == mask|1, is not the excluded one and, unless `all`, is not a targetable brain object (flag 0x800 with class +0x16 & 4: vehicles and aircraft never block the FM); groups (0x20) recurse into their children. Per object: bbox test with desc+8 (the z-min test uses p0.x+r, sic), points relative to the object in s16 units (else miss), box rotated only for headings 90/180/270 (and by rotate2d for targetable classes with +0x16 & 0x20), Cohen-Sutherland that only ever clips p0 (so a hit means the clipped start point is in the box ±r), then the height map desc+0x44 {far data, w, h, offset (used for x and z), shift, height shift} at p0, the midpoint and p1.
  - Object flags at run time: class objects class+2 | 0x801 (0x10 kept only for category 5) | desc+0x2a, scenery 1 | desc+0x2a (+2 static if heading 0), objectives |0x400; groups 0x21 | the children's 0x100/0x800/0x1000/0x2000. 0x100 is on every class and on forests/hills (height maps); 0x8000 (landable: the FM puts the aircraft on the box top) on classes 1acc/1ae4/1852 (descriptors 7124, 71b8: bridges/decks) and the bunker 190c. Nothing has 0x1000 at mission start (the AI's vehicle grid is empty).
  - FM hooks: 2edf queries (player, pos, pos, gear, &hit, 0x100, 0, terrain 1, 0, 0); 036e takes min(1068:7d7e over the type-6 airbase locations DS:b4d0, 1068:7c52 over the type-0x0f airfields DS:e468) of `runway_box_dist` 78ce (RUNWAY's unrotated box, 0 inside) and lands when ≤ 0; the start position is on an airbase runway in every year. 7cdb: hi16(|dx|+|dz|) to the landing point ≤ hi16(2·RUNWAY radius), unsigned.

## 6. Player, flight model, weapons, damage, HUD (1068 + 2e81 + 34b6)

- **Flight model (34b6), fully ported: `src/fm.c`, field map `docs/formats/fmd.md`.**
  - `fm_create` 0042: su25.fmd *is* the state block (0x2ba bytes; far ptr DS:e5fb, DS:e77e during an update; +0x29c object, +0x2a2 curves from `<name>.fme` via 147d). Gear height +0x284 = model descriptor +0x28; fuel = +0x202 + DS:2cc2 (drop tanks); trim copies; then 0716 puts it on the ground (status 1) and 0561 sets the parked attitude (pitch 8 = 1 deg for the Su-25, as fitted against DOSBox).
  - Globals: DS:e777 dt, e779 alt-key, e77a/e77c working stick x/y (e77a is >>3 while stalled), e7be/e7c2/e7c6 forces (forward/side/vertical), e7ca/e7ce/e7d2 accelerations, DS:010a climb = −(+0x154), brain +0x1a = speed.
  - `fm_update` 1005: dt = clock − (+0x298) (16-bit, ≥ 1); 0e54 engine (thrust spools toward the throttle after a delay, fuel burn every 256 ticks, "out of fuel" 3bc8:01ce); status step: 1 → 0778+214f ground, 6 → 2331 flying, 7 → 0b5b stalled, 2 → nothing; then (status ≠ 0) 350a kinematics (body speeds → world velocity through matrix_from_angles 453a/af51; body rates → Euler rates 3364 with the pitch clamped to ±75 deg), 2cfa turbulence (random gusts, rng), 35cf integrate (angles wrap; over the top mirrors pitch and flips roll/heading), 2b26 move the object (clamped to the world rectangle DS:e62f..e641 = 0..DS:1dfa/1e06[year]) and write its angles, 2edf surface (32e6:014e point query at the gear height: landable objects with flag 0x8000 set +0x27c, others → +0x2a0 = hit → crash), 03b7 ground contact (touchdown: 02ec limits + 036e "on a runway" via 1068:7d7e/7c52 → status 1, else crash), 0561 ground pitch, 2ccb (no-op), 03b7; 0527 status-change flag.
  - Forces 2082: 1854 thrust − ram drag, 19b8 parasitic + induced drag (AoA, G), gear (d/8), airbrake (d/2), wheel brakes, side force; 1d93 lift above curve 1's minimum speed + vertical damping; 1e8e gravity in body axes; each divided by the mass (+0x21c) and integrated with the record's accel limits (1ff2).
  - Controls: in flight the stick y drives the G record (+0x23e) and the pitch-rate record, the G record drives the AoA record; stick x drives roll rate (and opposite yaw); 1666 adds the coordinated-turn heading rate. Records are 0x20-byte value/target/max/min/rate/return-rate blocks (fmd.md).
  - Envelope 1596 with su25.fme curve G+1: 1 = stall → status 7 (pitch target +0x272, stall timer +0x276, stick pushed by 40..90 depending on how far below the stall speed), 2 = above the ceiling → message 3bc8:0246 and flame-out (+0x26a = 0 until back inside), 3 = overspeed → drag doubled.
  - `fm_handle_key` 00e9: '1'..'5' presets (0/15/30/45/100 %, capped by +0x1b0 or +0x1c0 when damaged), '6' +5 %, '`'/'@' (0x60 after |0x20) −5 %, 'g' gear (airborne only), 'b' wheel brakes, 'v' airbrake. `maybe_fm_query` 078e is the damage hook (1 engine max, 2 drag, 4 roll authority, 0x20 lift; pct 1..100) called from damage_effects_tick.
  - Inputs: the stick DS:d95c/d95e (±110) is written by joy_read_axes 2d3d:007d, the mouse callback 3926:0162 or, with keyboard control (DS:d956 = 2), stick_nudge 1068:16fc (±0x24 per arrow press, kept within ±110). player_aircraft_update 2e81:00bc clamps it to DS:d961..d96b (±110, halved by damage) and adds the damage offsets DS:e807/e809 for the FM call only.
  - Quirks reproduced: 1666 reads two uninitialised locals when the speed is ≤ 0 (stack residue of the previous call: 26be's return address 0x26db, 31ac's step, 2750's saved target or the caller's BP); fixdiv 2cc5:00fe returns 0 (or +1.0 for negative quotients) on overflow; at exactly 5 ticks per frame the Su-25 cannot leave the runway (vertical speed settles at −255/256 and the 16-bit velocity transform drops it) — confirmed under emulation and in DOSBox (hands-off at full throttle it is still rolling at 500 kt after 40 s).
  - Verification: `tests/fm/run.sh` runs the original code under unicorn against the C port: per-routine randomized tests and scripted closed-loop flights (takeoff, turns, stall with tail slide and recovery, landing), bit-identical every tick.
- **Player state.**
  - Player object far pointer DS:011c; brain DS:e462 (+0x1b speed; the HUD shows v*3281/3600).
  - Alive state DS:d974 (0 flying, 1 crashing, 2 dead); result DS:e3a3 (fate: 0 ok, 1/2 injured, 3..6 killed, 7 missing).
  - Camera subject DS:bab5.
- **Clock.** DS:e67f s32 in 1/256 s, DS:e67d seconds, DS:e67b dt (1..128). `T` doubles time (DS:e665).
- **Weapons (ported: `src/weapons.c`, `src/damage.c`, `src/geom.c`; `tests/weapons/run.sh`).**
  - Stores: current station DS:e201; defs DS:e1eb[]; counts DS:e203[]; rounds per shot DS:e219[] (10 for the cannon); count DS:e1e9; current def DS:e1e5. Def 0x1176 (weapon 11, 12 shots) is the reconnaissance camera: `fire_weapon` clicks (sfx 0x18) and sends mission event 0x45 when the locked target DS:0118 has the objective flag 0x400. Loadout: `weapons_loadout_screen` 2f5e:3616 (13 weapons; stock DS:3172[w*7+rank], defaults DS:3302[rank]).
  - **Weapon definitions** (DS 0x1176.., 0x2c bytes, named by DS:1efc): +6 seeker (0 radar, 2 IR, 3 none), +7 seeker strength, +8 decoy resistance, +9 range (raw>>8), +b aspect shift (0xff all-aspect), +c/+e loft altitude/distance, +16 projectile model (0x4e12 shell, 0x6052 rocket/missile, 0xa9e4 bomb), +18 turn rate, +1a/+1c/+1e launch speed/max speed/acceleration (<<8, raw per tick), +20 lifetime s, +21 guided, +24 hit radius (<<8; >= 0x32: armed after 2 s), +26[4] damage by armour class (class +0xa), +2a flags (1 explosive, 2 on the RWR, 4 the projectile carries the seeker, 0x10 no hit roll, 0x80 gravity). Bombs have negative acceleration (they slow to 0 forward speed) and fall (vy -= 32*dt).
  - **Class records** (0x16 bytes, e.g. DS:1cb0 S-23, DS:1d06 the player's SU-25 which mission_load_world copies to DS:e44b): +0 model, +2 object flags, +4 name, +6[4] signature per seeker, +a armour, +b hit points, +12 kind (0 aircraft, 1 helicopter, 2.. ground), +15 score, +16 flags (2 enemy, 4 AI brain, 0x10 projectiles pass, 0x20 rotated box). The brain block is inline in the object (+0x12 static, +0x18 dynamic): +0 class, +2 object, +4 hit points.
  - `fire_weapon` 33dd: launch point = player + matrix(yaw, pitch, roll) * hardpoint offset DS:0d92[station] {x, z, y}; guided weapons: heading = player heading, pitch = player pitch - 5 deg, target = DS:0118 if `weapon_can_lock`; unguided: aimed along the body vector (0, -3, 34) (`maybe_heading_pitch_between` 1ec0:7b6b). Outside the cockpit view at tier > 1 the target is dropped. Rounds -= per-shot; `maybe_sfx_hit_by_type` 3402:03d5.
  - `launch_weapon` 2334 (Pascal def, launcher, speed, pos, heading, pitch, target): first free of 10 records DS:b2c4 (0x1b bytes: +0 def, +2 object, +4 seeker carrier, +6 launcher, +8 target, +a first target, +c speed s32, +10 vertical speed s32, +14 arm time, +16 expiry s, +18 next seeker check, +1a flags 1 rolled / 2 hit); speed = max(def +0x1a << 8, launcher brain +0x1a); object model = def +0x16, flags = 1 (| 0x2000 on the RWR), rwr_contact_add; a missile at the player raises DS:e673[seeker] (aedc). Also called by `ai_engage` 6d20.
  - `projectile_update` 24d7: expiry (guided weapons explode in the air); every second `projectile_lock_check` 2a90 (self-guided: target > 60 deg off the nose -> lost); with a target (or flag 0x10): once a second `projectile_target_ahead` 27f4 (a quirky quadrant test), `projectile_guidance` 2b61 (turn at def +0x18 * dt >> 8 toward `maybe_bearing_pitch_to_obj`; loft), and within 9<<16 raw (XZ) the hit roll 28a8 (`rand8 <= maybe_weapon_hit_probability`); speed += acc * dt; move with `maybe_add_heading_vector` 2d2c:000c; gravity; then `maybe_collide_segment_world` (old -> new position, radius def +0x24 << 8 once armed, mask 0x100; player shots: all objects + the global list; AI shots: the friendly brains = the player) with the launcher's 0x100 flag cleared while its shot leaves. A hit on a targetable object without a successful roll is a miss (no damage) unless the class has +0x16 & 0x10 (passes through); everything else calls `projectile_detonate`.
  - `projectile_detonate` a759 (direct, hit point, object, record): ground hit + explosive + detail > 0 -> crater (38bf:036d). Damage = (rand_bits(6) + 0xe0) * def +0x26[armour] >> 8 (5000 without a projectile). Player: `player_take_hit` (not in FREE flight, DS:00e0), sfx 9 (>= 50) + `shake_x_start(0x80)` 382d:01e3, or 0x10 / 0x0f (>= 5) + `shake_y_start(0x80)` 020f (screen shake, sec. 10). Other objects: AI brains get `ai_kill_object(0, 4)`; shots by the AI only damage AI objects; class 0x1ce2 always takes 1; hit points -= damage; at 0: sfx 9, score (the player's shots: class +0x15 if enemy (+0x16 & 2) and (AI, or inside the mission rectangle 0x88 = `player_detected_test` a0f8), else -4x), `mission_notify_kill`, `enemy_killed_alert` a2fe for enemies, then either `maybe_score_ground_kill` b02b (ground objects or landed aircraft: wreck model from DS:1e32 {model, wreck} else 0x52c6 rubble, class DS:1d74, flags & 0x4aff, a smoke emitter when the explosion ends) or `ai_kill_object(0, 5)` + kill counters DS:e619 (aircraft) / e61b (helicopters). Missile hits that do not kill play sfx 0x10. Finally the explosion (big if explosive or destroyed) and `maybe_sfx_nearby` 3402:04f9 (hi-word Manhattan distance < 4 to the camera, not in the cockpit).
  - **Seeker maths** (bit-exact under emulation): `maybe_weapon_hit_probability` 28f2 (target, launcher, def): d = (|dz| + |dx|) >> 8, 0 beyond def +9; p = ((def +7 * signature) >> 6) * (range - d) * 4 / range + (100 for the player, else DS:0d8c[tier]); p = 2 * effectiveness[seeker] * p >> 8 (DS:e650 player / e655 enemy, from the far table 3bb2 by year and time of day, `maybe_init_mission_stats` ad42); against the jamming player 3/4, max 0xc0. The HUD shows p * 25 / 64 (DS:e6df). `weapon_can_lock` 6ab6 (aspect, target, launcher, def): the same range term (the player as a target counts 3/4 of the distance from tier 3, twice with the matching jammer), p >= 0x40, and for aspect tests |dx|, |dz| >> def +0xb below |dy|.
  - **Targeting** `target_designate_cb` 2d2f: called by `render_view` after the objects when DS:0114 is set (cockpit view only) with the draw list; candidates = drawn objects with flags & 0x901 = 0x901, in front, on the screen and in line of sight (segment camera -> object, mask 0x1000). Enter/a: leftmost then topmost (`target_pick_first` 3190) or the next to the right (`target_pick_next` 32a3); s/': nearest to the look marker (3215); without a request the last target DS:011a is re-acquired while it stays visible. `draw_target_designator` 30a7 draws the octagon and the lock bracket. Views F7/F8/F10 (DS:d970 6/7/8) follow DS:011a: from 200 units behind and 25 above the subject towards the target (and back), or the target's cockpit (+5 up, its attitude unless static); view 8 hides the target object.
  - **Explosions** 389f (9 records DS:b3d1, 14 bytes: object (model 0x547a), start, end = start + 1 s, sequence DS:0d74, big, smoke): the model's single face is a type-4 far callback 1068:3c27 that draws in 2D at the projected centre: big = 6 circles (colours 8/7, fill patterns DS:0e00 by age, offsets DS:0de8/0df4 growing with age, radius (0x20 + age * 0x3c / 256) units) and 16 red (0x0c) debris triangles (rand_bits(2) shapes, angles DS:0e0a); small = one colour-7 circle (DS:0dce) + 8 debris (0x0f, DS:0dd8). Rendering calls the RNG. The oldest is reused. Smoke: 2 emitters DS:b5c0 (45 s, a puff every 3 s, 10 units up), 14 puffs DS:b5e8 (model 0x99fe; type 0 stays 45 s, type 1 rises 0xe00/256 per tick and drifts for 25 s; pre-draw hook 9c17 sets the three spheres' colours and radii by age). Craters: 5 rubble objects DS:ba50 (model DS:34b6 = 0x52c6, random heading at high detail).
  - **Countermeasures.** D flare (DS:e22f) / F chaff (DS:e230): `spawn_decoy` 925b throws a decoy object (2 records DS:b532, 0x1c bytes; flare 0x5112 to the left, chaff 0x5cb6 to the right at 0x4b00 << 2 raw/tick, slowing after 1 s, falling, 5 s life; flare pre-draw hook 95de). `decoy_missiles` 36a2: each missile launched at the player with the matching seeker (IR 2 for flares, radar 0 for chaff) switches to the decoy if rand8 <= 4 * def +8 (+0x80/100/0x40/0x19 by distance vs range) and expires within 3 s; sfx 0x15, DS:e623/e629 = clock + 10. R/E jammers (DS:e5f9 radar / e5fa IR, 96fc/96d8): off always, on unless the jammers are damaged (e7f9); switching on breaks the locks of missiles on the player that `weapon_can_lock` no longer allows (3652) and updates the signature (9720, AI data).
  - **Threat counters** (cockpit lamps, sound): DS:e64c[4] illuminated (afad, 3 s via DS:b6b6), DS:e66b[4] trackers (af2c/af62, the AI), DS:e673[4] missiles in flight at the player (aedc/aefe); all cleared while damage byte 0x18 (RWR) is set.
- **Object pools:**

  | Pool | DS address | Count | Stride |
  |---|---|---|---|
  | projectiles | b2c4 | 10 | 0x1b |
  | explosions | b3d1 | 9 | 14 |
  | smoke | b5e8 | 14 | 12 |
  | emitters | b5c0 | 2 | 0x14 |
  | decoys | b532 (object at +2) | 2 | 0x1c |
  | craters | ba50 | 5 | 6 |
  | seat/chute | ba71 / ba75 | | |

- **Player damage** (`src/damage.c`; `player_take_hit` d901 is bit-exact under emulation, RNG included): DS:ba2a += damage; above DS:339a[tier] (2000..1000) a (damage >> 6) > random(100) roll kills (fate 3, `player_crash_begin`). A system is hit with probability min(total * 100 / max, 25) + damage / 5 (max 50): up to 10 weighted picks from the table at [DS:336c] (30 {weight, flags} entries; `damage_system_can_take` dc42: hits < flags & 3, 0x80 needs damage >= 40 and counts double, 0x40 only <= 50), then a scan from the last pick; DS:e7fe hits (debrief damage level), DS:e800 += DS:3310[i] * 150 / 64 (repair cost), DS:e7e0[i]++. Systems (jump table 1068:dc00): 0..4 / 12..17 stations 6..10 / 0..5 (emptied on the second hit; messages DS:336e), 5 HUD (first hit: colour 6; e7e5 > 1 off), 6 instruments (e7e6 > 1), 18/19 engines (fm_damage(1, 10..19, or 100 once both are hit twice)), 20 oil leak (engine stops 300..359 s later), 21/22 hydraulics (stick authority 50 % each, applied by `damage_effects_tick` dcbf every odd second), 23 stick jitter (random offsets e807/e809), 25 jammers off, 27 flares / 28 chaff gone, 29 pilot wounded (windscreen hole b8de; fate 1 -> dies 600..840 s later, a second wound fate 2 -> 90 s; warning a minute before, 3bc8:01da/0201; e7fd is the debrief's wound medal). Messages are far strings 3bc8:xxxx via `hud_message_4s`. `FUN_1068_d884` resets it all at mission start.
- **HUD and cockpit.**
  - `hud_init` b0c0; `draw_hud` b1ae ("SPD:", "G:%d.%d", "<< OBJECTIVE >>"); HUD colour DS:e6d9 (H key).
  - **HUD (ported pixel-exact: `src/hud.c`, `tests/hud/regress.sh`).**
    - **Gating and layout.** `draw_hud` runs after `render_view` (clip = 3D viewport; tapes centre on the projection centre DS:d97b, 65 with the panel, 99 without) and before the panel. It copies 12 layout words to DS:b82e: DS:2524 with the panel (DS:d960), else DS:250c (also cockpit view with Backspace). It draws the windscreen bullet holes in the cockpit view (`gunsight_draw` b97f: bullet.pic 2x 48x38 sprites masked by bulletm.msk, 2 hits max, positions from `random` in b8de). Nothing else is drawn if DS:e7e5 > 1 (HUD damaged) or after ejecting. The message line and the stick cursor, and then the rest, need the cockpit view (DS:d95b) or cfg byte 9 (DS:010f, "HUD in outside views", default 1; jrlt91.cfg has 0).
    - **Elements** (all in the HUD colour; text is the cached cyr4x6 font, unclipped):
      - look marker DS:e6e1/e6e3 ("-v-" plus a boresight cross 10·2^(zoom−7)+4 px lower). `update_look_marker` 1ec0:b2f0 recomputes it only when DS:e6e5 is set: at start, after the menu and on a view change, but not on Backspace.
      - "G:%d.%d" from FM +0x23e: hi = (G+256)>>8, lo = |((G+256)·100)>>8| mod 100, so 1.05 G prints "1.5".
      - number tapes `hud_draw_number_tape` bbab, step 10 below 200 and 50 above, labels every 2 steps, 5 px per step, line from cy−22 to cy+27 or the zero tick. Left: altitude in metres = (min(obj +0xb, 30000) + desc +0x35 (−16 for the Su-25)), floored at 0, ×3048/10000 (FUN_1068_d854). Right: speed brain +0x1b ×3600/3281 (km/h), labels right-aligned in 4 characters.
      - climb scale `hud_draw_vsi` b68c: "<" at DS:010b·0.3048/4, ±25 px, x 12..16. Throttle `hud_draw_throttle` b73b: ">" at FM +0x1a9 / 2, x 300..308.
      - compass `draw_compass_tape` ba58 (y 7, x 121..201, 2 px per degree, the 10° labels "%02d" with the cardinal letters "nesw", which are C/B/Ю/З in the Cyrillic font).
      - waypoint cue "<|" / " |>" / "<|>" at 156,1: `bearing_between` 7afc to DS:e3d7[DS:e447] minus heading, ±3°.
      - target class name (class +4) centred at layout y−5, and "<< OBJECTIVE >>" (flag 0x400) at y−17.
      - weapon "%s:%d" (name from DS:1efc keyed by the def DS:e1e5, 0 = "* DAMAGED *"; count DS:e203[station]).
      - "X%d" = 2^(zoom−6); "T" (DS:e665); "STALL" (FM status 7); the keyboard/mouse stick cursor `hud_draw_stick_cursor` ba09 (3x3 box at stick·6/5/3, stick/3).
    - **Messages.** `hud_message_set` b7ff copies the text to DS:b84c, x = 160 − 2·len, expiry = clock + secs·256. `hud_message_4s` b849 is 4 s (out of fuel, damage, AI); `hud_message_n` b85d is 1 s and is re-sent every frame by the FM above the ceiling. Drawn at y 21 until the expiry.
    - **Colour.** DS:253c[time of day] = 4 by day, else 0x0e. 'h'/'H' cycle DS:e6d9 over 0..15, and DS:e6dd = idx | 0xff00. The target designator 2d2f → 30a7 also uses it: a 3/9 octagon `draw_target_bracket` 2f7f, plus a second one sized by the hit probability (DS:e6df) when a guided weapon locks.
    - **Verification.** All HUD pixels match in every capture: p9, p10 (with the HOUSE octagon at 7,66), end/g05 and f05, the render/cap2 outside views, and build/shots/hud (zoom, colours, no panel, T, weapon names, stick, flight, stall, negative G).
  - `cockpit_load` c6aa loads cmp_frg.msk, rwr_frg.msk, hz_frg.msk, frg_m*.msk and cp_frg*.pic, and sets up the gauge windows. The mask layout table is at DS:2d7a (1068:d63a); see `docs/formats/msk.md`. The frg-{cga,ega,tndy,mcga}.bin names are in the string table but the files are unused.
  - `draw_cockpit` c7b3; Backspace toggles the panel (DS:b276).
  - **Cockpit (ported: `src/cockpit.c`, MCGA path; `tests/cockpit/regress.sh`).** *Pages:* without a hardware page flip (DS:dcf3 bit 1) the game draws the 3D view on the back page and `gfx_present` copies the dirty rows of the clip rectangle to the screen; the cockpit draws its lamps, switches and needles straight onto page 0 (`cockpit_set_page_a` d603 while DS:2f9a = 1), each display renders on the back page and presents only its own rectangle (c3e3), the 16 canopy/dashboard pieces (DS:2d7a, 0x17-byte records, flag 1 masked by frg_m*.msk, flag 2 re-captured from page 0 every frame by d748) are blitted onto the back page every frame (d790), and the loop's present copies only the viewport rows 0..130 (DS:2d72). First cockpit frame (game_main 1068:12a0): cp_frg2.pic reloaded into the back page, `cockpit_reset`, pieces captured, after the 3D view pieces + whole-page copy. Everything else is incremental: caches of what is on screen (0xffff after `cockpit_reset`) decide what is redrawn. *Displays* (c2f6 struct 0x24 bytes, timer period >> DS:e609 cockpit speed): attitude ball HZ (64,126) = `render_view` of the empty world DS:00f2 (sky 9, ground 6) with the analytic horizon (DS:076e = 1, half FOV DS:e06b = 0x1e0 = 60 deg, the player's pitch/roll: nose above 60 deg shows only sky); RWR scope (208,158) = bf2b: black, a pixel per contact (DS:e231[20]; objects with flags & 0x6001 == 0x2001 - class objects get class+2 | 0x801 in world_create_object 4234 - within (w+h) << 8 << (DS:e2f9-1) of |dx|+|dz|, rotated by -heading, >> DS:e2f9; scan every 4 s of the global list and own cell, one more cell per second; colours DS:0e32..0e36 by class kind +0x12 / altitude / projectile), white centre; compass tape (272,175) = misc2.pic background + ba58 (ticks every 5 deg, labels every 10, n/e/s/w). Each display is masked with its bezel save through cmp/rwr/hz_frg.msk. *Gauges* (17a2 struct 0x5e bytes): VSI (DS:010b * 3048/10000), altimeter (metres d854; needle m % 100, 3-digit drum of m / 100 in 4x6 text via a callback that also re-captures the background), airspeed (brain +0x1b * 3600/3281); two scales switched at +0x46 (1ec2); needle angle (v-min)*2880/(max-min+1)+offset, tip with rounded Q14 sin/cos, x scaled by DS:0694/4. *Lamps* (d16f, c864, cfe7): threat warning lamps (DS:e64c/e66b/e673 classes 0 and 2, missile lamps blink per frame), jammer/brake/airbrake switches and the waypoint knob (misc2.pic sprites, colour 0 transparent so the previous knob shows through), fuel lamps (+0x1fb: 0 / < 250), waypoint-reached lamp (DS:0e86), the eight system lamps and station damage dots (damage bytes DS:e7e0[...]), gear lights (down green / yellow above 100 units, up red / grey), flare/chaff bars, station load dots (empty red, loaded white, selected green), RWR threat-direction lamps (40f0: nearest contact whose AI brain targets the player; sector ce94). Damage byte e7e6 > 1 stops the HZ/compass/gauges/RWR lamps. Damage bytes, threat lamps and projectiles (RWR refresh, missile contacts) are fed by src/weapons.c / damage.c; the AI threat kinds come with the AI. Verified 0 px on rows 131..199 against p9/p10/a05 and, via fitted instrument inputs, against 28 in-flight captures (build/shots/cockpit).
- **In-flight keys.**
  - Menu and session: Esc opens the menu bar (2d62:068c); Ctrl-C prompts to exit to DOS; Ctrl-P pauses; Ctrl-Q ends the mission; shift-C ejects.
  - Targeting and navigation: Enter/`a` and `s`/`'` cycle targets; `z`/`Z` select the next/previous waypoint (DS:e447).
  - Display: `+`/`-` zoom (DS:cd9c); `,`/`.` set terrain detail (DS:e2f9 0..9).
  - Arrows: with keyboard control they nudge the stick; otherwise they pan the view (shift-arrows always pan; keypad 5 recentres).
  - Views (DS:d970), set via 1068:1593:

    | Key | View |
    |---|---|
    | F1 | 1 cockpit |
    | F2 | 0xF reverse |
    | F3 | map (2f5e:1ba8) |
    | F4 / sF4 | 0xB / 0xC side |
    | F5 | 0 chase |
    | sF5 | 0xE front |
    | F6 | 2 track |
    | sF6 | 5 orbit |
    | F7 | 6 player→target |
    | F8 | 7 target→player |
    | F9 | 3 overhead |
    | F10 | 8 target cockpit |

  - Any other key goes to `fm_handle_key`.

## 7. AI (1068)

Full write-up: `docs/re/ai.md`; port `src/ai.c` + `src/aimath.c`, verified against the original under unicorn (`tests/ai/run.sh`).

- **Brains.** A brain (0x2b bytes, 0x16 for populated sites) follows its object header (`obj_brain_ptr` 214f: +0x12 or +0x18). `ai_load_state` 219e / `ai_store_state` 2220 copy it to the working copy DS:e378 with the header at DS:e360 and the class performance words (turn, max/cruise/slow speed, acceleration, cruise altitude) at DS:e347. Fields: +5 flags, +6 wake link, +8 last think, +a wake, +c state, +d engagement phase, +e timeout, +10/+11 weapon system/rounds, +12 engagement timer, +14 target, +16/+18 script, +1a speed (24.8), +20.. state parameters (packed goal, target + offset, leader).
- **Scheduler.** `ai_scheduler_tick` 4634 pops every brain whose wake time (DS:e345 list, sorted) has come, runs `ai_think` 472a and re-queues it at clock_sec + DS:b464; a rider (state 0x15) pulls its leader first; inactive objects drop out. The renderer wakes every object it draws (`ai_wake_object` 454a from 1ec0:42ff/6dfc), so visible brains think every frame. The loader runs `ai_kill_object` 516c (event 0) once per brain; this pass draws no random numbers.
- **Motion** is kinematic (no flight model): speed, heading, pitch and roll approach targets at class rates and the object moves speed*dt (2d2c:000c). States: 0 idle, 1 site (turn to the target), 2/3 goto, 4/5 attack/follow, 6 patrol, 7 falling wreck, 8 climb, 9 wait for the player, 0xa take off (taxi, line up, roll; helicopters vertical), 0xb land, 0xc..0x14 dogfight manoeuvres, 0x15 ride a leader, 0x16 burning. Ground vehicles (class kind 2) only turn and drive straight to their script waypoints (no roads).
- **Engagement** `ai_engage` 6d20 (named `ai_vehicle_move` before): sensor search 66b2 (range, signature, jammers DS:e5f9/e5fa, chaff/flares DS:e629/e623, year/weather factors DS:e650/e655, tier, line of sight; RWR illumination afad), lock `weapon_can_lock` 6ab6 (DS:e66b), fire `launch_weapon` 2334 with lead 714c, reload.
- **Events and scripts** (`ai_behaviour` 51e0): timeout, arrived, engagement on/off, hit, destroyed (-> state 7), out of ammunition (-> the nearest airfield's landing script, 7a54/7b69). Per-object scripts (attr 0x89, slot references resolved by 8074 at load) are `u16 delay, u8 op, args` records; without a script the default behaviour takes off, patrols random legs and picks dogfight manoeuvres with the RNG.
- **Detection / intercepts.** `player_detection_update` a13f: DS:e60a = player inside the 0x88 rectangle DS:e61f/e625/e62b/e633; illumination or locks set the alert DS:e64b / tracked DS:e654 and the last known position DS:e659. `enemy_intercept_dispatch` a360 sends the nearest patrolling enemy flyer, or reuses a dead aircraft at an airfield (random class 917b). `enemy_killed_alert` a2fe raises the alertness DS:e66a.
- **Player wreck.** `player_crash_begin` 9862 puts the player's brain (class DS:1d06) into state 7; `player_wreck_update` 98e1 runs `ai_think` every frame until `player_death_finalize` 97e8 sees it on the ground.
- **Aircraft shadows** (`ac_shadow_pool_init` 9e16, `ac_shadow_update` 9e9e; port: game.c). Five shadow objects (su25sh 0xa4a2, flags 4, hidden) live in the slots DS:b69e..b6ae {shadow, owner}. Below HIGH detail a change of DS:e666 releases all (owner brain +5 &= ~8, shadow hidden). At HIGH, once per clock second: owners that died, became rubble (0x52c6) or are more than 0x138800 raw (XZ Manhattan, 1068:97ac) from the camera are released; then, unless the weather DS:e669 is 1 or 4, the world's global list is scanned for objects with flags & 0x801 = 0x801, a brain whose class has +0x16 & 4 and kind +0x12 <= 1 (aircraft, helicopters), not the player, not rubble, within range and without brain +5 bit 8: the first free slot (from the top) takes it, sets bit 8, wakes the brain (454a) and shows the shadow with the model from the table DS:1d8e ({model, shadow} pairs, default su25sh). Every frame the shadows copy their owners' x, z and heading (y stays 0). Not compared with a capture (no AI flyer near the start of the captured sessions).
- The blinking lights / rotors of 38bf:016e are ported in the renderer (`render_animate`); the radar dish angle DS:92f2 is kept but nothing in the port reads it yet (see plan.md).

## 8. Front end, career, config (2f5e, 2ea2, 2d62, 3857)

- **su25.cfg** (0xeb bytes, magic 0xbb). Layout:
  - [1] video, [2] control, [3] sound flags, [4] sound device, [5] detail
  - [6] cockpit speed DS:e609, [7] DS:010e, [8] easy landings DS:d958, [9] DS:010f, [10] flicker DS:0110
  - [11..] 4 pilot records of 0x38 bytes (DS:e80e)

  `config_load` 3857:01bf, `config_save` 056e.
- **Pilot record** (0x38 bytes; current pilot copied into globals):

  | Offset | Field | Global |
  |---|---|---|
  | +00 | active | DS:e3a4 |
  | +01 | name[31] | DS:e3a5 |
  | +21 | s32 total score | DS:e60f |
  | +25 | medal bits | DS:e615 |
  | +26 | win streak | |
  | +27 | campaigns-won bits | |
  | +28 | campaign year 0..2 | DS:e668 |
  | +29 | rank 0..6 | DS:e693 |
  | +2a | promotion points | |
  | +2c | custom loadout flag | |
  | +2d | hardpoints[11] | |

  Death clears the slot. The difficulty tier is DS:e667 = DS:33b2[rank] = {0,0,1,1,2,3,4}.
- **Options and defaults.** argv/cfg options are in the table DS:344a {name*, byte* target, value}:
  - video → ba46: cga 0, ega 1, mcga/vga 4, tga 5
  - control → d956: j 1, k 2, m 3, m2 4
  - sound → d972: pc 1, adlib 2, tandy 3, cms 4; `quiet` sets d973 = 0
  - detail → e666: low/med/hi
  - `simple` sets DS:0111

  The hardware defaults come from `detect_video_adapter` 1ec0:350e (caps DS:de41) and `cpu_benchmark` 2cc5:0246, which also picks detail and cockpit speed.
- **End of mission** (ported in `src/mission.c`, screens in `src/frontend.c`, all 0 px against DOSBox, `tools/frontend_regress.sh`):
  - `evaluate_mission_end` 2f5e:0b48: 0x8a missions: landing 2, fate 0, score 0. Dead (fate DS:e3a3 >= 3): `pilot_clear_current`. Otherwise landing DS:e5f8 = 3 if within 2 x RUNWAY radius (XZ Manhattan, hi words) of the landing point DS:e5d2 and FM +0x2a6 == 1; 2 if within 512 units (hi word <= 1) of a type-6 runway box (78ce, extents in RUNWAY's descriptor area DS:9448..945c) and FM status 1; else 0 (when the nearest friendly brain object is 4 units closer than any enemy and DS:e60a is set it rolls `rand_bits(2)`, but the landing 1 it would select is overwritten by 0). Ctrl-Q on the runway therefore gives landing 2 ("you are at the wrong base") because start and landing airbases differ.
  - `mission_debrief` 1068:7529: dead and not 0x8b: funeral picture only (2f5e:10d4 also clears the pilot), then back to the roster. Dead in a 0x8b mission: event 0x46 first. Then entry 3, `score_mission`, and unless 0x8a a picture: success -> brag (10bc), or square (10e5) in 0x8b missions; failure -> funeral if dead, else solitude ("solitud", the guard in the snow, 10c8). `show_fullscreen_pic` 2f5e:108a waits for a key. Then the MISSION OUTCOME report `show_report_screen(buf, 0, 8, 0x14, 0x90, 0x88)`: promotion offer first (y/n), "Enter to continue / S save to disk" is part of the enroll picture; Enter turns pages and leaves on the last one; then mission select (or the roster after a death).
  - Test EXE for the success path: patching 1068:7591 (unpacked file offset 0xa051) `99 89 46 f2 89 56 f4` -> `b8 10 27 99 90 90 90` makes mission_debrief score every mission with raw 10000 while the overlay still writes its own text (`build/re/SU25_SCORE10K.EXE`, from SU25_NOPROT.EXE; `--raw-score 10000` mirrors it). The captures confirm the formula below: Lt. Colonel, Ctrl-Q on the runway: RECON 1991 4000, SHIP 1993 6500, Soviet Hero's medal both times.
  - `score_mission` 2f5e:0e2f: success = raw >= 1000 (streak +1, campaigns-won bit, else streak 0). s = DS:e60b (in-flight score) + raw; fate 3 +500, fate 2 +200; < 0 -> 0. Landing 0: s >> 2; 1: lo16(s)*35/100 (`muldiv`, sign-extended); 2: s >> 1; 3: s. Then s = s*(tier+2)/5, s = s*DS:2432[year]/100 ({80,100,130}%), easy landings DS:d959: s*2/3, DS:d95a: 0, clamp >= 0. Total += s, promotion points (16 bit) += s (0 at Colonel); offered if DS:2262[rank] {1000,2000,2000,2000,2000,2000,1} < points.
  - Promotion thresholds DS:2262; ranks are Jr. Lieutenant..Colonel (strings.bin 110..116).
  - Medal rules (one of 0x10/0x02/0x08/0x04 per mission, plus 0x01; skipped if DS:d95a):

    | Bit | Medal | Rule |
    |---|---|---|
    | 0x01 | Superior Performance | DS:e7fd != 0 |
    | 0x10 | Supreme Soviet Medal of Honor | tier >= 4, DS:e7fd, s >= 4000, success |
    | 0x02 | Soviet Hero's | tier >= 3, s >= 3000, success |
    | 0x08 | VVS Special Air Combat | tier >= 2, kills DS:e619 >= 6, success |
    | 0x04 | Aviation | tier >= 1, DS:e619 + DS:e61b >= 6, success |

- **Loadout.** `apply_loadout` 2f5e:33a2: for each of DS:30d3 = 11 stations, entry = DS:3138[hp] + 5*weapon: DS:e1eb[hp] = word +0 (weapon definition, 0 = none), DS:e203[hp] = word +2 (rounds/stores), DS:e219[hp] = byte +4 (used per trigger pull: 10 for the cannon, 1 otherwise). With reset: station DS:e201 = 0, DS:e1e5 = DS:e1eb[0], flares/chaff DS:e22f/e230 = 0xff. Station 0 is the cannon (def 0x1462, 2400 rounds). Weapon 12 has no definition: it is a **drop tank** (the "FUEL" label in WEAPONS.PIC); leaving the loadout screen sets DS:2cc2 = 500 per tank, and `fm_create` sets the FM fuel +0x1fa = +0x202 (750 in su25.fmd) + DS:2cc2 (24.8). The flight model reads nothing else of the stores (no weight term).
- **Text.** strings.bin is NUL-separated: entry n is found by skipping n NULs. `strings_bin_get_copy` 2f5e:0d6f returns entry n. The report/template engine is 2f5e:003f/0415/1dfd (control codes 0..0x14, word wrap, PgUp/PgDn).
- **Screens.**
  - title 2c44 (below); roster 2266 (Up/Down, Enter, +/- rank, D delete, L/S load/save)
  - Pravda 1591 (date, weather, 4 news, campaign story); map 1ba8
  - brag 10bc, solitude 10c8, funeral 10d4, square 10e5 (`show_fullscreen_pic` 108a); see End of mission
- **Title sequence** `title_sequence` 2f5e:2c44 (ported: `src/title.c`; `tests/title/run.sh`: the static phases are 0 px against DOSBox, the moving ones within a few px of the frame-time-dependent positions).
  - Five 0x18-byte objects on the stack (zeroed, flags 1) chained su25 0x9ea0 -> hell 0x6052 -> eoa 0x5430 -> sickle 0x99b4 -> hammer 0x5e28 form the global list of the world DS:2bfe (ground = sky = 4, one empty cell). `render_view` with the camera at the origin, angles 0, zoom 8, viewport 0,0,320,200.
  - Each frame: blink lights, `game_clock_tick`; state 0 -> `music_load`, `sound_init`, `music_play`, `game_clock_reset` and the initial positions (hammer x -0x70800, sickle x 0x70800, both z 0xbb800 yaw 0x5a0; eoa x 0xc00 z -0xc800; hell x 0x1400 z -0x1f400 pitch 0xaa0; su25 z -0x1f400 pitch 0x28; raw). Then the movements of the set state bits, `render_view`, the explosion (bit 0x10), the credits (bit 0x40), present, key, keyframe.
  - Movement `title_lerp` 2932(field, target, end): field += (target - field) / ((end - clock) / dt) (signed long divides, a 0 quotient counts as 1), so every motion lands on its target at its end time. Bits: 1 hammer/sickle z -> 0x19000, x -> 0x100 and spin (yaw = (s>>8 % 360)·8 of s -> 0x92400, pitch likewise of t -> 0x5a000), snapped to z 0x19000 yaw 0x5a0 pitch 0 on arrival; 2 eoa z -> 0x19000 with y = -(z/7 + 0x3200); 4 su25 z -> -0x2800, y -> 0x1e00; 8 hell z -> 0xfa00, x -> -0x3200 (back behind the camera once z <= the eoa's); 0x20 hammer/sickle y -> 0x6400, x -> -0x9600; 0x40 credits y·256 from 0xc000 -> -0x19000: the DS:2b86 lines 8 px apart, drawn with the 4x6 font in black at x = (200 - 2·len) & ~3 while 0 <= y < 190.
  - Keyframes at the whole seconds of DS:2bea (0, 15, 39, 41, 43, 47, 70, 84): 0 s bits 1+2 (ends 43/41 s); 15 s bit 4, su25 z = 0x1f4000 (end 47 s); 39 s bit 8, hell z = 0xfa000 (end 41 s); 41 s bit 0x10, bits 2/8 off, hell and eoa hidden behind the camera; 43 s bits 1/0x10 off; 47 s bit 4 off, bits 0x20 (end 70 s) and 0x40 (end 84 s); 70 s bit 0x20 off; 84 s state 0: mute, music stop, `sound_shutdown`, and the whole sequence (music included) starts again.
  - Explosion `title_draw_explosion` 298e(0, -0x6400, 0x19000, t0 = 41 s), e = clock - t0: radius = screen size of 30e/768 + 16 at that depth, three discs (offsets DS:2c1e/2c2a scaled by e/768, colour 8/7/8 with the pattern DS:2c36[4e/768]), then 8 debris triangles (`rand_bits(2)` each: the title consumes random numbers) of size radius/8 at distance (32i)e/768 rotated by DS:2c0e[i], colour 0x0c (shape 2 is drawn like shape 0 here).
  - Keys: any key but Esc/Ctrl-C ends it (`sound_stop`, `view_free`, `music_stop_free`, `sound_shutdown`); Esc/Ctrl-C mute, ask `confirm_exit_to_dos`, resync the clock and unmute.
- **Front-end details** (established while porting `src/frontend.c`; every screen is 0 px against DOSBox, see `tools/frontend_regress.sh`):
  - Colours on VGA: DS:cd2c = 1 (256-colour palette indices), DS:cd2d = 0. Titles and selected entries use 4, body text 0, key help 15.
  - `gfx_fill_rect` takes `colour | pattern<<8`; 0xff is solid. Pattern 0x5a is a 50% checkerboard (odd rows use the high nibble, even rows the low one, bit `x&3`): roster bottom strip, popup shadows.
  - `blit_rect` 2c67 on MCGA skips colour 0 (2c67:0398); `bitmap_blit` 1ec0:c0f5 is opaque.
  - Text glyphs 0x15..0x1f of prop.fnt are the key icons (− + SPACE ESC PgDn PgUp ↑ ↓ ↵ ← →); MISC pic holds map markers.
  - `draw_wrapped_text` 2f5e:1dfd(fill, title, h, w, y, x): any byte 01..1f except 13 forces a line break (drawn as its 0-width glyph); after a line, spaces and control bytes are skipped except 01, so `01 01` = blank line but `0a 0a` = one break. A word that overflows backs off to the last space/control. The next page pointer goes to DS:e6f5[page].
  - `expand_report_template` 2f5e:0415 (switch table at 2f5e:0859, decoded from raw bytes): `text_insert(s, n)` deletes n bytes at the cursor and inserts s, then the scan continues 1 byte later, so several inserts at one cursor come out in reverse order. Codes: 00 end, 01/04/0e/10 kept, 02 section break (DS:b708[]), 03 → byte 13, 05 nn place name of mission slot nn, 06 mission+total score (strings 0x24), 07 fate/landing story (0x12+random(5), 0x17, 0x38+fate, 0x3e+fate, 0x7e), 08 promotion (0x6c/0x6d) + mission medals + "PERSONNEL REPORT" (once), 09 aircraft damage report (DS:e7fe, DS:bab4), 0a "enemy's" (0x23+year), 0b weather report (0x59 + 0x25+weather + wind 0x60/0x61, both empty), 0c "SU-25", 0d repair cost DS:e800, 0f strings 0x58, 11 rank, 12 career medals, 13 score or "New pilot.", 14 name.
  - Roster template DS:2750 `Name: 14 01 Rank: 11 01 Summary: 13 12`. Career ribbons are blitted transparently and never erased, so they stay on screen when moving to a pilot with fewer medals (the original does this too).
  - Pravda RNG order: pick_weather (if DS:1df3), face sx, face sy (random(3)*32 in faces pic), day random(28)+1, month random(5) (Nov..Mar, DS:2650), campaign story random(3)+6, two stories random(9) (rejecting used ones). Headline = strings 0x65+2*year and the next entry.
  - Mission placement (1068:81d2, sec. 5): position mode 2 = `random(count of type t)` and a forward probe to the next unused location; the slot's place name is the location's name byte. Confirmed: the picks that reproduce the waypoints of a capture also reproduce the place name in its briefing.
  - Map: `world_to_map_xy` x = (pos_x>>16)*211/1031 + {3,98,61}[year] − 4, y = 0xb6 − (pos_z>>16)*183/1031 (positions in memory are file units <<8). Legend at DS:2668 {236,86},{8,84},{4,84}; the landing waypoint is listed last.
  - Loadout: weapon id per hardpoint DS:314e; stock DS:3172[id][rank]; Up/−: previous id with stock, Down/+: next id until the list's 0xffff; Left/Right walk DS:31f9. Weapon 12 is a drop tank (+500 fuel each, DS:2cc2; see Loadout below). Leaving saves su25.cfg with the custom-loadout flag set.
  - su25.cfg written by the port is read back correctly by the original.
- **In-flight menu bar** 2d62:00d0: 5 menus (DS:106e count, DS:1070 0x18-byte descriptors): ?, SOUND, CONTROL, VIEW, SIM. Popups use 2ea2:0553/05fa/0648. Ported in `src/menu.c` (menu region 0 px against `build/shots/game/m*.png`).
  - Descriptor: +0/+2/+4/+6 drop-down box (menubar_layout 000e: w = width·4 + 0x18, h = count·9 + 2, x = title x moved left by 8 until it fits), +8/+a/+c/+e title box (x from 8, w = len·4 + 8, h 9), +10 title, +12 far items (seg 3b8e, NUL separated), +16 count, +17 width. Items start with a check slot (0x1d or ' ', menubar_set_check 061b with menu<<8|item); '#' = 4 spaces, a trailing '*' = separator line (format_item 04ec).
  - Colours: bar/box 0x0c (menubar_set_bg_color), highlight 0 with white text, else black text; bevel 8/4 + 0x5a shadow (draw_bevel_box 02be); "STORMOVIK (TM)" at (0x100, 2). Keys: arrows, Home/End, Enter, Esc (0xffff), Ctrl-C.
  - Actions (inflight_menu 068c): 0 END MISSION (DS:cd88 = 0), 1 exit to DOS (confirm_exit_to_dos 2ea2:0acf), 2 About (0b0d); 0x100..0x103 sound flags DS:d973; 0x200..0x203 control device (keyboard, joystick, mouse, hi-res mouse; clears the stick); 0x300.. views {1, 0xf, map (queues F3), 0xb, 0xc, 0, 0xe, 2, 5, 6, 7, 3, 8}, 0x30d/0x30e zoom; 0x400..0x402 detail, 0x403..0x405 cockpit speed DS:e609, 0x406 easy landings (also sets DS:d959), 0x407 flicker; afterwards maybe_init_mission_stats + apply_time_of_day.
- **Disk swap and errors.**
  - 2ea2:06d2 shows "Please insert %s" and is used as a callback by the EALIB opener.
  - Fatal error screens: 0773 INTERNAL ERROR, 07a6 OUT OF MEMORY, 07bb DISK ERROR.
  - `fatal_exit` 2d5a:000e.

## 9. Sound (3402, 3aab)

- **Driver loading.** `sound_init` 3402:0002 loads `DS:2c7a[dev]` (ibmdrive/adldrive/tnddrive/cmsdrive.drv) from the archive. Its header is u16 size, u16 hdrlen. The entry point is far `seg+((hdrlen+15)>>4):0000`, stored at DS:b8c4.
  - The function then calls fn 0x12 (init). For AdLib it also calls fn 0x1e(0, d), where d = clamp(`cpu_benchmark` − 0x14, 0, 0xe) + 6 sets the register-write busy-wait.
  - `sound_shutdown` 00ed: stop song, fns 0x0a, 8, 6, 6, free.
- **Calls.** All calls go through `call_driver_far` 2cc5:060f(fnptr, fn, a, b, c) as a far cdecl call. The driver returns with RETF and dispatches `fn<0x20` through a near table at code 0x25 (file 0x35).
  - `drv_call` 0268 is unconditional. `drv_call_if_enabled` 02a0 only calls when DS:d973 bit 0 is set.
  - Full function list and internals: `docs/formats/sng.md`.

  | fn | Purpose |
  |---|---|
  | 0x00 | play sfx (id, a, b) |
  | 0x02 | stop sfx id |
  | 0x04 | update sfx args (engine pitch/volume) |
  | 0x06 | tick (called from the INT 8 ISR at 256 Hz) |
  | 0x08 | all off (= 0x18) |
  | 0x0a / 0x0c | mute / unmute |
  | 0x12 | init |
  | 0x16 / 0x18 | play song (far pointer) / stop song |
  | 0x1e | AdLib delay |

- **Flags DS:d973.** Bit 0 enables sound (`quiet` clears it). Bit 1 enables engine and external sounds plus the launch warnings. Bit 2 enables the lock warnings and also the launch warnings. `sound_apply_enable` 01e8 (in-flight SOUND menu 2d62:0925..0943) calls fn 0x0c, or fns 8 and 0x0a.
- **Music.** There is only one tune, `*russi.sng` (DS:2cb6[dev]; Tandy and CMS share cmsrussi). It plays only in the intro/title sequence `maybe_title_sequence` 2f5e:2c44:
  - `music_load` 0138 → `sound_init` → `music_play` 01ba (fn 0x16) when the sequence starts.
  - Ctrl-C/Esc there: `sound_mute` 0222 → exit-to-DOS prompt → `sound_unmute` 0245.
  - Any other key: `music_stop_free` 017d (fn 0x18), then `sound_shutdown`.
  - `game_main` calls `sound_init` again at 1068:0353 (no music) and `sound_shutdown` at 03b7. It mutes and unmutes around several modal key handlers (1068:04c9/04d3, 05ec/05f6, 0625, 07bf/07cf).
  - The other front-end screens (roster, Pravda, briefing, debrief) are silent.
- **Sfx ids** (driver fn 0; the names are the port's `SFX_*` in `src/sound.h`):

  | id | sound | played by |
  |---|---|---|
  | 0x00 | touchdown thump | `player_aircraft_update` 2e81:017b when FM status becomes 1 (on ground); FM ground contact 34b6:04c3 |
  | 0x03 | radar-lock warble (loop) | `sound_update_frame`: DS:e66b ≠ 0 (a radar launcher tracks the player) |
  | 0x04 | radar-missile launch tone (loop) | `sound_update_frame`: DS:e673 ≠ 0 (radar missile in flight at the player) |
  | 0x05 | IR-lock beeps (loop) | `sound_update_frame`: DS:e66f ≠ 0 |
  | 0x06 | motor whine (loop) | `sfx_6_long` 030a (gear key `g`, 0x100 ticks) / `sfx_6_short` 0341 (key `v`, 0x40 ticks) via `fm_handle_key` 34b6:02a9/02e4; external views of class-kind 2 objects, and of turning kind-4 vehicles (1 s) |
  | 0x07 | cannon burst ×3 | `fire_weapon` 1068:3644 → 03d5 when the weapon's projectile model is 0x4e12 (gun); AI guns seen from view 7/8 (`ai_engage` 1068:70e6 → 044c) |
  | 0x09 | big explosion | `projectile_detonate` 1068:a85f/a93a (player hit ≥ 0x32 / object destroyed), `player_death_finalize` 1068:9819, crash in `player_aircraft_update` 2e81:01d8, `game_main` 1068:075d (eject) |
  | 0x0e | (glass breaking?) | only `gauge_break` 1068:1cf6 (via `gauges_break_all` 1d16) and `display_break` c688, which nothing calls (no near or far reference in the image): the broken-glass gauges are dead code in this version |
  | 0x0f | small hit / bullet impact | `projectile_detonate` 1068:a886 (player hit < 0x32 by a non-explosive), `maybe_sfx_nearby` 04f9 (impact within Manhattan distance 4 of the camera, outside the cockpit) |
  | 0x10 | explosive hit | `projectile_detonate` 1068:a886/a92e (player hit by an explosive, object damaged by a missile (model 0x6052)) |
  | 0x12 | nearby explosion | `maybe_sfx_nearby` 04f9 for explosive projectiles |
  | 0x14 | engine (loop, args pitch 0..300, volume 0..200) | `sound_update_frame`: own engine pitch = 2·(thrust FM+0x1a9 [+ \|speed\|/16 when thrust ≥ 25]) ≤ 300, volume 200 (ejected: 0, 50); fn 4 when the pitch changes. In views 7/8, another aircraft: (0x96 + speed/4, 0x96) |
  | 0x15 | release ×3 / flare-chaff pop | `fire_weapon` for model 0xa9e4 stores (arg 3); `drop_flare` 1068:968b, `drop_chaff` 96ce |
  | 0x16 | missile launch whoosh | `fire_weapon` for other stores, unless sfx 6 is running; it also resets DS:e775 so the engine restarts |
  | 0x17 | rotor chop (loop) | `sound_update_frame`: views 7/8 on a class-kind 1 object (helicopter) |
  | 0x18 | click | `sfx_18` 03b2: camera shutter (`fire_weapon` 1068:3428), brake key `b` (34b6:02bd), `game_main` 1068:0697 |
  | 0x19 | IR-missile launch tone (loop) | `sound_update_frame`: DS:e677 ≠ 0 and no radar missile |

  The driver also has ids 1, 2, 8, 0x0a..0x0d, 0x11 (part of 0x10's script), 0x13 (a second engine) and 0x1a+ (PC song instruments). The game never plays them.
  The threat counters are indexed by seeker type: 0 = radar (decoyed by chaff), 2 = IR (decoyed by flares). DS:e66b[] counts launchers tracking the player (1068:af57), DS:e673[] counts missiles homing on him (1068:aef3).
- **`sound_update_frame` 3402:059d** (called once per frame from `game_main` 1068:13d9; the decompile is wrong, read the asm). Port: `sound_update_frame()` in `src/sound.c`.
  - Locals come from the view (DS:d970, only when d973 bit 1 is set):
    - views 0,1,2,6,11,12,14,15 → own engine, if player object +2 bit 0 is set and DS:e806 = 0.
    - view 9 → own engine.
    - views 7/8 → the subject DS:011a, if (+2 & 0x801) = 0x801 and its brain (1068:742a) +0x0c ≠ 0, by class kind (1068:741c, +0x12): 0 aircraft engine, 1 rotor, 2 motor, 4 vehicle. For a vehicle with brain +0x0d set and descriptor not 0x7db2/0x83a4/0x82b4, when object+0x12 / 8 changes, DS:2cc0 takes the new value and DS:b8c8 = clock + 0x100.
  - The four warning loops 3/5/4/0x19 (state DS:b8bc/b8b6/b8be/b8b8) are mutually exclusive. They need cockpit HUD DS:d95b and not ejected DS:bab4. Changing one starts or stops it and clears the other three.
  - Motor 6 (DS:b8ba) runs while wanted or while clock < DS:b8c8, and suppresses everything below.
  - Then come rotor 0x17 (DS:b8c2), the subject's engine 0x14 (DS:b8c0) and the own engine 0x14 (DS:e775 = last pitch).
- **Port.** `src/sound.c` runs the original driver machine code from the user's archive on a small 8086 interpreter (`src/x86.c`).
  - Port writes 0x388/0x389 go to Nuked-OPL3 (OPL2 mode); 0x42/0x43/0x61 go to a PIT-channel-2 square wave.
  - The tick runs at 1193182/0x1233 Hz in the SDL audio thread, or headless via `sound_render`.
  - `tests/sound/compare.sh` checks the per-tick register-write stream against the same driver under unicorn (`tests/sound/drvtrace.py`). It is identical for both songs and all 26 sfx ids on AdLib and PC speaker.
  - Tandy/CMS (SN76489 / SAA1099) are not emulated.

## 10. Input and timer

- **Keyboard.** `kbd_install` 33da:000e installs a custom INT 9.
  - The ISR 33da:0056 puts scancodes into a 64-byte ring DS:282c (read pointer DS:28fb). It chains to the BIOS only when cs:00d3 bit 0 is set.
  - `kbd_read_key` 015d tracks E0/E1 prefixes, key-down state DS:287a[128] and ASCII via DS:000a/008a. Modifiers are DS:2872 shift, 2873 alt, 2874 ctrl.
  - The front end `kbd_get_key_nowait` 2cc5:000b returns `scan<<8 | ctrl:1 | shift:2` for F-keys/arrows/keypad and ASCII otherwise. `kbd_get_key` 007c blocks.
- **Joystick.** Port 0x201. `joy_detect` 2d3d:000a captures the centre position (auto-calibration). `joy_read_axes` 007d computes (raw−centre)*128/centre with a ±5 deadzone. Buttons are polled every 4 timer ticks into the edge counters DS:0104/0105. JTUNER.EXE is not used.
- **Mouse.** 3926:0006 resets INT 33 and installs a handler. The callback 0162 maps it to the stick: DS:d95c = x−110, DS:d95e = y−110.
- **Timer.** `timer_install` 382d:0008 sets INT 8 → 382d:0080 with PIT divisor 0x1233 (about 256 Hz).
  - The ISR increments DS:30d0 (frame ticks) and DS:e605 (u32), calls `sound_tick`, runs the shake every 8 ticks and the joystick buttons every 4, and chains to the BIOS at 18.2 Hz.
  - `frame_wait_min_ticks` 028c caps the frame rate at 5 ticks (about 51 fps) on page-flip hardware.
  - **Screen shake** (ported in game.c): `shake_x_start(n)` 01e3 / `shake_y_start(n)` 020f clear the phase DS:30c4 / 30c5 and move the end DS:30c6 / 30ca to clock + n if later (player hits, 0x80 ticks). `shake_tick` 023b (every 8 timer ticks): in the cockpit view (DS:d95b) each phase toggles (x ^ 1, y ^ 0xff) while the clock is before its end, else 0; outside the cockpit both are 0. `shake_apply` 0158 on VGA writes CRTC start = x + (y & 0x50 if DS:de43): 4 pixels left, one row up. `shake_shutdown` 01dd (= `shake_reset` 01c3) at the end of the flight and before the menu, pause, Ctrl-C prompt and map; `shake_clear` 0146 at game start and in the title.
  - The game clock DS:e67f is derived from the BIOS ticks and this counter in `game_clock_tick` 1068:ae28.

## 11. Files (3940, 2e74, 2ea2)

- **EALIB.** `ealib_init` 3940:00b0 sets up the archive list (DS:e947, 0x1c-byte entries) and the "*.ext"→archive map (DS:e941, 0xe-byte entries). The map is `*.fnt`, `*.drv`, `*.sng`, `*.msk`, `*.pic`, ... → SU25.0..6.
  - `ealib_find` 0962 tries drives from A: and prompts for disk swaps. 0a78 opens an archive and checks the "EALIB" magic.
  - Loads are 0151/016b; method 1 = LZSS 1141.
  - `archive_load_or_die` 2ea2:0820 is the game-level loader.
- **PXPK.** `pxpk_load` 3940:038f, decoded by 12b1.
- **DOS wrappers.** 2e74:0000..00b2. `load_dos_file` 2e63 tries loose files before the archive (e.g. `fm_load_file`).

## 12. Copy protection

- **Check.** `copy_protection_quiz` 2f5e:2574 is called once from `game_main`, right after the title, only if DS:00d9 is set and DS:282a (passed) is 0.
  1. Loads `strings2.bin` (DS:b8a6).
  2. Picks r = `random(0x9f)`.
  3. Shows entry 2r+2 (transliterated Russian in CYRILLIC.FNT's ASCII encoding).
  4. Reads a line and compares it with `stricmp` against entry 2r+1, the English word, copied by plain far→near strcpy 2f5e:0002 with no encoding.
  5. Three misses mean `fatal_exit(strings.bin[133])`.
- **Port.** `screen_protect` (src/screens.c), chained by the front end only with `--protect`; the word is `rng_random(0x9f)`; empty answers and Esc do not count; three misses end the program.
- **strings2.bin layout.** A leading NUL, then `english\0russian\0` pairs sorted by English ("abandon"/"QPLJOUT^" ... "zone"/"IiOA"; 175 pairs, of which only the first 159 can be asked). So the answer to a displayed word is simply the entry before it:
  `d=open('strings2.bin','rb').read().split(b'\0'); ans={d[i+1]:d[i] for i in range(1,len(d)-1,2)}`
- **Patch** (`tools/patch_protection.py IN_UNP.EXE OUT.EXE [--mode skip|any]`, which checks the original bytes):

  | mode | Ghidra | file offset (unpacked) | bytes | effect |
  |---|---|---|---|---|
  | `skip` (default) | 2f5e:2582 | **0x23ea2** | `74 06` → `90 90` | the quiz never shows; the function returns 1. Nothing else reads DS:282a |
  | `any` | 2f5e:26dc | **0x23ffc** | `75 0f` → `90 90` | the quiz shows; any non-empty answer passes first time |

## 13. Key globals (true DS offsets)

| DS | meaning |
|---|---|
| 015c | video mode index (0 CGA, 1 EGA, 4 MCGA, 5 Tandy); ba46 = configured value |
| d956 / d972 / d973 | control device / sound device / sound enable bits |
| e666 / e667 / e668 | detail / difficulty tier / campaign year |
| 00e2, 00ec | world struct, object segment |
| 011c, e462, e5fb | player object far pointer, player brain, player FM block far pointer |
| d95c / d95e | stick x/y (joystick, mouse or keyboard) |
| d970 | view mode; cd2e view ctx; cd8a.. camera pos; cd96.. camera angles; cd9c zoom |
| e67f / e67d / e67b | game clock (1/256 s), seconds, dt |
| cd88 | mission end time (0 = end now) |
| e3a3 / d974 | fate / alive state |
| e5c3 | selected mission file name |
| 0e80 | far pointer to the mission code blob |
| e201 / e203 / e1eb | weapon station / counts / defs |
| db25 / db27[4] / db29 / d995 / db63 | draw seg / page segs / MCGA back buffer / row table / row cache |
| dcf4..dcfa, d975..d97b | clip rect, view size/centre |
| 066c / 0678 / 0684 | far / EGA-VRAM / near heap |
| 30d0 / e605 | timer frame ticks / tick counter |
| 282c / 287a / 2872 | key ring / key-down table / modifiers |
| 282a | copy protection passed |

## 14. Porting priorities

1. **Platform layer.** 320x200 8-bit framebuffer = the MCGA path (mode 4 only): palette.2, the bitmap descriptor, the row-dirty present (or just a full blit), 256 Hz tick + game clock, keyboard → `kbd_get_key_nowait` codes, stick DS:d95c/d95e semantics from mouse/joystick.
2. **Assets.** EALIB/LZSS/PXPK (done in Python), DeluxeFont `.fnt`, `.msk`, `frg-mcga.bin`, `strings.bin`, `scenario.bin`, `su25.cfg` (including the pilot records).
3. **2D and front end.** `draw_text`, `gfx_fill_rect`, `blit_rect`, popups, the report/template engine (2f5e:0415, read its switch from the raw bytes), then title → roster → Pravda → mission select → briefing. Mostly deterministic, so screenshot diffs against DOSBox work well here.
4. **3D renderer.** Q14 trig tables (copy them from 3af9/3ab9), `matrix_from_angles`, the projection with 2^zoom focal length, Manhattan LOD/cull, layer + distance painter's sort, the horizon split, BSP polygon walk, Sutherland-Hodgman clip, `gfx_fill_polygon`. The model compiler can be replaced by a plain transform loop.
5. **World and mission loader.** The 199N.w/.S placement format (1068:81d2). Then run the mission overlays with a micro-interpreter for their 14-instruction subset, or hand-port them (sec. 5).
6. **Flight model** (34b6): done (`src/fm.c`, emulator-verified). Still to wire: the 32e6 collision query and the runway lists for the game loop.
7. **Weapons, damage, AI.** Sound is done (`src/sound.c`, the original drivers on an 8086 interpreter, write-stream verified) and called by the game loop; weapons and player damage are ported (sec. 6, `src/weapons.c`, `src/damage.c`); the AI is ported (sec. 7, `docs/re/ai.md`).

## 15. Open questions

- Flight model: the per-frame tick count of the real game (frame time decides whether the Su-25 can rotate at all, see sec. 6); the 32e6 collision code (port with the world grid); the damage tables of 1068:dcbf that call the FM damage hook.
- Mission overlays: the event codes the per-object AI scripts send (attr 0x89, resolved by 8074, sent by `ai_behaviour` 1068:5340). (`ai_behaviour`'s first pass at object creation draws no random numbers: docs/re/ai.md.)
- Sound: Tandy/CMS driver emulation. (sfx 0x0e only plays in the uncalled broken-glass routines 1068:1cf6/1d16/c688.)
- Polygon types 1..4 in `draw_bsp` (handlers 1ec0:a365..a5a7), the internals of `gfx_fill_polygon`, and the argument order of `gfx_line` 1d40 and the horizon 7cf6.
- The exact *.msk mask blit path (probably `blit_rect` with mask bitmaps) and the MCGA present routine details.
- Globals DS:e3c4/e3c5/e7fd/010e/010f; Ctrl-R; the DS:00dd=0 path in `game_main`.
- 260 functions are still `FUN_*`, mostly in 1068 (gauges 19f0..2064, cfe7, d16f) and 34b6.
