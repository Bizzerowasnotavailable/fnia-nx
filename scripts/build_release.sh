#!/usr/bin/env bash
# Build a release NRO and the SD card folder, from your own copy of the game.
#
#   bash scripts/build_release.sh [path to the game exe]
#
# The script:
#   1. extracts the game data to build/extracted when that folder is missing
#   2. builds pack.bin (room art) and snd.bin (the 32 sounds)
#   3. builds build/fnia_nx.nro with no test code
#   4. writes build/release/sd, ready to copy to the SD card
#
# No game file goes into this repository: everything is written under build/,
# which git ignores.

set -euo pipefail

cd "$(dirname "$0")/.."
ROOT="$PWD"
EXE="${1:-$ROOT/five-nights-in-anime-v5.exe}"
EXTRACT="${FNIA_EXTRACT:-$ROOT/build/extracted}"
OUT="$ROOT/build/release/sd/switch/fnia_nx"

if [ ! -f "$EXTRACT/manifest.json" ]; then
  if [ ! -f "$EXE" ]; then
    echo "Game exe not found: $EXE" >&2
    echo "Usage: bash scripts/build_release.sh <path to five-nights-in-anime-v5.exe>" >&2
    exit 1
  fi
  echo "==> extract $EXE"
  python tools/extract/extract.py "$EXE" "$EXTRACT"
fi

mkdir -p "$OUT"
echo "==> room pack"
python tools/extract/pack.py "$EXTRACT" "$OUT/pack.bin" rm_game
echo "==> sound pack"
python tools/extract/pack_sound.py "$EXTRACT" "$OUT/snd.bin"

echo "==> icon"
if [ -f "$EXE" ]; then
  if powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$ROOT/scripts/extract_icon.ps1" \
      -exe "$EXE" -out "$ROOT/build/icon.png"; then
    python tools/extract/pack_icon.py "$ROOT/build/icon.png" "$ROOT/build/icon.jpg" || \
      echo "icon conversion skipped"
  else
    echo "icon extraction skipped"
  fi
fi

echo "==> NRO"
FNIA_NRO_NAME=fnia_nx bash scripts/build_switch.sh
cp "$ROOT/build/fnia_nx.nro" "$ROOT/build/release/sd/switch/fnia_nx.nro"

echo
echo "SD card layout (copy the switch folder to the root of the card):"
find "$ROOT/build/release/sd" -type f | sed "s|$ROOT/build/release/sd|  sdmc:|"
echo
echo "On the card:"
echo "  sdmc:/switch/fnia_nx.nro          the game"
echo "  sdmc:/switch/fnia_nx/pack.bin     the room art"
echo "  sdmc:/switch/fnia_nx/snd.bin      the sounds"
