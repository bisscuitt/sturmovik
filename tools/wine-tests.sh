#!/usr/bin/env bash
# The test suites against the Windows build under Wine (headless, silent: tools/wine-env.sh).
#
#   tools/wine-tests.sh [run_all.sh options, e.g. --quick or --only frontend,save]
#
# 1. tests/run_all.sh --no-build with BIN=tools/wine-sturmovik.sh (WIN_EXE, default
#    build/win64/sturmovik.exe). Suites that drive the game binary run the .exe; the emulator
#    suites' C harnesses (fm, collide, weapons, ai) and the hud/pad helpers stay native.
# 2. the gamepad test tests/pad/padtest.c cross-compiled to a .exe (SDL virtual pad), when the
#    toolchain (MINGW_ROOT, default build/toolchain/llvm-mingw-*) and the static Windows SDL3
#    (WIN_SDL3, default build/sdl3-win64) are there.
# Logs: build/test-logs-wine. Wine and its Xvfb are stopped at the end.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
. tools/wine-env.sh start
trap 'tools/wine-env.sh stop' EXIT
export TEST_LOGS="${TEST_LOGS:-$ROOT/build/test-logs-wine}"
mkdir -p "$TEST_LOGS"

BIN="$ROOT/tools/wine-sturmovik.sh" tests/run_all.sh --no-build "$@"
rc=$?

MINGW_ROOT="${MINGW_ROOT:-$(ls -d "$ROOT"/build/toolchain/llvm-mingw-* 2>/dev/null | head -1)}"
WIN_SDL3="${WIN_SDL3:-$ROOT/build/sdl3-win64}"
if [ -x "$MINGW_ROOT/bin/x86_64-w64-mingw32-clang" ] && [ -f "$WIN_SDL3/lib/libSDL3.a" ]; then
    echo "== padtest.exe (SDL virtual pad under Wine)"
    out="$ROOT/build/padtest-win"
    mkdir -p "$out"
    sdl=$(PKG_CONFIG_LIBDIR="$WIN_SDL3/lib/pkgconfig" pkg-config --define-variable=prefix="$WIN_SDL3" --cflags --libs --static sdl3)
    # shellcheck disable=SC2086
    if "$MINGW_ROOT/bin/x86_64-w64-mingw32-clang" -std=c17 -O1 -Wall -Wextra -Wno-unused-parameter -Isrc \
        tests/pad/padtest.c src/platform_sdl.c src/platform_os.c src/controls.c src/settings.c $sdl -static \
        -o "$out/padtest.exe" >"$TEST_LOGS/padtest-build.log" 2>&1 &&
       SU25_PAD="virtual test pad" SDL_VIDEO_DRIVER=dummy timeout 300 wine "$out/padtest.exe" >"$TEST_LOGS/padtest.log" 2>&1 &&
       grep -q 'pad test: all passed' "$TEST_LOGS/padtest.log"; then
        echo "padtest.exe     PASS ($(grep -c '^ok' "$TEST_LOGS/padtest.log") checks)"
    else
        echo "padtest.exe     FAIL (see $TEST_LOGS/padtest.log)"
        rc=1
    fi
else
    echo "padtest.exe     SKIP (no MINGW_ROOT toolchain or $WIN_SDL3)"
fi
exit $rc
