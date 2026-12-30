#!/usr/bin/env bash
# Run DJI Assistant 2 on Linux: start the USB bridge, then launch the app in its Bottle.
#
# The bridge (djibridged) owns the goggles over native libusb and serves the Wine-side
# shim DLL on 127.0.0.1; without it the app sees no device. This script starts the bridge
# if it is not already running and stops the one it started when the app exits.
#
# Env overrides:
#   BOTTLE   Bottles bottle name (default: auto-detected, else "Dji Assistant")
#   PORT     bridge TCP port (default 47320; must match DJIBRIDGE_PORT if you change it)
#   ALLOW_UPGRADE=1   let firmware upgrade control commands through (not needed for the
#                     DJI Goggles N3, whose upgrade runs over a channel the bridge passes;
#                     kept for other products / safety experiments)
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
repo="$(dirname "$here")"
bridge="$repo/bridge/out/djibridged"
flatpak_app="com.usebottles.bottles"
bottles_data="$HOME/.var/app/$flatpak_app/data/bottles/bottles"

[ -x "$bridge" ] || { echo "error: $bridge not built. Run scripts/setup.sh (or bridge/build.sh)." >&2; exit 1; }
command -v flatpak >/dev/null || { echo "error: flatpak not found; install Bottles (flatpak) first." >&2; exit 1; }

cli() { flatpak run --command=bottles-cli "$flatpak_app" "$@" 2>/dev/null; }

# Resolve the bottle name (display name Bottles knows) and the installed app exe.
BOTTLE="${BOTTLE:-$(cli list bottles | sed -n 's/^- //p' | grep -i 'assistant' | head -1)}"
[ -n "${BOTTLE:-}" ] || { echo "error: no Bottles bottle found. Run scripts/setup.sh first." >&2; exit 1; }
# Find the app inside THIS bottle's own directory (not any other bottle's copy).
bottle_dir="$(grep -rl "^Name: $BOTTLE\$" "$bottles_data"/*/bottle.yml 2>/dev/null | head -1 | xargs -r dirname)"
[ -n "$bottle_dir" ] || { echo "error: bottle '$BOTTLE' not found." >&2; exit 1; }
exe="$(find "$bottle_dir" -iname 'DJI Assistant 2.exe' 2>/dev/null | head -1)"
[ -n "$exe" ] || { echo "error: 'DJI Assistant 2.exe' not found in bottle '$BOTTLE'. Run scripts/setup.sh first." >&2; exit 1; }

port="${PORT:-47320}"
log="$(mktemp -t djibridged.XXXXXX.log)"
started_bridge=0
if ! { command -v ss >/dev/null && ss -ltn 2>/dev/null | grep -q ":$port "; } ; then
  echo ">> starting bridge on 127.0.0.1:$port (log: $log)"
  "$bridge" --port "$port" --log "$log" ${ALLOW_UPGRADE:+--allow-upgrade} &
  bridge_pid=$!
  started_bridge=1
  sleep 1
  kill -0 "$bridge_pid" 2>/dev/null || { echo "error: bridge failed to start:" >&2; cat "$log" >&2; exit 1; }
else
  echo ">> a bridge (or something) already listens on :$port; reusing it"
fi

cleanup() { [ "$started_bridge" = 1 ] && kill "$bridge_pid" 2>/dev/null || true; }
trap cleanup EXIT

echo ">> launching DJI Assistant 2 (bottle: $BOTTLE)"
echo "   Note: the bridge log holds the goggles' serial number — don't share it."
cli run -b "$BOTTLE" -e "$exe"
