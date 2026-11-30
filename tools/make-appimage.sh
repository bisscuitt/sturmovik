#!/usr/bin/env bash
# Packs the Linux release folder (the one the .tar.gz holds) as an AppImage:
#   tools/make-appimage.sh dist/sturmovik-v1.2.3-linux-x86_64 dist/sturmovik-v1.2.3-linux-x86_64.AppImage
# The AppImage holds the same files plus AppRun, the .desktop entry and the icon
# (packaging/linux/), so it runs the same mounted or unpacked (RecompLauncher unpacks it).
# appimagetool and the AppImage runtime are pinned and checked against their SHA-256; they are
# downloaded once into TOOLS_DIR (default build/toolchain/appimage).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
[ $# -eq 2 ] || { sed -n '2,7p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
SRC="$1" OUT="$2"
TOOLS="${TOOLS_DIR:-$ROOT/build/toolchain/appimage}"
TOOL_VER=1.9.1 TOOL_SHA=ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0
RT_VER=20251108 RT_SHA=2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d

fetch() { # url file sha256
    if [ ! -f "$2" ] || ! echo "$3  $2" | sha256sum -c --quiet - 2>/dev/null; then
        curl -fsSL "$1" -o "$2.part"
        echo "$3  $2.part" | sha256sum -c --quiet -
        mv "$2.part" "$2"
    fi
}
mkdir -p "$TOOLS"
fetch "https://github.com/AppImage/appimagetool/releases/download/$TOOL_VER/appimagetool-x86_64.AppImage" \
    "$TOOLS/appimagetool-$TOOL_VER-x86_64.AppImage" "$TOOL_SHA"
fetch "https://github.com/AppImage/type2-runtime/releases/download/$RT_VER/runtime-x86_64" \
    "$TOOLS/runtime-$RT_VER-x86_64" "$RT_SHA"
chmod +x "$TOOLS/appimagetool-$TOOL_VER-x86_64.AppImage"

APPDIR="$(mktemp -d)/AppDir"
trap 'rm -rf "$(dirname "$APPDIR")"' EXIT
mkdir -p "$APPDIR"
cp -a "$SRC"/. "$APPDIR"/
rm -rf "$APPDIR/su25" # read-only inside an AppImage: game files go next to it, or --data
install -m 755 "$ROOT/packaging/linux/AppRun" "$APPDIR/AppRun"
install -m 644 "$ROOT/packaging/linux/sturmovik.desktop" "$APPDIR/sturmovik.desktop"
install -m 644 "$ROOT/packaging/linux/sturmovik.png" "$APPDIR/sturmovik.png"
ln -sf sturmovik.png "$APPDIR/.DirIcon"

# no FUSE needed to run appimagetool itself (CI runners, containers)
ARCH=x86_64 APPIMAGE_EXTRACT_AND_RUN=1 "$TOOLS/appimagetool-$TOOL_VER-x86_64.AppImage" \
    --no-appstream --runtime-file "$TOOLS/runtime-$RT_VER-x86_64" "$APPDIR" "$OUT" >/dev/null
echo "$OUT"
