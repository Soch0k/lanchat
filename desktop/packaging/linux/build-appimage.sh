#!/usr/bin/env bash
#
# Build the modern LanChat desktop client as a Linux x86_64 AppImage.
#
# Recipe:
#   qmake6 (Qt 6.8+) -> make -> linuxdeploy + linuxdeploy-plugin-qt
#   -> bundle libqrencode (if linked) and a CA bundle -> appimagetool.
#
# All paths are derived from this script or explicit options. There are no
# developer-specific absolute paths. The build host must have Qt 6.8+,
# libqrencode, linuxdeploy, linuxdeploy-plugin-qt and appimagetool (or a
# linuxdeploy version that can package AppImages itself).

set -euo pipefail
umask 022

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
DESKTOP_DIR="$(cd -- "$SCRIPT_DIR/../.." && pwd)"

VERSION=""
BUILD_ROOT="${BUILD_ROOT:-$DESKTOP_DIR/build-appimage}"
OUTPUT_DIR="${OUTPUT_DIR:-$DESKTOP_DIR/dist}"
BINARY="${BINARY:-$DESKTOP_DIR/build/lanchat}"
QMAKE_BIN="${QMAKE:-}"
QT_PREFIX="${QT_PREFIX:-}"
CA_BUNDLE="${CA_BUNDLE:-}"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 2)}"
SKIP_BUILD=0
CLEAN=0
REQUIRE_QRENCODE=1
REQUIRE_CA=1

log() { printf '[build-appimage] %s\n' "$*"; }
warn() { printf '[build-appimage] WARNING: %s\n' "$*" >&2; }
die() { printf '[build-appimage] ERROR: %s\n' "$*" >&2; exit 1; }

usage() {
  cat <<'EOF'
Usage: ./build-appimage.sh [options]

Build LanChat-<version>-x86_64.AppImage from the modern desktop client.

Options:
  --version VERSION        override version from lanchat.pro
  --build-root DIR         AppDir/work directory (default: desktop/build-appimage)
  --output-dir DIR         final .AppImage directory (default: desktop/dist)
  --binary FILE            use an existing binary; implies --skip-build
  --skip-build             do not run qmake6/make
  --qt-prefix DIR          Qt installation prefix (qmake6 lives in DIR/bin)
  --qmake FILE             qmake6 executable (or QMAKE=...)
  --ca-bundle FILE         CA bundle to embed (or CA_BUNDLE=...)
  --allow-no-qrencode      allow a build without libqrencode (QR shown as text)
  --allow-no-ca            allow a build without an embedded CA bundle
  --clean                  remove the AppDir before building
  --jobs N                 parallel make jobs (default: nproc)
  -h, --help               show this help

Environment:
  BUILD_ROOT, OUTPUT_DIR, BINARY, QMAKE, QT_PREFIX, CA_BUNDLE, JOBS

Exact example (Debian 11/12 build container):
  sudo apt install build-essential qt6-base-dev qt6-base-dev-tools \
    qt6-websockets-dev qt6-svg-dev libqrencode-dev libgl1-mesa-dev \
    libxkbcommon-dev libssl-dev
  # install linuxdeploy + linuxdeploy-plugin-qt + appimagetool in PATH
  ./packaging/linux/build-appimage.sh --version 0.2.0

Notes:
  * Qt is bundled dynamically (LGPLv3): do not static-link Qt; keep the
    ability to replace Qt libraries and ship license notices.
  * libqrencode is LGPL-2.1; it is bundled dynamically when linked.
  * The embedded CA bundle is the public system trust store, not the LanChat
    server CA. The server CA is imported/pinned by the application at pairing.
  * The AppImage is built on Debian 11/12 (glibc >= 2.31) and tested on the
    target distributions; a newer build host may produce a non-portable image.
EOF
}

