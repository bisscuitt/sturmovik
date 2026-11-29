#!/usr/bin/env bash
# Unpack Debian/Ubuntu's i686 GCC mingw-w64 (msvcrt, x87 runtime) for the classic Windows build
# without root: apt-get download + dpkg -x into build/toolchain/mingw-w64-i686-gcc (or $1).
# Then:  cmake ... -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-i686-classic.cmake \
#                  -DMINGW_ROOT=build/toolchain/mingw-w64-i686-gcc/usr -DSTURMOVIK_BACKEND=win32
# (With root, "apt install gcc-mingw-w64-i686-win32" does the same; MINGW_ROOT is then not needed.)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEST="${1:-$ROOT/build/toolchain/mingw-w64-i686-gcc}"
PKGS=(gcc-mingw-w64-i686-win32 gcc-mingw-w64-i686-win32-runtime gcc-mingw-w64-base binutils-mingw-w64-i686
      mingw-w64-i686-dev mingw-w64-common)
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
(cd "$tmp" && apt-get download "${PKGS[@]}")
mkdir -p "$DEST"
for f in "$tmp"/*.deb; do dpkg -x "$f" "$DEST"; done
"$DEST/usr/bin/i686-w64-mingw32-gcc-win32" --version | head -1
echo "MINGW_ROOT=$DEST/usr"
