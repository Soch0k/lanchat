#!/usr/bin/env bash
# Build the LanChat Go server for Windows 10/11 x64 from a Linux host.
#
# The intended upstream command is:
#   cd server
#   GOOS=windows GOARCH=amd64 go build -trimpath -ldflags="-s -w" \
#     -o ../dist/windows10/server/lanchat-server.exe ./cmd/lanchat-server
#
# As of this repository revision that command fails because
# server/internal/store/storage.go uses syscall.Statfs, which does not exist on
# Windows. This script first tries the plain command. If the only failure is
# syscall.Statfs, it applies a narrow Go build overlay that replaces DiskStats
# with a build-tagged implementation (scripts/windows/go/disk_{unix,windows}.go)
# without modifying the server source tree. The artifact is therefore a real
# PE32+ cross-build, but it is not the same as a future clean upstream build.
# Use --plain to require a clean tree build and disable the fallback.
#
# Requirements: Go 1.21+ (Windows 10/Server 2016 minimum), Python 3 for the
# overlay generation, file(1), sha256sum(1).
#
# Usage: scripts/windows/build-server-windows.sh [--plain]

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
SERVER_DIR="$REPO_ROOT/server"
OUT_DIR="${LANCHAT_WINDOWS_SERVER_OUT:-$REPO_ROOT/dist/windows10/server}"
OUT_FILE="$OUT_DIR/lanchat-server.exe"
PLAIN_ONLY=0

usage() {
    awk 'NR > 1 { if ($0 ~ /^#/) { sub(/^# ?/, ""); print } else { exit } }' "$0"
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --plain)
            PLAIN_ONLY=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "unknown argument: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

command -v go >/dev/null || { echo "go: command not found" >&2; exit 1; }
[[ -d "$SERVER_DIR" ]] || { echo "server directory not found: $SERVER_DIR" >&2; exit 1; }
[[ -f "$SERVER_DIR/cmd/lanchat-server/main.go" ]] || {
    echo "lanchat-server source not found under $SERVER_DIR" >&2
    exit 1
}

mkdir -p "$OUT_DIR"
TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/lanchat-server-win.XXXXXX")"
trap 'rm -rf "$TMP_DIR"' EXIT

GO_VERSION="$(go env GOVERSION 2>/dev/null || go version | awk '{print $3}')"
echo "==> Go: $GO_VERSION"
echo "==> source: $SERVER_DIR"
echo "==> output: $OUT_FILE"

cd "$SERVER_DIR"

PLAIN_LOG="$TMP_DIR/plain-build.log"
OVERLAY_USED="no"
if GOOS=windows GOARCH=amd64 CGO_ENABLED=0 \
    go build -trimpath -ldflags="-s -w" \
    -o "$TMP_DIR/lanchat-server-plain.exe" ./cmd/lanchat-server 2>"$PLAIN_LOG"; then
    echo "==> upstream tree cross-compiled cleanly (no overlay)"
    mv "$TMP_DIR/lanchat-server-plain.exe" "$OUT_FILE"
else
    if [[ $PLAIN_ONLY -eq 1 ]]; then
        echo "plain cross-build failed; --plain requested, no overlay fallback" >&2
        cat "$PLAIN_LOG" >&2
        exit 1
    fi
    if ! grep -q 'syscall\.Statfs' "$PLAIN_LOG"; then
        echo "plain cross-build failed for a reason other than syscall.Statfs:" >&2
        cat "$PLAIN_LOG" >&2
        exit 1
    fi

    echo "==> plain cross-build is blocked by Unix-only syscall.Statfs"
    echo "==> applying narrow build overlay (DiskStats only)"
    command -v python3 >/dev/null || {
        echo "python3 is required for the overlay fallback" >&2
        exit 1
    }

    STORAGE_SRC="$SERVER_DIR/internal/store/storage.go"
    PATCHED_STORAGE="$TMP_DIR/storage.go"
    python3 - "$STORAGE_SRC" "$PATCHED_STORAGE" <<'PY'
import sys
from pathlib import Path

source = Path(sys.argv[1])
target = Path(sys.argv[2])
text = source.read_text(encoding="utf-8")

# Remove the Unix-only import and the DiskStats function. DiskStats is the
# last declaration in storage.go; stop at its comment so nothing else is lost.
text = text.replace('\t"syscall"\n', "")
marker = "// DiskStats returns free and total bytes"
index = text.find(marker)
if index < 0:
    raise SystemExit("overlay: DiskStats marker not found; server source changed")
