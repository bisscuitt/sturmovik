#!/usr/bin/env bash
# Run the Windows build under Wine like the native binary, for the test suites:
#   BIN=tools/wine-sturmovik.sh tests/run_all.sh --no-build --only frontend,...
# WIN_EXE: the .exe (default build/win64/sturmovik.exe). The environment comes from
# tools/wine-env.sh (private prefix, private Xvfb, no audio), sourced here if not done yet.
# Unix paths in the arguments work as they are: Wine maps / to drive Z: and the working
# directory is on Z:, so "/home/..." and relative paths name the same files.
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
EXE="${WIN_EXE:-$ROOT/build/win64/sturmovik.exe}"
[ -n "${WINEPREFIX:-}" ] && [ "${DISPLAY:-}" = "${WINE_XVFB_DISPLAY:-:91}" ] || . "$ROOT/tools/wine-env.sh" start
exec wine "$EXE" "$@"
