#!/bin/bash
# Build the ASUSCraft AppImage into dist/.
#
# The AppImage is the app, its data, desktop entry and icons in one file,
# with the official type-2 runtime. It does NOT bundle GTK4 / libadwaita:
# those are system libraries on every supported distribution and are listed
# as runtime requirements in the README. This is stated rather than hidden.
#
# Requires: g++, make, mksquashfs (squashfs-tools), curl (only when the
# runtime is not cached yet).
#
# Environment:
#   APPIMAGE_RUNTIME  path to an existing runtime-x86_64 file
#   MKSQUASHFS        path to mksquashfs (default: from PATH)
set -euo pipefail
cd "$(dirname "$0")/.."

APP_ID=io.github.asuscontrolcenter.AsusControlCenter
ARCH=$(uname -m)
VERSION=$(sed -n 's/^VERSION[[:space:]]*?=[[:space:]]*//p' Makefile | head -1)
[ -n "$VERSION" ] || { echo "no VERSION in the Makefile" >&2; exit 1; }

MKSQUASHFS=${MKSQUASHFS:-mksquashfs}
command -v "$MKSQUASHFS" >/dev/null || {
  echo "mksquashfs is missing (install squashfs-tools)" >&2; exit 1; }

RUNTIME=${APPIMAGE_RUNTIME:-}
if [ -z "$RUNTIME" ]; then
  mkdir -p .cache
  RUNTIME=.cache/runtime-$ARCH
  if [ ! -f "$RUNTIME" ]; then
    echo "downloading the AppImage type-2 runtime for $ARCH ..."
    curl -fsSL --max-time 120 -o "$RUNTIME" \
      "https://github.com/AppImage/type2-runtime/releases/download/continuous/runtime-$ARCH"
  fi
fi
[ -f "$RUNTIME" ] || { echo "runtime not found: $RUNTIME" >&2; exit 1; }

echo "building ASUSCraft $VERSION ($ARCH)"
make

APPDIR=dist/AppDir
rm -rf "$APPDIR"
make install DESTDIR="$APPDIR" >/dev/null

# the desktop entry at the AppDir root names the executable inside
# the bundle, not the installed /usr/bin path
DESKTOP="$APPDIR/usr/share/applications/$APP_ID.desktop"
sed 's|^Exec=.*|Exec=asus-control-center|' "$DESKTOP" \
  > "$APPDIR/$APP_ID.desktop"
ICON="$APPDIR/usr/share/icons/hicolor/256x256/apps/$APP_ID.png"
[ -f "$ICON" ] || { echo "the 256x256 icon is missing" >&2; exit 1; }
cp "$ICON" "$APPDIR/$APP_ID.png"
ln -sf "$APP_ID.png" "$APPDIR/.DirIcon"

cat > "$APPDIR/AppRun" <<'EOF'
#!/bin/sh
HERE="$(dirname "$(readlink -f "$0")")"
exec "$HERE/usr/bin/asus-control-center" "$@"
EOF
chmod 0755 "$APPDIR/AppRun"

mkdir -p dist
rm -f dist/ASUSCraft.squashfs
"$MKSQUASHFS" "$APPDIR" dist/ASUSCraft.squashfs \
  -root-owned -noappend -comp zstd -quiet

OUT="dist/ASUSCraft-$VERSION-$ARCH.AppImage"
cat "$RUNTIME" dist/ASUSCraft.squashfs > "$OUT"
chmod 0755 "$OUT"
rm -f dist/ASUSCraft.squashfs
rm -rf "$APPDIR"
ls -l "$OUT"
