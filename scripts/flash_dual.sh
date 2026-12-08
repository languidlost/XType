#!/bin/sh
# Puts XType and CrossPoint Reader side by side on Xteink X3, X4 v1 (USB-C),
# X4 v2 ("Classic"), or X4 Pro. XType's menu gets "Switch to CrossPoint",
# CrossPoint's home screen "Switch to XType"; the device keeps starting whichever
# was chosen last, across sleep and power-off.
#
# It writes the stock bootloader, a two-slot partition table
# (partitions_dual.csv), the XType binary into the first slot and the CrossPoint
# image you give it into the second. This REPLACES whatever firmware is on the
# device (Launcher-X4, stock CrossPoint, XType alone). The CrossPoint image has
# to be the one built by crosspoint/build.sh: a stock CrossPoint has no "Switch
# to XType" item and its updater would overwrite XType.
#
# Left alone: the SD card, and the chip's settings storage where it starts at
# 0x9000 (XType's and CrossPoint's layouts): keyboard pairing, Wi-Fi passwords,
# Google sign-in, CrossPoint's own settings.
#
# Usage: scripts/flash_dual.sh [--x3|--x4c|--x4pro] --replace-firmware <crosspoint-firmware.bin> [serial-port]
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PY="$ROOT/.tools/venv/bin/python"
CHIP="esp32c3"
BIN="$ROOT/dist/XType.bin"
BOOT="$ROOT/.pio/build/x4/bootloader.bin"
DEVICE_NAME="Xteink X4 v1 (USB-C)"
CSV="$ROOT/partitions_dual.csv"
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

if [ "${1:-}" != "--replace-firmware" ] || [ -z "${2:-}" ]; then
  echo "This replaces the firmware on the $DEVICE_NAME with XType and CrossPoint side by side." >&2
  echo "If that is what you want:" >&2
  echo "  scripts/flash_dual.sh [--x3|--x4c|--x4pro] --replace-firmware <crosspoint-firmware.bin> [serial-port]" >&2
  echo "Build the CrossPoint image with crosspoint/build.sh first." >&2
  exit 1
fi
OTHER="$2"
shift 2

for f in "$BIN" "$BOOT"; do
  [ -f "$f" ] || { echo "No $f. Build first: .tools/venv/bin/pio run" >&2; exit 1; }
done
[ -f "$OTHER" ] || { echo "No $OTHER. Build it with crosspoint/build.sh." >&2; exit 1; }
[ -f "$GEN" ] || { echo "No $GEN (PlatformIO's Arduino framework package)." >&2; exit 1; }

PORT="${1:-}"
if [ -z "$PORT" ]; then
  PORT="$(ls /dev/cu.usbmodem* 2>/dev/null | head -1 || true)"
fi
[ -n "$PORT" ] || { echo "No USB serial port found. Plug in the X4 (and wake it), or pass the port." >&2; exit 1; }

ESPTOOL="$PY -m esptool"
$PY -c "import esptool" 2>/dev/null || ESPTOOL="$PY $HOME/.platformio/packages/tool-esptoolpy/esptool.py"

TABLE="$(mktemp)"
OLD="$(mktemp)"
PLAN="$(mktemp)"
trap 'rm -f "$TABLE" "$OLD" "$PLAN"' EXIT
"$PY" "$GEN" --flash-size 16MB "$CSV" "$TABLE" >/dev/null

echo "Reading the partition table from $PORT ..."
# shellcheck disable=SC2086
$ESPTOOL --chip "$CHIP" --port "$PORT" read-flash 0x8000 0xC00 "$OLD" >/dev/null

# Check both images against the table about to be written, and work out what to
# blank. The boot record (otadata, 0xE000-0xFFFF) is always blanked, so the
# device starts XType. When the settings storage grows into space the old
# layout used for something else, that space (0xD000) is blanked as well;
# when the old layout already had the larger storage it is in use and is kept.
"$PY" - "$CSV" "$BIN" "$OTHER" "$OLD" "$PLAN" <<'PYEOF'
import os, struct, sys
csv, xtype, other, old, plan = sys.argv[1:6]
slots = {}
for line in open(csv):
    parts = [p.strip() for p in line.split("#")[0].split(",")]
    if len(parts) >= 5 and parts[1] == "app":
        slots[parts[2]] = (int(parts[3], 0), int(parts[4], 0))
if slots.get("ota_0", (0, 0))[0] != 0x10000 or slots.get("ota_1", (0, 0))[0] != 0x650000:
    sys.exit("partitions_dual.csv does not have app slots at 0x10000 and 0x650000.")
for path, slot in ((xtype, "ota_0"), (other, "ota_1")):
    data = open(path, "rb").read(40)
    size = os.path.getsize(path)
    if data[:1] != b"\xE9" or struct.unpack_from("<I", data, 32)[0] != 0xABCD5432:
        sys.exit(f"{path} is not an ESP32 app image.")
    if size > slots[slot][1]:
        sys.exit(f"{path} is {size} bytes; its slot holds {slots[slot][1]}.")
    print(f"  {os.path.basename(path)}: {size} bytes at 0x{slots[slot][0]:x}")

table = open(old, "rb").read()
nvs = None
for i in range(0, len(table), 32):
    entry = table[i:i + 32]
    if entry[:2] != b"\xAA\x50":
        break
    ptype, subtype, offset, length = struct.unpack_from("<BBII", entry, 2)
    if ptype == 1 and subtype == 0x02:
        nvs = (offset, length)
if nvs == (0x9000, 0x5000):
    start, length = 0xE000, 0x2000
    print("  The settings storage is already 0x9000-0xDFFF: kept whole.")
else:
    start, length = 0xD000, 0x3000
    print("  Blanking 0xD000-0xDFFF, which the settings storage grows into.")
open(plan, "w").write(f"0x{start:x} 0x{length:x}")
PYEOF
ERASE="$(cat "$PLAN")"

# Blank first: if this is interrupted, the old table is still in place.
# shellcheck disable=SC2086
$ESPTOOL --chip "$CHIP" --port "$PORT" --after no-reset erase-region $ERASE
# shellcheck disable=SC2086
$ESPTOOL --chip "$CHIP" --port "$PORT" --baud 921600 write-flash \
  0x0 "$BOOT" 0x8000 "$TABLE" 0x10000 "$BIN" 0x650000 "$OTHER"
echo "Done. The $DEVICE_NAME restarts into XType; its menu now ends with \"Switch to CrossPoint\"."
