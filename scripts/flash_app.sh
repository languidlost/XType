#!/bin/sh
# Development shortcut: write dist/XType.bin over USB into the app slot of a
# device that already runs XType, instead of installing it from Launcher's SD
# menu.
#
# Before writing anything it reads the partition table from the device and
# refuses to continue unless it is one of the layouts XType supports:
#   - Launcher-X4's: Launcher in a "test" partition and an ota_0 app slot at
#     0x650000, where the app goes;
#   - XType alone (scripts/flash_standalone.sh): one factory app at 0x10000;
#   - XType next to CrossPoint (scripts/flash_dual.sh): ota_0 at 0x10000, where
#     the app goes, and ota_1 at 0x650000, which is left alone;
#   - Stock X3 two-slot layout: ota_0 at 0x10000 (size 0x770000, stock firmware
#     left alone), ota_1 at 0x780000 (size 0x770000, where XType goes), and
#     otadata at 0xE000 (0x2000).
# So it cannot overwrite Launcher, CrossPoint, stock X3 firmware, or a device
# set up some other way.
#
# In two-slot layouts a device that was last switched to the other slot keeps
# starting that slot after this; switch back there, or pass --start-xtype so
# XType boots next (for CrossPoint dual-boot, blanks otadata to boot ota_0; for
# stock X3 two-slot, writes the next ota_1 boot record into the inactive
# otadata sector while keeping stock intact in ota_0 as fallback).
#
# Usage: scripts/flash_app.sh [--bin <path>] [--chip <esp32c3|esp32s3>] [--start-xtype] [serial-port]
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PY="$ROOT/.tools/venv/bin/python"
BIN="$ROOT/dist/XType.bin"
CHIP=""
START_XTYPE=0

while [ $# -gt 0 ]; do
  case "$1" in
    --bin)
      [ $# -ge 2 ] || { echo "--bin requires a path." >&2; exit 1; }
      BIN="$2"
      shift 2
      ;;
    --chip)
      [ $# -ge 2 ] || { echo "--chip requires esp32c3 or esp32s3." >&2; exit 1; }
      CHIP="$2"
      shift 2
      ;;
    --start-xtype)
      START_XTYPE=1
      shift
      ;;
    *)
      break
      ;;
  esac
done

if [ -z "$CHIP" ]; then
  case "$BIN" in
    *x4pro*|*x4c*) CHIP="esp32s3" ;;
    *) CHIP="esp32c3" ;;
  esac
fi

[ -f "$BIN" ] || { echo "No $BIN. Build first: .tools/venv/bin/pio run" >&2; exit 1; }

PORT="${1:-}"
if [ -z "$PORT" ]; then
  PORT="$(ls /dev/cu.usbmodem* 2>/dev/null | head -1 || true)"
fi
[ -n "$PORT" ] || { echo "No USB serial port found. Plug in the device (and wake it), or pass the port." >&2; exit 1; }

ESPTOOL="$PY -m esptool"
$PY -c "import esptool" 2>/dev/null || ESPTOOL="$PY $HOME/.platformio/packages/tool-esptoolpy/esptool.py"

TABLE="$(mktemp)"
OFFSET_FILE="$(mktemp)"
OTADATA_CUR="$(mktemp)"
OTADATA_NEW="$(mktemp)"
OTADATA_PLAN="$(mktemp)"
trap 'rm -f "$TABLE" "$OFFSET_FILE" "$OTADATA_CUR" "$OTADATA_NEW" "$OTADATA_PLAN"' EXIT
echo "Reading the partition table from $PORT ..."
# shellcheck disable=SC2086
$ESPTOOL --chip "$CHIP" --port "$PORT" --after no-reset read-flash 0x8000 0xC00 "$TABLE" >/dev/null

"$PY" - "$TABLE" "$BIN" "$OFFSET_FILE" <<'PYEOF'
import os, struct, sys
table, image = open(sys.argv[1], "rb").read(), sys.argv[2]
size = os.path.getsize(image)
ota0 = ota1 = factory = bootrecord = None
launcher = False
for i in range(0, len(table), 32):
    entry = table[i:i + 32]
    if entry[:2] != b"\xAA\x50":
        break
    ptype, subtype, offset, length = struct.unpack_from("<BBII", entry, 2)
    label = entry[12:28].rstrip(b"\x00").decode("ascii", "replace")
    print(f"  {label:<10} type={ptype} subtype=0x{subtype:02x} offset=0x{offset:06x} size=0x{length:06x}")
    if ptype == 0 and subtype == 0x10:  # app, ota_0
        ota0 = (offset, length)
    if ptype == 0 and subtype == 0x11:  # app, ota_1
        ota1 = (offset, length)
    if ptype == 1 and subtype == 0x00:  # data, ota: which app slot starts
        bootrecord = (offset, length)
    if ptype == 0 and subtype == 0x00:  # app, factory
        factory = (offset, length)
    if ptype == 0 and subtype == 0x20:  # app, test: Launcher-X4
        launcher = True
