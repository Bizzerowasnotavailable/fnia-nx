#!/usr/bin/env bash
# Build and check the automatic test builds in turn.
#
#   FNIA_SD=<sdmc folder of your emulator> \
#   FNIA_EDEN=<path to eden.exe> \
#   bash scripts/test_all.sh [first] [last]
#
# Without FNIA_EDEN the script only builds and deploys each test, so you can
# start it yourself. With FNIA_EDEN (Windows and Eden) every test also runs:
# the script starts Eden, waits FNIA_WAIT seconds (default 25), captures the
# window and stops Eden again.
#
# Results: build/tests/test_<n>.log and test_<n>.png. A test passes when the
# log holds both "gfx: init ok" and "gfx: frame 1 presented".

set -euo pipefail

cd "$(dirname "$0")/.."
ROOT="$PWD"
FIRST="${1:-1}"
LAST="${2:-32}"
WAIT="${FNIA_WAIT:-25}"
SD="${FNIA_SD:-}"
mkdir -p "$ROOT/build/tests"

if [ -z "$SD" ]; then
  echo "Set FNIA_SD to the sdmc folder, for example:"
  echo '  FNIA_SD="$APPDATA/eden/sdmc" bash scripts/test_all.sh'
  exit 1
fi
if [ ! -d "$SD/switch/fnia_nx" ]; then
  echo "No $SD/switch/fnia_nx folder." >&2
  exit 1
fi

pass=0
fail=0
for n in $(seq "$FIRST" "$LAST"); do
  echo "==> test $n"
  if ! FNIA_AUTO_TEST="$n" FNIA_NRO_NAME=fnia_test bash scripts/build_switch.sh > "$ROOT/build/tests/test_$n.build.log" 2>&1; then
    echo "  build failed, see build/tests/test_$n.build.log"
    fail=$((fail + 1))
    continue
  fi
  cp "$ROOT/build/fnia_test.nro" "$SD/switch/fnia_room.nro"
  rm -f "$SD/switch/fnia_nx/log.txt"

  if [ -n "${FNIA_EDEN:-}" ]; then
    if command -v powershell.exe >/dev/null 2>&1; then
      powershell.exe -NoProfile -Command "Get-Process eden -ErrorAction SilentlyContinue | Stop-Process -Force" || true
    fi
    "$FNIA_EDEN" "$SD/switch/fnia_room.nro" > /dev/null 2>&1 &
    eden_pid=$!
    sleep "$WAIT"
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$ROOT/scripts/capture_window.ps1" \
      -out "$ROOT/build/tests/test_$n.png" || true
    kill "$eden_pid" 2>/dev/null || true
    wait "$eden_pid" 2>/dev/null || true
  fi

  if [ -f "$SD/switch/fnia_nx/log.txt" ]; then
    cp "$SD/switch/fnia_nx/log.txt" "$ROOT/build/tests/test_$n.log"
    if grep -q "gfx: init ok" "$ROOT/build/tests/test_$n.log" &&
       grep -q "gfx: frame 1 presented" "$ROOT/build/tests/test_$n.log"; then
      echo "  ok"
      pass=$((pass + 1))
    else
      echo "  check build/tests/test_$n.log"
      fail=$((fail + 1))
    fi
  else
    echo "  no log yet (run it in Eden, then read build/tests)"
    fail=$((fail + 1))
  fi
done

echo
echo "passed $pass, failed $fail"
[ "$fail" -eq 0 ]
