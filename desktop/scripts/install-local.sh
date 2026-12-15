#!/bin/sh
# Installs DeskCode Desktop for the current user, from this source tree:
#
#   PREFIX/share/deskcode-desktop/      Electron runtime, the app and its own
#                                       desk engine (resources/bin/desk)
#   PREFIX/bin/deskcode-desktop         launcher
#   PREFIX/share/applications/org.milorgs.deskcode-desktop.desktop
#   PREFIX/share/icons/hicolor/*/apps/org.milorgs.deskcode-desktop.{svg,png}
#
# PREFIX defaults to ~/.local. The app needs no separately installed desk:
# it builds the engine (make build/desk) and ships it, so the command-line
# version can be installed, upgraded or removed on its own. Needs `npm
# install` in desktop/ first; the only download is Electron's runtime
# (about 110 MB from GitHub), once, if nothing has used it yet.
#
#   scripts/install-local.sh [--prefix DIR] [--engine DESK] [--uninstall]
#
# --engine ships the given desk binary instead of building one.
set -eu

ID=org.milorgs.deskcode-desktop
PREFIX="${HOME}/.local"
ENGINE=""
UNINSTALL=0
while [ $# -gt 0 ]; do
  case "$1" in
    --prefix) PREFIX="$2"; shift 2 ;;
    --prefix=*) PREFIX="${1#--prefix=}"; shift ;;
    --engine) ENGINE="$2"; shift 2 ;;
    --engine=*) ENGINE="${1#--engine=}"; shift ;;
    --uninstall) UNINSTALL=1; shift ;;
    -h|--help) sed -n '2,18p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "Unknown option: $1" >&2; exit 2 ;;
  esac
done