mode = "none"
if launcher and ota0 and ota0[0] == 0x650000 and not factory and not ota1:
    found, what = ota0, "Launcher-X4 layout, slot ota_0"
elif factory and factory[0] == 0x10000 and not launcher and not ota0 and not ota1:
    found, what = factory, "XType-only layout"
elif (ota0 and ota1 and ota0[0] == 0x10000 and ota1[0] == 0x650000 and ota0[0] + ota0[1] <= ota1[0]
      and bootrecord == (0xE000, 0x2000) and not launcher and not factory):
    found, what, mode = ota0, "XType + CrossPoint layout, slot ota_0", "ota0"
elif (ota0 == (0x10000, 0x770000) and ota1 == (0x780000, 0x770000)
      and bootrecord == (0xE000, 0x2000) and not launcher and not factory):
    found, what, mode = ota1, "Stock X3 two-slot layout, slot ota_1 (stock in ota_0 preserved)", "ota1"
else:
    sys.exit("REFUSING to flash: the device's partition table is not one XType supports.")
if size > found[1]:
    sys.exit(f"REFUSING to flash: image is {size} bytes, the app slot holds {found[1]}.")
print(f"Layout OK ({what}): writing {size} bytes at 0x{found[0]:x}.")
open(sys.argv[3], "w").write(f"0x{found[0]:x} {mode}\n")
PYEOF
read -r APP_OFFSET BOOT_MODE < "$OFFSET_FILE"

if [ "$START_XTYPE" = 1 ]; then
  case "$BOOT_MODE" in
    none)
      echo "--start-xtype only applies to two-slot layouts." >&2
      exit 1
      ;;
    ota0)
      # shellcheck disable=SC2086
      $ESPTOOL --chip "$CHIP" --port "$PORT" --after no-reset erase-region 0xE000 0x2000
      # shellcheck disable=SC2086
      $ESPTOOL --chip "$CHIP" --port "$PORT" --baud 921600 write-flash "$APP_OFFSET" "$BIN"
      ;;
    ota1)
      # shellcheck disable=SC2086
      $ESPTOOL --chip "$CHIP" --port "$PORT" --after no-reset read-flash 0xE000 0x2000 "$OTADATA_CUR" >/dev/null
      "$PY" - "$OTADATA_CUR" "$OTADATA_NEW" "$OTADATA_PLAN" <<'PYEOF'
import struct, sys, zlib

cur = open(sys.argv[1], "rb").read()
active_idx = -1
active_seq = 0
for idx, off in enumerate((0x0000, 0x1000)):
    rec = cur[off:off + 32]
    if len(rec) < 32:
        continue
    seq, _, state, crc = struct.unpack("<I20sII", rec)
    if seq == 0xFFFFFFFF:
        continue
    expected_crc = zlib.crc32(struct.pack("<I", seq), 0xFFFFFFFF) & 0xFFFFFFFF
    if crc != expected_crc or state in (3, 4):
        continue
    if active_idx < 0 or seq > active_seq:
        active_idx = idx
        active_seq = seq

if active_idx >= 0 and (active_seq - 1) % 2 == 1:
    open(sys.argv[3], "w").write("skip\n")
else:
    new_seq = active_seq + 1
    while (new_seq - 1) % 2 != 1:
        new_seq += 1
    crc = zlib.crc32(struct.pack("<I", new_seq), 0xFFFFFFFF) & 0xFFFFFFFF
    rec = struct.pack("<I20sII", new_seq, b"\xff" * 20, 0xFFFFFFFF, crc)
    open(sys.argv[2], "wb").write(rec)
    target_addr = 0xF000 if active_idx == 0 else 0xE000
    open(sys.argv[3], "w").write(f"0x{target_addr:x} {new_seq} 0x{crc:08x}\n")
PYEOF
      read -r OTADATA_ADDR OTADATA_SEQ OTADATA_CRC < "$OTADATA_PLAN" || true
      if [ "$OTADATA_ADDR" = "skip" ]; then
        echo "otadata already selects ota_1."
        # shellcheck disable=SC2086
        $ESPTOOL --chip "$CHIP" --port "$PORT" --baud 921600 write-flash "$APP_OFFSET" "$BIN"
      else
        # Write app first while still in bootloader so any failure leaves stock active.
        # shellcheck disable=SC2086
        $ESPTOOL --chip "$CHIP" --port "$PORT" --baud 921600 --after no-reset write-flash "$APP_OFFSET" "$BIN"
        echo "Selecting ota_1 in otadata at $OTADATA_ADDR (seq=$OTADATA_SEQ, crc=$OTADATA_CRC) ..."
        # shellcheck disable=SC2086
        $ESPTOOL --chip "$CHIP" --port "$PORT" --baud 921600 write-flash "$OTADATA_ADDR" "$OTADATA_NEW"
      fi
      ;;
  esac
else
  # shellcheck disable=SC2086
  $ESPTOOL --chip "$CHIP" --port "$PORT" --baud 921600 write-flash "$APP_OFFSET" "$BIN"
fi
echo "Done. The device restarts (under Launcher, XType starts after its splash screen)."
