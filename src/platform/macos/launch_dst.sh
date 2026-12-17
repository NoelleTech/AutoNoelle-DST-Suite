#!/usr/bin/env zsh
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/../../.." && pwd)"
DYLIB="$ROOT_DIR/build/libdst_batch.dylib"
APP_BIN="/Volumes/Z/SteamLibrary/steamapps/common/Don't Starve Together/dontstarve_steam.app/Contents/MacOS/dontstarve_steam"

if [[ ! -f "$DYLIB" ]]; then
    echo "[launch_dst] Missing $DYLIB - run 'make' first." >&2
    exit 1
fi

MODE="${1:-on}"
INTERP="${DST_ANIM_INTERP:-on}"
echo "[launch_dst] Launching DST with DST_BATCH_MODE=$MODE DST_ANIM_INTERP=$INTERP"
echo "[launch_dst] DYLD_INSERT_LIBRARIES=$DYLIB"

export DYLD_INSERT_LIBRARIES="$DYLIB"
export DST_BATCH_MODE="$MODE"
export DST_ANIM_INTERP="$INTERP"
export SteamAppId="${SteamAppId:-322330}"

exec "$APP_BIN"