need_value() {
  [[ $# -ge 2 && -n $2 ]] || die "option $1 requires a value"
}

while (($#)); do
  case "$1" in
    --version)           need_value "$@"; VERSION="$2"; shift 2 ;;
    --build-root)        need_value "$@"; BUILD_ROOT="$2"; shift 2 ;;
    --output-dir)        need_value "$@"; OUTPUT_DIR="$2"; shift 2 ;;
    --binary)            need_value "$@"; BINARY="$2"; SKIP_BUILD=1; shift 2 ;;
    --skip-build)        SKIP_BUILD=1; shift ;;
    --qt-prefix)         need_value "$@"; QT_PREFIX="$2"; shift 2 ;;
    --qmake)             need_value "$@"; QMAKE_BIN="$2"; shift 2 ;;
    --ca-bundle)         need_value "$@"; CA_BUNDLE="$2"; shift 2 ;;
    --allow-no-qrencode) REQUIRE_QRENCODE=0; shift ;;
    --allow-no-ca)       REQUIRE_CA=0; shift ;;
    --clean)             CLEAN=1; shift ;;
    --jobs)              need_value "$@"; JOBS="$2"; shift 2 ;;
    -h|--help)           usage; exit 0 ;;
    *)                   die "unknown option: $1 (use --help)" ;;
  esac
done

[[ "$JOBS" =~ ^[1-9][0-9]*$ ]] || die "--jobs must be a positive integer"
[[ -d "$DESKTOP_DIR" ]] || die "desktop directory not found: $DESKTOP_DIR"

if [[ -z "$VERSION" ]]; then
  VERSION="$(sed -n 's/^[[:space:]]*VERSION[[:space:]]*=[[:space:]]*//p' "$DESKTOP_DIR/lanchat.pro" | head -n 1 | tr -d '\r')"
fi
[[ -n "$VERSION" ]] || die "cannot read VERSION from $DESKTOP_DIR/lanchat.pro; pass --version"
[[ "$VERSION" =~ ^[0-9A-Za-z._-]+$ ]] || die "unsafe version string: $VERSION"

if [[ -n "$QT_PREFIX" ]]; then
  if [[ -x "$QT_PREFIX/bin/qmake6" ]]; then
    QMAKE_BIN="$QT_PREFIX/bin/qmake6"
  elif [[ -x "$QT_PREFIX/bin/qmake" ]]; then
    QMAKE_BIN="$QT_PREFIX/bin/qmake"
  else
    die "qmake6/qmake not found under --qt-prefix: $QT_PREFIX/bin"
  fi
fi
if [[ -z "$QMAKE_BIN" ]]; then
  QMAKE_BIN="$(command -v qmake6 || command -v qmake || true)"
fi
[[ -n "$QMAKE_BIN" && -x "$QMAKE_BIN" ]] || die "qmake6 not found; install Qt 6.8+ or pass --qt-prefix/--qmake"

QT_VERSION="$("$QMAKE_BIN" -query QT_VERSION)"
if ! printf '%s\n%s\n' "6.8.0" "$QT_VERSION" | sort -V -C; then
  die "Qt $QT_VERSION is too old; Qt 6.8 or newer is required"
fi
log "qmake: $QMAKE_BIN (Qt $QT_VERSION)"

for cmd in make sort; do
  command -v "$cmd" >/dev/null 2>&1 || die "required command not found: $cmd"
done

LINUXDEPLOY="${LINUXDEPLOY:-$(command -v linuxdeploy || true)}"
[[ -n "$LINUXDEPLOY" && -x "$LINUXDEPLOY" ]] || die "linuxdeploy not found in PATH (set LINUXDEPLOY=...)"
command -v linuxdeploy-plugin-qt >/dev/null 2>&1 || die "linuxdeploy-plugin-qt not found in PATH"
command -v appimagetool >/dev/null 2>&1 || warn "appimagetool not found; will try linuxdeploy --output appimage"

if [[ -n "$QT_PREFIX" ]]; then
  export PATH="$QT_PREFIX/bin:$PATH"
  export LD_LIBRARY_PATH="$QT_PREFIX/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
  export QT_PLUGIN_PATH="$QT_PREFIX/plugins${QT_PLUGIN_PATH:+:$QT_PLUGIN_PATH}"
  export PKG_CONFIG_PATH="$QT_PREFIX/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
fi
export QMAKE="$QMAKE_BIN"

if [[ "$SKIP_BUILD" -eq 0 ]]; then
  log "building the client with qmake6/make"
  (
    cd "$DESKTOP_DIR"
    "$QMAKE_BIN" lanchat.pro
    make -j"$JOBS"
  )
else
  log "skipping build (--skip-build/--binary)"
