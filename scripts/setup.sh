#!/usr/bin/env bash
# One-shot setup for DJI Assistant 2 on Linux (Wine via Bottles + the USB bridge).
#
# It will:
#   1. build the bridge (daemon + Wine shim DLL)          [needs a build toolchain]
#   2. create a Bottles bottle (if it doesn't exist)      [needs flatpak Bottles]
#   3. install DJI Assistant 2 into it from an installer you downloaded  [--installer]
#   4. replace the app's libusb0_dji.dll with the bridge shim (keeps the original)
#   5. install the udev rules (device access + RNDIS IP)  [needs sudo]
#
# You supply the DJI Assistant 2 installer yourself (download it from DJI). This repo
# ships NO DJI files. See README.md. Not affiliated with or endorsed by DJI.
#
# Usage:
#   scripts/setup.sh --installer "/path/to/DJI Assistant 2 ... .exe"   # or a .zip of it
#   scripts/setup.sh                 # skip app install; just build + bottle + dll + udev
# Options: --bottle NAME (default "Dji Assistant"), --skip-build, --skip-udev, --skip-install
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; repo="$(dirname "$here")"
flatpak_app="com.usebottles.bottles"
bottles_data="$HOME/.var/app/$flatpak_app/data/bottles/bottles"
BOTTLE="Dji Assistant"; INSTALLER=""; RUNNER=""; SKIP_BUILD=0; SKIP_UDEV=0; SKIP_INSTALL=0

while [ $# -gt 0 ]; do case "$1" in
  --installer) INSTALLER="$2"; shift 2;;
  --bottle)    BOTTLE="$2"; shift 2;;
  --runner)    RUNNER="$2"; shift 2;;
  --skip-build)   SKIP_BUILD=1; shift;;
  --skip-udev)    SKIP_UDEV=1; shift;;
  --skip-install) SKIP_INSTALL=1; shift;;
  -h|--help) sed -n '2,20p' "$0"; exit 0;;
  *) echo "unknown option: $1" >&2; exit 2;;
esac; done

say() { printf '\n== %s\n' "$*"; }
cli() { flatpak run --command=bottles-cli "$flatpak_app" "$@"; }

command -v flatpak >/dev/null || { echo "error: install Bottles (flatpak install flathub $flatpak_app) first." >&2; exit 1; }
flatpak info "$flatpak_app" >/dev/null 2>&1 || { echo "error: Bottles flatpak ($flatpak_app) not installed." >&2; exit 1; }

# 1. build the bridge --------------------------------------------------------
if [ "$SKIP_BUILD" = 0 ]; then
  say "building the bridge"
  if command -v i686-w64-mingw32-gcc >/dev/null && command -v gcc >/dev/null; then
    sh "$repo/bridge/build.sh"
  else
    echo "error: build toolchain missing (need gcc + libusb-1.0 dev + i686-w64-mingw32-gcc)." >&2
    echo "       see bridge/build.sh for per-distro install commands, then rerun with --skip-build" >&2
    echo "       after building, or install the toolchain and rerun." >&2
    exit 1
  fi
fi
[ -f "$repo/bridge/out/libusb0_dji.dll" ] || { echo "error: bridge/out/libusb0_dji.dll missing; build the bridge." >&2; exit 1; }

# 2. create the bottle -------------------------------------------------------
if ! cli list bottles 2>/dev/null | sed -n 's/^- //p' | grep -qx "$BOTTLE"; then
  # Pick a runner: the one given, else the first installed (Bottles needs one to exist).
  if [ -z "$RUNNER" ]; then
    RUNNER="$(ls "$HOME/.var/app/$flatpak_app/data/bottles/runners/" 2>/dev/null | head -1)"
  fi
  [ -n "$RUNNER" ] || { echo "error: no Wine runner installed in Bottles. Install one in the Bottles app, or pass --runner NAME." >&2; exit 1; }
  say "creating bottle '$BOTTLE' (application, win64, runner $RUNNER)"
  cli new --bottle-name "$BOTTLE" --environment application --arch win64 --runner "$RUNNER"
else
  say "bottle '$BOTTLE' already exists"
fi

