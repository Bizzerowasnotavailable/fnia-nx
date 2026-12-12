#!/usr/bin/env bash
# Build the Switch test NRO.
#
#   bash scripts/build_switch.sh
#
# Result: build/fnia_test.nro
#
# What happens:
#   1. cargo compiles runtime/src/lib.rs for the custom target runtime/switch.json
#      with -Z build-std=core (Rust has no prebuilt core for this target).
#      That gives runtime/target/switch/release/libfnia_core.a
#   2. devkitA64 gcc compiles the tiny C entry (main.c) and the deko3d code
#      (gfx.c), then links everything with runtime/switch.ld and libnx.
#   3. elf2nro turns the ELF into the NRO that hbmenu runs.

set -euo pipefail

cd "$(dirname "$0")/.."
ROOT="$PWD"

# The NRO name comes from FNIA_NRO_NAME, so the release script can write
# fnia_nx.nro with the same build.
NAME="${FNIA_NRO_NAME:-fnia_test}"

# The DEVKITPRO variable on Windows often points at /opt/devkitpro, which is the
# path inside devkitPro's MSYS2 shell. Accept it only when it really exists.
if [ -z "${DEVKITPRO:-}" ] || [ ! -d "$DEVKITPRO/libnx" ]; then
  for candidate in "C:/devkitPro" "C:/devkitpro" "/opt/devkitpro"; do
    if [ -d "$candidate/libnx" ]; then
      DEVKITPRO="$candidate"
      break
    fi
  done
fi
if [ ! -d "${DEVKITPRO:-}/libnx" ]; then
  echo "devkitPro not found. Install it, then set DEVKITPRO." >&2
  exit 1
fi
export DEVKITPRO
DEVKITA64="${DEVKITA64:-$DEVKITPRO/devkitA64}"
CC="$DEVKITA64/bin/aarch64-none-elf-gcc"
ELF2NRO="$DEVKITPRO/tools/bin/elf2nro"
LIB_DIR="$ROOT/runtime/target/switch/release"
BUILD="$ROOT/build/switch"
NRO="$ROOT/build/$NAME.nro"

mkdir -p "$BUILD"

# Rust has no prebuilt core for the Switch target of the msvc host toolchain, and
# this machine has no MSVC linker. The gnu host toolchain links its own helper
# programs with rust-lld, so it is used when it is installed.
TOOLCHAIN=""
if rustup run nightly-x86_64-pc-windows-gnu rustc -V >/dev/null 2>&1; then
  TOOLCHAIN="+nightly-x86_64-pc-windows-gnu"
  export CARGO_TARGET_X86_64_PC_WINDOWS_GNU_RUSTFLAGS="-Zunstable-options -Clinker=rust-lld -Clinker-flavor=gnu-lld -Clink-self-contained=yes"
fi

echo "==> cargo build ($TOOLCHAIN)"
(
  cd runtime
  cargo $TOOLCHAIN build --release -Z build-std=core -Zjson-target-spec --target switch.json
)

if [ ! -f "$LIB_DIR/libfnia_core.a" ]; then
  echo "missing $LIB_DIR/libfnia_core.a" >&2
  exit 1
fi

echo "==> build shaders"
UAM="$DEVKITPRO/tools/bin/uam.exe"
[ -f "$UAM" ] || UAM="$DEVKITPRO/tools/bin/uam"
"$UAM" -s vert -o "$BUILD/sprite.vert.dksh" runtime/shaders/sprite.vert
"$UAM" -s frag -o "$BUILD/sprite.frag.dksh" runtime/shaders/sprite.frag
python "$ROOT/scripts/embed_bin.py" "$BUILD/shaders.h" \
  sprite_vert_dksh="$BUILD/sprite.vert.dksh" \
  sprite_frag_dksh="$BUILD/sprite.frag.dksh"

echo "==> compile C and C++"
CFLAGS=(-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE -O2
        -ffunction-sections -fdata-sections -D__SWITCH__
        -I"$DEVKITPRO/libnx/include" -I"$DEVKITPRO/portlibs/switch/include" -I"$BUILD")
# FNIA_AUTO_TEST=1 builds a self-toggling door test instead of pad input.
if [ "${FNIA_AUTO_TEST:-0}" != "0" ]; then
  CFLAGS+=(-DFNIA_AUTO_TEST=${FNIA_AUTO_TEST})
  echo "==> auto test build ${FNIA_AUTO_TEST}"
fi
CXX="$DEVKITA64/bin/aarch64-none-elf-g++"
"$CC" "${CFLAGS[@]}" -c runtime/src/main.c -o "$BUILD/main.o"
"$CC" "${CFLAGS[@]}" -c runtime/src/stage.c -o "$BUILD/stage.o"
"$CC" "${CFLAGS[@]}" -c runtime/src/snd.c -o "$BUILD/snd.o"
"$CXX" "${CFLAGS[@]}" -std=c++17 -fno-rtti -fno-exceptions -c runtime/src/gfx.cpp -o "$BUILD/gfx.o"

echo "==> link"
CRTI="$("$CC" -print-file-name=crti.o)"
CRTBEGIN="$("$CC" -print-file-name=crtbegin.o)"
CRTEND="$("$CC" -print-file-name=crtend.o)"
CRTN="$("$CC" -print-file-name=crtn.o)"

"$CC" -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE \
  -nostartfiles -T "$ROOT/runtime/switch.ld" \
  -Wl,-pie -Wl,--no-dynamic-linker -Wl,--spare-dynamic-tags=0 -Wl,--gc-sections \
  -Wl,-z,text -Wl,-z,now -Wl,-z,nodynamic-undefined-weak -Wl,-z,pack-relative-relocs \
  -Wl,--build-id=sha1 -Wl,--nx-module-name -Wl,--require-defined=main \
  -o "$BUILD/$NAME.elf" \
  "$CRTI" "$CRTBEGIN" \
  "$BUILD/main.o" "$BUILD/stage.o" "$BUILD/snd.o" "$BUILD/gfx.o" \
  -L"$DEVKITPRO/libnx/lib" -L"$DEVKITPRO/portlibs/switch/lib" \
  -Wl,--start-group "$LIB_DIR/libfnia_core.a" -lstdc++ -lgcc -lc -lsysbase -lnx -ldeko3d -lz -lm -Wl,--end-group \
  "$CRTEND" "$CRTN"

echo "==> elf2nro"
TMP_NRO="$ROOT/build/$NAME.new.nro"
rm -f "$TMP_NRO"
if [ -f "$ROOT/build/icon.jpg" ]; then
  "$ELF2NRO" "$BUILD/$NAME.elf" "$TMP_NRO" --icon="$ROOT/build/icon.jpg"
else
  "$ELF2NRO" "$BUILD/$NAME.elf" "$TMP_NRO"
fi

# Eden keeps the NRO open while the app runs, so the replace can fail.
if mv -f "$TMP_NRO" "$NRO" 2>/dev/null; then
  :
else
  NRO="$TMP_NRO"
  echo "Note: build/$NAME.nro is in use (Eden running?)."
  echo "      This build is $NRO"
fi

# Stage the SD card files as well, so one folder can be copied.
SD="$ROOT/build/sd/switch"
mkdir -p "$SD/fnia_nx"
cp "$NRO" "$SD/$NAME.nro"

echo
ls -l "$NRO" "$SD/$NAME.nro"
echo "NRO ready: $NRO"