fi
[[ -f "$BINARY" && -x "$BINARY" ]] || die "built binary not found or not executable: $BINARY"
log "binary: $BINARY"

qr_lib=""
if command -v ldd >/dev/null 2>&1; then
  qr_lib="$(ldd "$BINARY" | awk '/libqrencode/ && $3 ~ /^\// {print $3; exit}')"
fi
if [[ "$REQUIRE_QRENCODE" -eq 1 && -z "$qr_lib" ]]; then
  die "binary is not linked with libqrencode; install libqrencode-dev and rebuild (or pass --allow-no-qrencode)"
fi
if [[ -n "$qr_lib" ]]; then
  log "libqrencode: $qr_lib"
else
  warn "libqrencode is not linked; QR will be shown as text"
fi

if [[ -z "$CA_BUNDLE" ]]; then
  if command -v curl-config >/dev/null 2>&1; then
    CA_BUNDLE="$(curl-config --ca 2>/dev/null || true)"
  fi
  if [[ -z "$CA_BUNDLE" ]] && command -v python3 >/dev/null 2>&1; then
    CA_BUNDLE="$(python3 -c 'import ssl; p=ssl.get_default_verify_paths(); print(p.cafile or "")' 2>/dev/null || true)"
  fi
  if [[ -z "$CA_BUNDLE" ]]; then
    for candidate in \
      /etc/ssl/certs/ca-certificates.crt \
      /etc/pki/tls/certs/ca-bundle.crt \
      /etc/ssl/cert.pem; do
      if [[ -r "$candidate" ]]; then
        CA_BUNDLE="$candidate"
        break
      fi
    done
  fi
fi
if [[ -z "$CA_BUNDLE" || ! -r "$CA_BUNDLE" ]]; then
  if [[ "$REQUIRE_CA" -eq 1 ]]; then
    die "no CA bundle found; install ca-certificates or pass --ca-bundle FILE (or --allow-no-ca)"
  fi
  warn "no CA bundle; the AppImage will rely on the target system trust store"
  CA_BUNDLE=""
else
  log "CA bundle: $CA_BUNDLE"
fi

mkdir -p -- "$BUILD_ROOT" "$OUTPUT_DIR"
BUILD_ROOT="$(cd -- "$BUILD_ROOT" && pwd)"
OUTPUT_DIR="$(cd -- "$OUTPUT_DIR" && pwd)"
APPDIR="$BUILD_ROOT/LanChat.AppDir"
CUSTOM_APPRUN="$BUILD_ROOT/AppRun.lanchat"
DESKTOP_FILE="$SCRIPT_DIR/lanchat.desktop"
ICON_SOURCE="$SCRIPT_DIR/lanchat.svg"
[[ -f "$DESKTOP_FILE" ]] || die "missing $DESKTOP_FILE"
[[ -f "$ICON_SOURCE" ]] || die "missing $ICON_SOURCE"

# linuxdeploy/appimagetool are most reliable with a 256x256 PNG. Generate it
# from the tracked SVG at build time instead of committing a binary asset.
ICON_FILE="$BUILD_ROOT/lanchat.png"
if command -v rsvg-convert >/dev/null 2>&1; then
  rsvg-convert -w 256 -h 256 "$ICON_SOURCE" -o "$ICON_FILE"
elif command -v convert >/dev/null 2>&1; then
  convert -background none "$ICON_SOURCE" -resize 256x256 "$ICON_FILE"
else
  warn "rsvg-convert/ImageMagick not found; passing SVG directly to linuxdeploy"
  ICON_FILE="$ICON_SOURCE"
fi

if [[ "$CLEAN" -eq 1 ]]; then
  log "cleaning $APPDIR"
  rm -rf -- "$APPDIR"
fi
rm -rf -- "$APPDIR"
mkdir -p -- "$APPDIR"

cat >"$CUSTOM_APPRUN" <<'APPRUN'
#!/bin/sh
set -eu
APPDIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
if [ -r "$APPDIR/usr/share/lanchat/ca-certificates.crt" ]; then
  SSL_CERT_FILE="$APPDIR/usr/share/lanchat/ca-certificates.crt"
  export SSL_CERT_FILE
fi
exec "$APPDIR/usr/bin/lanchat" "$@"
APPRUN
chmod 0755 "$CUSTOM_APPRUN"

