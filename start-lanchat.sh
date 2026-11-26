#!/usr/bin/env bash
# Start the server in the background and open the desktop client.
set -Eeuo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
"$ROOT/start-server.sh"
exec "$ROOT/start-app.sh" "$@"
