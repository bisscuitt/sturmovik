#!/usr/bin/env bash
# Source me: a private, headless and silent Wine for testing the Windows build.
#
#   . tools/wine-env.sh [start]    # sets WINEPREFIX, DISPLAY, ...; starts Xvfb; creates the prefix
#   tools/wine-env.sh stop         # (executed, not sourced) stops wineserver and that Xvfb
#
# Nothing reaches the real desktop or the speakers: a private Xvfb display (WINE_XVFB_DISPLAY,
# default :91), WAYLAND_DISPLAY unset, the prefix's audio driver set to none and
# SDL_AUDIODRIVER=dummy, Mono/Gecko installers disabled. The prefix lives in build/wine
# (WINEPREFIX to override).
_wroot="$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")/.." && pwd)"
export WINEPREFIX="${WINEPREFIX:-$_wroot/build/wine}"
export WINEARCH=win64
export WINEDEBUG="${WINEDEBUG:--all}"
export WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
export SDL_AUDIO_DRIVER=dummy SDL_AUDIODRIVER=dummy # (SDL3's name, SDL2's name)
export DISPLAY="${WINE_XVFB_DISPLAY:-:91}"
unset WAYLAND_DISPLAY
_wnum="${DISPLAY#:}"
_wpidf="$WINEPREFIX.xvfb.pid"

if [ "${1:-}" = stop ]; then
    wineserver -k 2>/dev/null
    if [ -f "$_wpidf" ]; then kill "$(cat "$_wpidf")" 2>/dev/null; rm -f "$_wpidf"; fi
    return 0 2>/dev/null || exit 0
fi

if [ ! -e "/tmp/.X11-unix/X$_wnum" ]; then
    Xvfb "$DISPLAY" -screen 0 1024x768x24 -nolisten tcp >/dev/null 2>&1 &
    echo $! >"$_wpidf"
    for _ in $(seq 50); do [ -e "/tmp/.X11-unix/X$_wnum" ] && break; sleep 0.1; done
fi
if [ ! -f "$WINEPREFIX/system.reg" ]; then
    mkdir -p "$WINEPREFIX"
    wineboot -i >/dev/null 2>&1
    wine reg add 'HKCU\Software\Wine\Drivers' /v Audio /t REG_SZ /d '' /f >/dev/null 2>&1
    wineserver -w
fi
unset _wroot _wnum _wpidf
