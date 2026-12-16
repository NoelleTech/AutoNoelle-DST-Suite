#!/usr/bin/env zsh
set -euo pipefail

DIR="$(cd "$(dirname "$0")" && pwd)"
DYLIB="$DIR/libdst_batch.dylib"
APP_BIN="/Volumes/Z/SteamLibrary/steamapps/common/Don't Starve Together/dontstarve_steam.app/Contents/MacOS/dontstarve_steam"

MODE="${1:-pigman}"
echo "[launch_dst_batched] Launching DST with DST_BATCH_MODE=$MODE"
echo "[launch_dst_batched] DYLD_INSERT_LIBRARIES=$DYLIB"

export DYLD_INSERT_LIBRARIES="$DYLIB"
export DST_BATCH_MODE="$MODE"
export SteamAppId="${SteamAppId:-322330}"

exec "$APP_BIN"
