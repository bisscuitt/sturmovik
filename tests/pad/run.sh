#!/usr/bin/env bash
# Gamepad input test with an SDL virtual pad (no hardware, no window: SDL dummy video driver),
# including the remappable controls (tests/pad/padtest.c); then the absolute throttle in the game
# (tests/pad/lever.sh, needs the game data).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
cc -std=c17 -Wall -Wextra -Wno-unused-parameter -I"$ROOT/src" "$ROOT/tests/pad/padtest.c" "$ROOT/src/platform_sdl.c" "$ROOT/src/platform_os.c" \
   "$ROOT/src/controls.c" "$ROOT/src/settings.c" $(pkg-config --cflags --libs sdl3) -lm -o "$OUT/padtest"
SU25_PAD="virtual test pad" SDL_VIDEO_DRIVER=dummy SDL_AUDIO_DRIVER=dummy "$OUT/padtest"
"$ROOT/tests/pad/lever.sh"
