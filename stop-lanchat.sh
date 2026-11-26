#!/usr/bin/env bash
# Stop the desktop client and the background server.
set -Eeuo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
"$ROOT/stop-app.sh"
"$ROOT/stop-server.sh"
