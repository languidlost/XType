#!/bin/sh
# Makes XType the only firmware on the Xteink X3, X4 v1 (USB-C), X4 v2 ("Classic"),
# or X4 Pro, started directly at power-on and on every wake, with no Launcher or
# second app in between.
#
# It writes the bootloader, a partition table with a single app
# (partitions_standalone.csv) and the XType binary. This REPLACES Launcher-X4 or
# whatever firmware was installed. To go back, re-flash Dual Boot or stock.
#
# Left alone: the SD card (notes, settings, config.json) and the chip's settings
# storage, which keeps its place in the new table (keyboard pairing, Wi-Fi
# passwords, Google sign-in).
#
# Usage: scripts/flash_standalone.sh [--x3|--x4c|--x4pro] --replace-launcher [serial-port]
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PY="$ROOT/.tools/venv/bin/python"
CHIP="esp32c3"
BIN="$ROOT/dist/XType.bin"
BOOT="$ROOT/.pio/build/x4/bootloader.bin"
DEVICE_NAME="Xteink X4 v1 (USB-C)"
CSV="$ROOT/partitions_standalone.csv"
GEN="$HOME/.platformio/packages/framework-arduinoespressif32/tools/gen_esp32part.py"

case "${1:-}" in
  --x3)
    CHIP="esp32c3"
    BIN="$ROOT/dist/XType-x3.bin"
    BOOT="$ROOT/.pio/build/x3/bootloader.bin"
    DEVICE_NAME="Xteink X3"
    shift
    ;;
  --x4c)
    CHIP="esp32s3"
    BIN="$ROOT/dist/XType-x4c.bin"
    BOOT="$ROOT/.pio/build/x4c/bootloader.bin"
    DEVICE_NAME='Xteink X4 v2 ("Classic")'
    shift
    ;;
  --x4pro)
    CHIP="esp32s3"
    BIN="$ROOT/dist/XType-x4pro.bin"
    BOOT="$ROOT/.pio/build/x4pro/bootloader.bin"
    DEVICE_NAME="Xteink X4 Pro"
    shift
    ;;
esac

if [ "${1:-}" != "--replace-launcher" ]; then
  echo "This replaces the existing firmware on the $DEVICE_NAME with XType alone." >&2
  echo "If that is what you want: scripts/flash_standalone.sh [--x3|--x4c|--x4pro] --replace-launcher [serial-port]" >&2
  exit 1
fi
shift

for f in "$BIN" "$BOOT"; do
  [ -f "$f" ] || { echo "No $f. Build first: .tools/venv/bin/pio run" >&2; exit 1; }
done
[ -f "$GEN" ] || { echo "No $GEN (PlatformIO's Arduino framework package)." >&2; exit 1; }

PORT="${1:-}"
if [ -z "$PORT" ]; then
  PORT="$(ls /dev/cu.usbmodem* 2>/dev/null | head -1 || true)"
fi
[ -n "$PORT" ] || { echo "No USB serial port found. Plug in the $DEVICE_NAME (and wake it), or pass the port." >&2; exit 1; }

ESPTOOL="$PY -m esptool"
$PY -c "import esptool" 2>/dev/null || ESPTOOL="$PY $HOME/.platformio/packages/tool-esptoolpy/esptool.py"

TABLE="$(mktemp)"
trap 'rm -f "$TABLE"' EXIT
"$PY" "$GEN" --flash-size 16MB "$CSV" "$TABLE" >/dev/null

# The image must fit the app partition of the table about to be written.
"$PY" - "$CSV" "$BIN" <<'PYEOF'
import os, sys
size = os.path.getsize(sys.argv[2])
for line in open(sys.argv[1]):
    parts = [p.strip() for p in line.split("#")[0].split(",")]
    if len(parts) >= 5 and parts[1] == "app":
        offset, length = int(parts[3], 0), int(parts[4], 0)
        if offset != 0x10000:
            sys.exit(f"The app partition is at 0x{offset:x}; this script writes the app at 0x10000.")
        if size > length:
            sys.exit(f"The image is {size} bytes; the app partition holds {length}.")
        print(f"Writing the bootloader, the partition table and {size} bytes of app at 0x{offset:x}.")
        break
else:
    sys.exit("No app partition in " + sys.argv[1])
PYEOF

# shellcheck disable=SC2086
$ESPTOOL --chip "$CHIP" --port "$PORT" --baud 921600 write-flash 0x0 "$BOOT" 0x8000 "$TABLE" 0x10000 "$BIN"
echo "Done. The $DEVICE_NAME restarts into XType."
