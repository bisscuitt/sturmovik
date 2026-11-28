# `*.SNG` music and the `*DRIVE.DRV` sound drivers

The game has one tune, the intro/title music (`maybe_title_sequence` 2f5e:2c44). It comes in a version per device: `IBMRUSSI.SNG` (PC speaker), `ADLRUSSI.SNG` (AdLib) and `CMSRUSSI.SNG` (Tandy and CMS both use it).
The song is a byte stream that the driver's 256 Hz tick reads directly: a cut-down MIDI with one data byte at most, no velocity and no running status.
The reimplementation runs the original driver code unchanged (`src/x86.c`, `src/sound.c`), so these notes are documentation. Nothing in the port parses the song itself.

Offsets in the driver are relative to the code base, which is file offset 0x10. The driver sets DS = CS.

## Driver file

| off | size | |
|---|---|---|
| 0 | u16 | file size |
| 2 | u16 | header length (0x10); entry = load seg + ((hdrlen+15)>>4) : 0000 |
| 0x10 | | code. The entry is a far cdecl function `fn(int fn, int a, int b, int c)` that returns with RETF. `fn < 0x20` dispatches through the near table at code 0x25 |

| fn | ADLDRIVE | IBMDRIVE | meaning |
|---|---|---|---|
| 0x00 | 00ab | 017c | play sfx `a` (0..0x19) with optional args `b`, `c` |
| 0x02 | 014b | 01da | stop sfx `a` |
| 0x04 | 0271 | 0158 | update sfx `a` args (`b`, `c`); only the engine ids 0x13/0x14 have an updater |
| 0x06 | 02d5 | 0287 | **tick**: called at 256 Hz from the game's INT 8 handler (`sound_tick` 3402:02e2) |
| 0x08 | 01f7 | 0207 | all off: stop the song and all sfx, silence |
| 0x0a | 022b | 0242 | mute (silence; ticks keep running) |
| 0x0c | 0267 | 024c | unmute |
| 0x0e / 0x10 | 004b / 0088 | 00f2 / 012f | hook / unhook INT 8 with the driver's own 13-per-BIOS-tick timer (not used by the game) |
| 0x12 | 0893 | 0045 | init (AdLib: reset all OPL registers, WSE on, reg 0xBD = 0xE0) |
| 0x14 | 0047 | 00d2 | AdLib: nothing; PC: returns the tick counter |
| 0x16 | 14ca | 00d6 | play song at far pointer (`a` = offset, `b` = segment) |
| 0x18 | 01f7 | 0207 | stop song (same code as 0x08) |
| 0x1a | 12d4 | 0049 | feed one MIDI-ish event (unused) |
| 0x1c | 0a58 | 03bd | which sfx is playing in slot `a` |
| 0x1e | 0a91 | 0045 | AdLib: sub-fn 0 sets the register-write busy-wait (`b` loops after the index, 5*`b` after the data); the game passes 6..20 from `cpu_benchmark` |

AdLib: every register write goes through 086a: `out 388h, reg`, busy-wait, `out 389h, val`, busy-wait. Nothing is written while muted (DS:b19) or while a voice is being stolen (DS:b61). The driver never reads the OPL status port.
PC speaker: each tick ends by writing the current divisor to PIT channel 2 (port 0x42, low then high) and setting bits 0-1 of port 0x61 (both 1 = tone on, 0 = silent). That gives one square-wave pitch per 1/256 s.

**Song and sfx do not run together.** In ADLDRIVE's tick, the song branch returns before the sfx code. While a song plays, sfx calls are only queued into their slots. The game only plays music on the title screen, so this never shows.

## Song stream (ADLRUSSI.SNG)

The driver keeps a song pointer (DS:ecb), the start (DS:ecd), the segment (DS:ecf) and a delay counter (DS:ec9). `fn 0x16` sets the counter to 1. Each tick decrements it. When it reaches 0, the driver reads bytes until it hits a delay:

| byte | data | meaning |
|---|---|---|
| `Fx yy` | 1 | delay `(x<<8 \| yy)` ticks (1/256 s); ends this tick's events. A zero delay would stop the song, and the song never has one |
| `Ex` | 0 | jump back to the song start (loop) |
| `8c kk` | 1 (c < 11) | note off: free the voice that plays key `kk` with channel `c`'s program |
| `9c kk` | 1 (c < 11) | note on, key `kk` (MIDI numbering, ≥ 0x1f) |
| `8c` / `9c` | 0 (c ≥ 11) | rhythm-mode percussion off/on: c = 11 bass drum, 12 snare, 13 tom, 14 cymbal, 15 hi-hat (OPL voices 6..10) |
| `Bc vv` | 1 | channel volume: attenuation = (0x7f − vv) >> 1, which goes into the operator TL |
| `Cc pp` | 1 | program change: instrument `pp` of the driver's table |
| `Ac`, `Dc` | 0 | ignored |
| `00..7F` | | ignored (skipped one byte at a time) |

Melodic notes go to the 6 voices 0..5 dynamically. A free voice that last played the same instrument is reused as it is (only volume and key-on are written). Otherwise the lowest free voice gets the instrument loaded. A note with no free voice is dropped.
The frequency is `fnum = table[(key−31) % 12]` (code 0f08: 200 21e 23f 261 285 2ab 2d4 300 32e 35e 390 3c7) with block = (key−31)/12.
Percussion uses fixed pitches: block 2, fnum 0x203 (0x157 for the tom). The note is triggered through the 0xBD bits (DS:b5a: 10 08 04 02 01).

Instruments are 12 bytes at code 0f20 + 12·pp. Bytes 0-4 are the modulator's 0x20/0x40/0x60/0x80/0xE0 registers, bytes 5-9 the carrier's, byte 10 is 0xC0 (feedback/connection), and byte 11 is ORed into 0xBD (AM/VIB depth).
The driver writes volume changes back into this table, keeping the KSL bits: carrier TL, plus modulator TL when byte 10 bit 0 (additive) is set.

ADLRUSSI.SNG: 6845 bytes, 1188 notes on 9 melodic channels and 750 percussion hits. Programs per channel: 1→50, 2→21, 3→62/63, 4→69, 5→46, 6→6, 7→32, 11..15 percussion. The song ends with `E0` after 21613 ticks = 84.4 s, then loops.

## IBMDRIVE variant (IBMRUSSI.SNG)

The framing is the same: `Fx yy` delay (DS:752, which also serves as the "song on" flag), `Ex` loop, pointer DS:754 / start DS:756 / seg DS:758. Events are decoded differently:

| byte | data | meaning |
|---|---|---|
| `< 0x90` (any byte, so also `8c` and stray data) | 0 | note off: stop the sfx slot of channel `c`'s program |
| `90..BF` | 1 | note on, key `kk`: start sfx 0x1a + program (table at 0b84) with PIT divisor `table[kk−0x18]` (code 078a) |
| `C0..DF` | 1 | program change |

Each "instrument" is a speaker sfx envelope, so the speaker plays one note at a time, the last one written wins. IBMRUSSI.SNG lasts 19968 ticks = 78.0 s.

## Sound effects

ADLDRIVE has a 26-entry table at code 152f of `{u16 data, u16 slot*2, u16 *arg_a, u16 *arg_b}`. There are 4 slots (DS:b05[4], the active sfx data; DS:b0d[4], its id).
Starting an sfx silences the voices of the slot's previous sfx that the new one does not use. Per-id start hooks at 15ff: id 0x10 runs a small script (code 1791, `{tick, fn, a, b, c}` records that call the driver, e.g. sfx 0x11 then 0x12). Ids 0x13/0x14 are the engine.
Ids 0x13/0x14 take `(pitch 0..300, volume 0..200)` and turn them into the modulator/carrier frequency and level of the engine patch (169c). Fn 4 re-applies them every frame.
An sfx data block starts with a voice mask (bits per OPL voice, table DS:b42), state words, a repeat count (+0x1c, the `arg_a` of ids 7 and 11) and next/alternate links (+0x0c/+0x0e, for loops and chains). It then has 0x36-byte voice records: frequency and level with linear slides (+0x30..+0x3e), a vibrato table pointer/depth (+0x2c/+0x2e) driven by a shared 512-entry sine table (DS:ba9), a note length (+0x40), and the instrument (+0x48, same 12-byte layout as above).
The PC driver uses the same scheme with 36 ids (0x1a.. are the song's instruments), records at 0ab4 and slots DS:415[4]. A record is pitch base/slide/vibrato on a PIT divisor, and the highest active slot sets the tone.

For what each id is used for, see `docs/re/subsystems.md` section 9 and `src/sound.h`.