text = text[:index].rstrip() + "\n"
target.write_text(text, encoding="utf-8")
PY

    OVERLAY_JSON="$TMP_DIR/overlay.json"
    python3 - "$REPO_ROOT" "$TMP_DIR" "$SCRIPT_DIR" "$OVERLAY_JSON" <<'PY'
import json
import os
import sys

repo, tmp, script_dir, overlay_path = sys.argv[1:]
replace = {
    os.path.join(repo, "server", "internal", "store", "storage.go"):
        os.path.join(tmp, "storage.go"),
    os.path.join(repo, "server", "internal", "store", "disk_unix.go"):
        os.path.join(script_dir, "go", "disk_unix.go"),
    os.path.join(repo, "server", "internal", "store", "disk_windows.go"):
        os.path.join(script_dir, "go", "disk_windows.go"),
}
with open(overlay_path, "w", encoding="utf-8") as fh:
    json.dump({"Replace": replace}, fh, ensure_ascii=False, indent=2)
PY

    GOOS=windows GOARCH=amd64 CGO_ENABLED=0 \
        go build -overlay="$OVERLAY_JSON" -trimpath -ldflags="-s -w" \
        -o "$TMP_DIR/lanchat-server-overlay.exe" ./cmd/lanchat-server
    mv "$TMP_DIR/lanchat-server-overlay.exe" "$OUT_FILE"
    OVERLAY_USED="yes"
fi

[[ -s "$OUT_FILE" ]] || { echo "build produced no output: $OUT_FILE" >&2; exit 1; }

FILE_TYPE="$(file -b "$OUT_FILE")"
case "$FILE_TYPE" in
    *PE32+*x86-64*) ;;
    *)
        echo "unexpected file type: $FILE_TYPE" >&2
        exit 1
        ;;
esac

SIZE="$(stat -c %s "$OUT_FILE")"
SHA256="$(sha256sum "$OUT_FILE" | awk '{print $1}')"
COMMIT="$(git -C "$REPO_ROOT" rev-parse HEAD 2>/dev/null || echo unknown)"
SERVER_DIRTY="no"
if ! git -C "$REPO_ROOT" diff --quiet -- server 2>/dev/null; then
    SERVER_DIRTY="yes"
fi

printf '%s  %s\n' "$SHA256" "lanchat-server.exe" > "$OUT_DIR/lanchat-server.exe.sha256"
cp "$OUT_DIR/lanchat-server.exe.sha256" "$OUT_DIR/SHA256SUMS"

{
    echo "product=lanchat-server"
    echo "target=windows/amd64"
    echo "artifact=lanchat-server.exe"
    echo "size_bytes=$SIZE"
    echo "sha256=$SHA256"
    echo "go=$GO_VERSION"
    echo "cgo=0"
    echo "build_time_utc=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "source_commit=$COMMIT"
    echo "server_tree_dirty=$SERVER_DIRTY"
    echo "overlay_used=$OVERLAY_USED"
    if [[ "$OVERLAY_USED" == "yes" ]]; then
        echo "overlay_reason=upstream server/internal/store/storage.go uses Unix-only syscall.Statfs"
        echo "overlay_files=scripts/windows/go/disk_unix.go,scripts/windows/go/disk_windows.go"
        echo "overlay_scope=DiskStats only; no other server source changes"
    fi
    echo "plain_command=GOOS=windows GOARCH=amd64 CGO_ENABLED=0 go build -trimpath -ldflags=\"-s -w\" -o ../dist/windows10/server/lanchat-server.exe ./cmd/lanchat-server"
    echo "file_type=$FILE_TYPE"
    echo "minimum_windows=Windows 10 / Server 2016 (Go 1.21+ runtime requirement)"
    echo "runtime_tested_on_windows=no"
    echo ""
    echo "go version -m:"
    go version -m "$OUT_FILE"
} > "$OUT_DIR/BUILD-INFO.txt"

echo "==> file: $FILE_TYPE"
echo "==> size: $SIZE bytes"
echo "==> sha256: $SHA256"
echo "==> overlay used: $OVERLAY_USED"
echo "==> wrote: $OUT_FILE"
echo "==> wrote: $OUT_DIR/SHA256SUMS"