linuxdeploy_args=(
  --appdir "$APPDIR"
  --executable "$BINARY"
  --desktop-file "$DESKTOP_FILE"
  --icon-file "$ICON_FILE"
  --plugin qt
)
[[ -n "$qr_lib" ]] && linuxdeploy_args+=(--library "$qr_lib")

has_custom_apprun=0
if "$LINUXDEPLOY" --help 2>&1 | grep -q -- '--custom-apprun'; then
  has_custom_apprun=1
  linuxdeploy_args+=(--custom-apprun "$CUSTOM_APPRUN")
else
  warn "this linuxdeploy has no --custom-apprun; AppRun will be replaced before packaging"
fi

log "running linuxdeploy (Qt plugin, dependencies, AppDir)"
"$LINUXDEPLOY" "${linuxdeploy_args[@]}"

if [[ "$has_custom_apprun" -eq 0 ]]; then
  rm -f -- "$APPDIR/AppRun"
  install -m 0755 "$CUSTOM_APPRUN" "$APPDIR/AppRun"
fi

if [[ -n "$CA_BUNDLE" ]]; then
  install -d -m 0755 "$APPDIR/usr/share/lanchat"
  install -m 0644 "$CA_BUNDLE" "$APPDIR/usr/share/lanchat/ca-certificates.crt"
fi

[[ -x "$APPDIR/usr/bin/lanchat" ]] || die "linuxdeploy did not produce $APPDIR/usr/bin/lanchat"
if ! compgen -G "$APPDIR/usr/lib/libQt6Core.so*" >/dev/null; then
  die "Qt 6 libraries were not bundled; check linuxdeploy-plugin-qt and QMAKE"
fi
if ! compgen -G "$APPDIR/usr/plugins/platforms/libqxcb.so" >/dev/null; then
  warn "Qt xcb platform plugin not found in AppDir; GUI may not start"
fi
if [[ "$REQUIRE_QRENCODE" -eq 1 ]] && ! compgen -G "$APPDIR/usr/lib/libqrencode.so*" >/dev/null; then
  warn "libqrencode was linked but not found in AppDir/usr/lib; check linuxdeploy output"
fi

OUTPUT_NAME="LanChat-${VERSION}-x86_64.AppImage"
OUTPUT_PATH="$OUTPUT_DIR/$OUTPUT_NAME"
rm -f -- "$OUTPUT_PATH" "$OUTPUT_PATH.sha256"

log "packaging $OUTPUT_NAME"
if command -v appimagetool >/dev/null 2>&1; then
  (
    cd "$BUILD_ROOT"
    ARCH=x86_64 VERSION="$VERSION" appimagetool "$APPDIR" "$OUTPUT_PATH"
  )
else
  rm -f -- "$BUILD_ROOT"/*.AppImage
  (
    cd "$BUILD_ROOT"
    "$LINUXDEPLOY" --appdir "$APPDIR" --output appimage
  )
  generated="$(find "$BUILD_ROOT" -maxdepth 1 -type f -name '*.AppImage' -printf '%T@ %p\n' | sort -nr | head -n 1 | cut -d' ' -f2-)"
  [[ -n "$generated" && -f "$generated" ]] || die "linuxdeploy did not produce an AppImage"
  install -m 0755 "$generated" "$OUTPUT_PATH"
  rm -f -- "$generated"
fi

[[ -f "$OUTPUT_PATH" ]] || die "AppImage was not created: $OUTPUT_PATH"
chmod 0755 "$OUTPUT_PATH"
(
  cd "$OUTPUT_DIR"
  sha256sum "$OUTPUT_NAME" >"$OUTPUT_NAME.sha256"
)
chmod 0644 "$OUTPUT_PATH.sha256"

log "created: $OUTPUT_PATH"
log "sha256:  $(cut -d' ' -f1 "$OUTPUT_PATH.sha256")"
log ""
log "Smoke-test on a clean Debian 11/12 / Ubuntu 20.04/22.04 VM:"
log "  chmod +x '$OUTPUT_NAME' && './$OUTPUT_NAME'"
log "  verify: sha256sum -c '$OUTPUT_NAME.sha256'"
log ""
log "Not tested here: actual AppImage execution, Qt plugin completeness,"
log "GNOME AppIndicator tray, Wayland, and glibc compatibility across targets."