case "$PREFIX" in
  /*) ;;
  *) echo "--prefix must be an absolute path" >&2; exit 2 ;;
esac

APP_DIR="$PREFIX/share/deskcode-desktop"
BIN="$PREFIX/bin/deskcode-desktop"
DESKTOP_FILE="$PREFIX/share/applications/$ID.desktop"
ICONS="$PREFIX/share/icons/hicolor"
# 16-32 px come from resources/icon-small.svg, drawn to stay sharp that small.
SIZES="16 22 24 32 48 64 128 256 512"

refresh_menus() {
  if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database -q "$PREFIX/share/applications" 2>/dev/null || true
  fi
  if command -v gtk-update-icon-cache >/dev/null 2>&1 && [ -f "$ICONS/index.theme" ]; then
    gtk-update-icon-cache -q -t "$ICONS" 2>/dev/null || true
  fi
  # KDE: rebuild the menu cache and have running programs (panel, launcher)
  # reload icons, so a new icon shows without logging in again.
  if command -v kbuildsycoca6 >/dev/null 2>&1; then
    kbuildsycoca6 >/dev/null 2>&1 || true
  fi
  if [ -n "${DBUS_SESSION_BUS_ADDRESS:-}" ] && command -v dbus-send >/dev/null 2>&1; then
    dbus-send --session --type=signal /KIconLoader org.kde.KIconLoader.iconChanged int32:0 2>/dev/null || true
  fi
}

if [ "$UNINSTALL" = 1 ]; then
  rm -rf "$APP_DIR"
  rm -f "$BIN" "$DESKTOP_FILE" "$ICONS/scalable/apps/$ID.svg"
  for size in $SIZES; do rm -f "$ICONS/${size}x${size}/apps/$ID.png"; done
  refresh_menus
  echo "Removed DeskCode Desktop from $PREFIX (settings in ~/.config/DeskCode Desktop are kept)."
  exit 0
fi

HERE="$(cd "$(dirname "$0")/.." && pwd)"
cd "$HERE"
ELECTRON_DIST="$HERE/node_modules/electron/dist"
if [ ! -f "$HERE/node_modules/electron/install.js" ]; then
  echo "Dependencies are missing: run npm install in $HERE first." >&2
  exit 1
fi
if [ ! -x "$ELECTRON_DIST/electron" ]; then
  # The electron package fetches its runtime on first use.
  echo "Downloading the Electron runtime (about 110 MB)…"
  node node_modules/electron/install.js
fi

echo "Building…"
npm run --silent build >/dev/null
if ! node scripts/build-pty.mjs; then
  echo "Warning: node-pty is not available; the terminal drawer will explain how to build it." >&2
fi

# The engine the app ships with.
if [ -z "$ENGINE" ]; then
  REPO="$(cd "$HERE/.." && pwd)"
  echo "Building the desk engine…"
  if ! make -C "$REPO" -j"$(nproc 2>/dev/null || echo 4)" build/desk >/dev/null; then
    echo "Building desk failed: install the C++ build dependencies listed in README.md, or pass --engine with a desk binary." >&2
    exit 1
  fi
  ENGINE="$REPO/build/desk"
fi
if ! ENGINE_VERSION="$("$ENGINE" --version 2>/dev/null)"; then
  echo "$ENGINE does not run." >&2
  exit 1
fi

VERSION="$(node -p "require('./package.json').version")"
STAGE="$APP_DIR.new"
rm -rf "$STAGE"
mkdir -p "$STAGE"
cp -a "$ELECTRON_DIST/." "$STAGE/"
mv "$STAGE/electron" "$STAGE/deskcode-desktop"
rm -f "$STAGE/resources/default_app.asar"

# Its own desk, without debug symbols.
mkdir -p "$STAGE/resources/bin"
if command -v strip >/dev/null 2>&1; then
  strip -o "$STAGE/resources/bin/desk" "$ENGINE"
else
  cp "$ENGINE" "$STAGE/resources/bin/desk"
fi
chmod 755 "$STAGE/resources/bin/desk"

# The app: its build, icon and the one native module it loads at run time.
APP="$STAGE/resources/app"
mkdir -p "$APP/resources"
node -e '
const pkg = require("./package.json");
const keep = ["name", "productName", "version", "description", "license", "author", "homepage", "main", "desktopName"];
const out = {};
for (const key of keep) if (pkg[key] !== undefined) out[key] = pkg[key];
process.stdout.write(JSON.stringify(out, null, 2) + "\n");
' > "$APP/package.json"
cp -a out "$APP/out"
cp resources/icon.png resources/icon.svg resources/tray.png "$APP/resources/"
PTY="$HERE/node_modules/node-pty"
if [ -f "$PTY/build/Release/pty.node" ]; then
  DEST="$APP/node_modules/node-pty"
  mkdir -p "$DEST/lib" "$DEST/build/Release"
  cp "$PTY/package.json" "$PTY/LICENSE" "$DEST/"
  (cd "$PTY/lib" && find . -name '*.js' ! -name '*.test.js' -exec cp --parents {} "$DEST/lib/" \;)
  cp "$PTY/build/Release/pty.node" "$DEST/build/Release/"
fi

# Swap the new copy in; a running instance keeps its open files.
if [ -d "$APP_DIR" ]; then
  rm -rf "$APP_DIR.old"
  mv "$APP_DIR" "$APP_DIR.old"
fi
mv "$STAGE" "$APP_DIR"
rm -rf "$APP_DIR.old"

mkdir -p "$PREFIX/bin"
cat > "$BIN" <<LAUNCHER
#!/bin/sh
exec "$APP_DIR/deskcode-desktop" "\$@"
LAUNCHER
chmod 755 "$BIN"

mkdir -p "$ICONS/scalable/apps"
cp resources/icon.svg "$ICONS/scalable/apps/$ID.svg"
for size in $SIZES; do
  mkdir -p "$ICONS/${size}x${size}/apps"
  source=resources/icon.svg
  if [ "$size" -le 32 ]; then source=resources/icon-small.svg; fi
  if command -v rsvg-convert >/dev/null 2>&1; then
    rsvg-convert -w "$size" -h "$size" "$source" -o "$ICONS/${size}x${size}/apps/$ID.png"
  elif [ "$size" = 512 ]; then
    cp resources/icon.png "$ICONS/${size}x${size}/apps/$ID.png"
  fi
done

mkdir -p "$(dirname "$DESKTOP_FILE")"
sed "s|@EXEC@|$BIN|" "resources/$ID.desktop" > "$DESKTOP_FILE"
refresh_menus

echo "Installed DeskCode Desktop $VERSION:"
echo "  app      $APP_DIR"
echo "  engine   $APP_DIR/resources/bin/desk ($ENGINE_VERSION)"
echo "  launcher $BIN"
echo "  menu     $DESKTOP_FILE"
if [ "$ENGINE_VERSION" != "$VERSION" ]; then
  echo "Note: the engine is desk $ENGINE_VERSION while the app is $VERSION." >&2
fi