# Resolve THIS bottle's own directory (its on-disk path can differ from the display
# name, and other bottles may hold their own copy of the app — search only here).
bottle_dir="$(grep -rl "^Name: $BOTTLE\$" "$bottles_data"/*/bottle.yml 2>/dev/null | head -1 | xargs -r dirname)"
[ -n "$bottle_dir" ] || { echo "error: could not locate the '$BOTTLE' bottle directory under $bottles_data." >&2; exit 1; }

# 3. install DJI Assistant 2 -------------------------------------------------
if [ "$SKIP_INSTALL" = 0 ] && [ -z "$(find "$bottle_dir" -iname 'DJI Assistant 2.exe' 2>/dev/null | head -1)" ]; then
  [ -n "$INSTALLER" ] || { echo "error: DJI Assistant 2 is not installed in the bottle and no --installer was given." >&2;
    echo "       download the installer from DJI and pass it: --installer '/path/to/...exe' (or .zip)" >&2; exit 1; }
  [ -e "$INSTALLER" ] || { echo "error: installer not found: $INSTALLER" >&2; exit 1; }
  # The Bottles flatpak can only read its OWN data dir (not /tmp or your Downloads), so stage
  # the installer inside the bottle's drive_c, run it from there, then remove it.
  stage_dir="$bottle_dir/drive_c/dji-setup-tmp"; rm -rf "$stage_dir"; mkdir -p "$stage_dir"
  if [ "${INSTALLER##*.}" = "zip" ]; then
    command -v unzip >/dev/null || { echo "error: 'unzip' needed to open the .zip." >&2; exit 1; }
    unzip -q "$INSTALLER" -d "$stage_dir"
    inst="$(find "$stage_dir" -iname '*.exe' | head -1)"
  else
    inst="$stage_dir/$(basename "$INSTALLER")"; cp "$INSTALLER" "$inst"
  fi
  [ -n "${inst:-}" ] || { echo "error: no installer .exe found to run." >&2; rm -rf "$stage_dir"; exit 1; }
  say "installing DJI Assistant 2 into '$BOTTLE' (Inno Setup; a wizard may open)"
  echo "   trying a silent install; if a window opens, just click through it."
  cli run -b "$BOTTLE" -e "$inst" -- /SP- /VERYSILENT /SUPPRESSMSGBOXES /NORESTART || true
  for _ in $(seq 1 10); do
    [ -n "$(find "$bottle_dir" -iname 'DJI Assistant 2.exe' 2>/dev/null | head -1)" ] && break; sleep 2
  done
  rm -rf "$stage_dir"
fi

exe="$(find "$bottle_dir" -iname 'DJI Assistant 2.exe' 2>/dev/null | head -1)"
[ -n "$exe" ] || { echo "error: DJI Assistant 2 still not found after install. Run the installer manually in Bottles, then rerun with --skip-install." >&2; exit 1; }
engine_dir="$(dirname "$exe")/DJIEngine"
[ -d "$engine_dir" ] || engine_dir="$(dirname "$(find "$(dirname "$exe")" -iname 'libusb0_dji.dll' 2>/dev/null | head -1)")"

# 4. swap in the bridge shim DLL --------------------------------------------
say "installing the bridge shim DLL"
target="$(find "$(dirname "$exe")" -iname 'libusb0_dji.dll' 2>/dev/null | head -1)"
[ -n "$target" ] || { echo "error: libusb0_dji.dll not found under the app; is this the right build?" >&2; exit 1; }
if [ ! -e "$target.dji-original" ]; then cp -a "$target" "$target.dji-original"; echo "   backed up original -> $(basename "$target").dji-original"; fi
cp -f "$repo/bridge/out/libusb0_dji.dll" "$target"
echo "   installed shim -> $target"

# 5. udev rules --------------------------------------------------------------
if [ "$SKIP_UDEV" = 0 ]; then
  say "installing udev rules (needs sudo)"
  sudo install -m 0644 "$repo"/udev/*.rules /etc/udev/rules.d/
  sudo udevadm control --reload
  sudo udevadm trigger --subsystem-match=usb --subsystem-match=net || true
  echo "   installed: $(ls "$repo"/udev/*.rules | xargs -n1 basename | tr '\n' ' ')"
  echo "   reconnect the goggles once so the rules apply."
fi

say "done"
echo "Launch with:  scripts/run.sh"
echo "(The bridge log holds the goggles' serial number — don't share it.)"
