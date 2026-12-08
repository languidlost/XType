#!/bin/sh
# Clones CrossPoint Reader at the tested commit, applies switch-to-xtype.patch,
# builds its release image(s) and copies them into dist/.
#
# Usage: crosspoint/build.sh [--target x4|x4c|x4pro|all] [checkout-dir]
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PATCH="$ROOT/crosspoint/switch-to-xtype.patch"
REPO="https://github.com/crosspoint-reader/crosspoint-reader.git"
CROSSPOINT_COMMIT="dd86a5ec12e38ebd4746d4f38f6f4d8f31b67a7b"

TARGET="x4"
if [ "${1:-}" = "--target" ]; then
  [ -n "${2:-}" ] || { echo "Missing argument after --target" >&2; exit 1; }
  TARGET="$2"
  shift 2
fi
case "$TARGET" in
  x4|x4c|x4pro|all) ;;
  *) echo "Unknown target: $TARGET (expected x4, x4c, x4pro or all)" >&2; exit 1 ;;
esac

CACHE="$ROOT/.cache"
CP_DIR="${1:-$CACHE/crosspoint-reader}"
VENV="$CACHE/crosspoint-venv"
export PLATFORMIO_CORE_DIR="$CACHE/crosspoint-pio"

PY="$ROOT/.tools/python/bin/python3"
if [ ! -x "$PY" ]; then
  PY="$(command -v python3)"
fi

mkdir -p "$CACHE" "$ROOT/dist"

if [ ! -d "$CP_DIR/.git" ]; then
  git clone --recurse-submodules "$REPO" "$CP_DIR"
fi
git -C "$CP_DIR" fetch --tags origin >/dev/null 2>&1 || true
git -C "$CP_DIR" checkout "$CROSSPOINT_COMMIT"
git -C "$CP_DIR" submodule update --init --recursive

if git -C "$CP_DIR" apply --check "$PATCH" >/dev/null 2>&1; then
  git -C "$CP_DIR" apply "$PATCH"
elif git -C "$CP_DIR" apply --reverse --check "$PATCH" >/dev/null 2>&1; then
  echo "Patch already applied in $CP_DIR."
else
  echo "Cannot apply $PATCH cleanly in $CP_DIR (unexpected local edits?)." >&2
  exit 1
fi

# CrossPoint's gh_release environment rebuilds the Arduino core via
# custom_sdkconfig, which spawns a nested `pio run` from $PLATFORMIO_CORE_DIR/penv.
# That nested core pulls pioarduino >=6.1.19 (6.2.0), whose SCons version
# collides with platform 55.03.311's SCons 4.8.1 mid-build ("No module named
# 'SCons.Tool.FortranCommon'"). Keeping an isolated PLATFORMIO_CORE_DIR and
# pinning pioarduino==6.1.19 in both the outer venv and penv avoids the collision
# and leaves XType's own ~/.platformio packages untouched.
if [ ! -x "$VENV/bin/pio" ]; then
  "$PY" -m venv "$VENV"
  "$VENV/bin/python" -m pip install --upgrade \
    'https://github.com/pioarduino/platformio-core/archive/refs/tags/v6.1.19.zip' \
    uv \
    'littlefs-python>=0.16.0' 'fatfs-ng>=0.1.14' 'pyyaml>=6.0.2' \
    'rich-click>=1.8.6' 'zopfli>=0.2.2' 'intelhex>=2.3.0' 'rich>=14.0.0' \
    'urllib3<2' 'cryptography>=45.0.3' 'certifi>=2025.8.3' 'ecdsa>=0.19.1' \
    'bitstring>=4.3.1' 'reedsolo>=1.5.3,<1.8' 'esp-idf-size>=2.0.0' \
    'esp-coredump>=1.14.0'
fi

build_one() {
  PIO_ENV="$1"
  OUT_NAME="$2"
  (
    cd "$CP_DIR"
    "$VENV/bin/pio" pkg install -e "$PIO_ENV"
    "$VENV/bin/uv" pip install --python "$PLATFORMIO_CORE_DIR/penv/bin/python" "pioarduino==6.1.19"
    "$VENV/bin/pio" run -e "$PIO_ENV"
  )

  SRC="$CP_DIR/.pio/build/$PIO_ENV/firmware.bin"
  DST="$ROOT/dist/$OUT_NAME"

  "$PY" - "$SRC" <<'PYEOF'
import os, struct, sys
p = sys.argv[1]
size = os.path.getsize(p)
hdr = open(p, "rb").read(40)
if hdr[:1] != b"\xE9":
    sys.exit(f"Bad ESP image magic in {p}")
if struct.unpack_from("<I", hdr, 32)[0] != 0xABCD5432:
    sys.exit(f"Bad ESP app descriptor magic in {p}")
if size > 0x640000:
    sys.exit(f"Image is {size} bytes; ota_1 slot holds 6553600.")
print(f"Verified {p}: {size} bytes ({100.0 * size / 0x640000:.1f}% of slot)")
PYEOF

  cp "$SRC" "$DST"
  echo "Wrote $DST"
}

if [ "$TARGET" = "x4" ] || [ "$TARGET" = "all" ]; then
  build_one "gh_release" "CrossPoint-XType.bin"
fi
if [ "$TARGET" = "x4c" ] || [ "$TARGET" = "all" ]; then
  build_one "x4c-gh_release" "CrossPoint-XType-x4c.bin"
fi
if [ "$TARGET" = "x4pro" ] || [ "$TARGET" = "all" ]; then
  build_one "x4pro-gh_release" "CrossPoint-XType-x4pro.bin"
fi
