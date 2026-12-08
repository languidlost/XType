#!/bin/sh
# Assembles web/firmware/ and web/firmware/manifest.json for the static Web
# Serial flasher (Xteink X3, X4 v1 (USB-C), X4 v2 ("Classic"), and X4 Pro).
#
# Updates X3, X4 v1, X4 v2 ("Classic"), and X4 Pro firmware and WASM emulator binaries by default
# (pass --skip-x4pro to keep an existing web/firmware/x4pro snapshot).
#
# Usage: scripts/build_web.sh [--skip-x4pro] [--update-x4pro]
set -eu

UPDATE_X4PRO=1
while [ $# -gt 0 ]; do
  case "$1" in
    --update-x4pro)
      UPDATE_X4PRO=1
      shift
      ;;
    --skip-x4pro)
      UPDATE_X4PRO=0
      shift
      ;;
    *)
      echo "Unknown option: $1 (usage: scripts/build_web.sh [--skip-x4pro] [--update-x4pro])" >&2
      exit 1
      ;;
  esac
done

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PY="$ROOT/.tools/venv/bin/python"
if [ ! -x "$PY" ]; then
  PY="$(command -v python3)"
fi
GEN="$HOME/.platformio/packages/framework-arduinoespressif32/tools/gen_esp32part.py"

OUT="$ROOT/web/firmware"
mkdir -p "$OUT/x3" "$OUT/x4" "$OUT/x4c" "$OUT/x4pro"

X3_BOOT="$ROOT/.pio/build/x3/bootloader.bin"
X3_APP="$ROOT/dist/XType-x3.bin"

X4_BOOT="$ROOT/.pio/build/x4/bootloader.bin"
X4_APP="$ROOT/dist/XType.bin"
X4_CP="$ROOT/dist/CrossPoint-XType.bin"

X4C_BOOT="$ROOT/.pio/build/x4c/bootloader.bin"
X4C_APP="$ROOT/dist/XType-x4c.bin"
X4C_CP="$ROOT/dist/CrossPoint-XType-x4c.bin"

PRO_BOOT="$ROOT/.pio/build/x4pro/bootloader.bin"
PRO_APP="$ROOT/dist/XType-x4pro.bin"
PRO_CP="$ROOT/dist/CrossPoint-XType-x4pro.bin"

for f in "$GEN" "$X3_BOOT" "$X3_APP" "$X4_BOOT" "$X4_APP" "$X4_CP" \
         "$X4C_BOOT" "$X4C_APP" "$X4C_CP" \
         "$ROOT/partitions_standalone.csv" "$ROOT/partitions_dual.csv"; do
  [ -f "$f" ] || { echo "Missing required build artifact: $f" >&2; exit 1; }
done

"$PY" "$GEN" --flash-size 16MB "$ROOT/partitions_standalone.csv" "$OUT/partitions_standalone.bin" >/dev/null
"$PY" "$GEN" --flash-size 16MB "$ROOT/partitions_dual.csv" "$OUT/partitions_dual.bin" >/dev/null

cp -p "$X3_BOOT" "$OUT/x3/bootloader.bin"
cp -p "$X3_APP"  "$OUT/x3/XType.bin"

cp -p "$X4_BOOT" "$OUT/x4/bootloader.bin"
cp -p "$X4_APP"  "$OUT/x4/XType.bin"
cp -p "$X4_CP"   "$OUT/x4/CrossPoint-XType.bin"

cp -p "$X4C_BOOT" "$OUT/x4c/bootloader.bin"
cp -p "$X4C_APP"  "$OUT/x4c/XType-x4c.bin"
cp -p "$X4C_CP"   "$OUT/x4c/CrossPoint-XType-x4c.bin"

if [ "$UPDATE_X4PRO" -eq 1 ] || [ ! -f "$OUT/x4pro/bootloader.bin" ] || [ ! -f "$OUT/x4pro/XType-x4pro.bin" ] || [ ! -f "$OUT/x4pro/CrossPoint-XType-x4pro.bin" ]; then
  for f in "$PRO_BOOT" "$PRO_APP" "$PRO_CP"; do
    [ -f "$f" ] || { echo "Missing required X4 Pro build artifact: $f" >&2; exit 1; }
  done
  cp -p "$PRO_BOOT" "$OUT/x4pro/bootloader.bin"
  cp -p "$PRO_APP"  "$OUT/x4pro/XType-x4pro.bin"
  cp -p "$PRO_CP"   "$OUT/x4pro/CrossPoint-XType-x4pro.bin"
fi

if [ -f "$ROOT/docs/XType-Guide.pdf" ]; then
  cp -p "$ROOT/docs/XType-Guide.pdf" "$OUT/XType-Guide.pdf"
fi

if command -v em++ >/dev/null 2>&1 || [ -x /opt/homebrew/bin/em++ ]; then
  if [ "$UPDATE_X4PRO" -eq 1 ]; then
    "$ROOT/scripts/build_emu.sh" --update-x4pro
  else
    "$ROOT/scripts/build_emu.sh"
  fi
elif [ ! -f "$ROOT/web/emu/xtype_emu.wasm" ] || [ ! -f "$ROOT/web/emu/xtype_emu_x3.wasm" ]; then
  echo "Warning: em++ not found; web/emu/ WASM emulator was not built." >&2
fi

COMMIT="$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || echo dev)"
CP_RAW="$(git -C "$ROOT/.cache/crosspoint-reader" describe --tags --abbrev=0 2>/dev/null || echo "2.1.0rc")"
CP_VERSION="v${CP_RAW#v}"
PART_STANDALONE_ISO="$(git -C "$ROOT" log -1 --format=%cI -- partitions_standalone.csv 2>/dev/null || true)"
PART_DUAL_ISO="$(git -C "$ROOT" log -1 --format=%cI -- partitions_dual.csv 2>/dev/null || true)"

"$PY" - "$OUT" "$COMMIT" "$CP_VERSION" "$PART_STANDALONE_ISO" "$PART_DUAL_ISO" <<'PYEOF'
import hashlib, json, os, struct, sys
from datetime import datetime

out_dir, commit, cp_version, part_standalone_iso, part_dual_iso = sys.argv[1:6]
manifest_path = os.path.join(out_dir, "manifest.json")

prev_by_path = {}
if os.path.exists(manifest_path):
    try:
        prev = json.load(open(manifest_path))
        for dev in prev.get("devices", {}).values():
            for info in dev.get("files", {}).values():
                if isinstance(info, dict) and info.get("path"):
                    prev_by_path[info["path"]] = info
    except Exception:
        pass

def entry(rel_path, version=None, fallback_iso=None, beta=False):
    full = os.path.join(out_dir, rel_path)
    data = open(full, "rb").read()
    sha = hashlib.sha256(data).hexdigest()
    manifest_rel = f"firmware/{rel_path}"
    prev_info = prev_by_path.get(manifest_rel)
    if prev_info and prev_info.get("sha256") == sha and prev_info.get("updatedDate") and prev_info.get("updatedAt"):
        updated_at = prev_info["updatedAt"]
        updated_date = prev_info["updatedDate"]
    elif fallback_iso:
        dt = datetime.fromisoformat(fallback_iso).astimezone()
        updated_at = dt.isoformat(timespec="seconds")
        updated_date = dt.strftime("%Y-%m-%d")
    else:
        dt = datetime.fromtimestamp(os.path.getmtime(full)).astimezone()
        updated_at = dt.isoformat(timespec="seconds")
        updated_date = dt.strftime("%Y-%m-%d")
    if version is None:
        version = f"v{updated_date.replace('-', '.')}{'-beta' if beta else ''}"
    return {
        "path": manifest_rel,
        "size": len(data),
        "sha256": sha,
        "version": version,
        "updatedDate": updated_date,
        "updatedAt": updated_at,
    }

def check_app(rel_path, max_bytes=0x640000):
    full = os.path.join(out_dir, rel_path)
    data = open(full, "rb").read()
    if len(data) < 40 or data[:1] != b"\xE9" or struct.unpack_from("<I", data, 32)[0] != 0xABCD5432:
        sys.exit(f"Invalid ESP32 app image: {full}")
    if len(data) > max_bytes:
        sys.exit(f"App image exceeds 0x{max_bytes:x} slot: {full} ({len(data)} bytes)")

for app, limit in (
    ("x3/XType.bin", 0x640000),
    ("x4/XType.bin", 0x640000),
    ("x4/CrossPoint-XType.bin", 0x640000),
    ("x4c/XType-x4c.bin", 0x640000),
    ("x4c/CrossPoint-XType-x4c.bin", 0x640000),
    ("x4pro/XType-x4pro.bin", 0x640000),
    ("x4pro/CrossPoint-XType-x4pro.bin", 0x640000),
):
    check_app(app, limit)

x3_files = {
    "bootloader": entry("x3/bootloader.bin", version="IDF 5.5.5"),
    "partitions_standalone": entry("partitions_standalone.bin", version="Layout v1", fallback_iso=part_standalone_iso),
    "partitions_dual": entry("partitions_dual.bin", version="Layout v1", fallback_iso=part_dual_iso),
    "xtype": entry("x3/XType.bin"),
    "crosspoint": entry("x4/CrossPoint-XType.bin", version=cp_version),
}
x4_files = {
    "bootloader": entry("x4/bootloader.bin", version="IDF 5.5.5"),
    "partitions_standalone": entry("partitions_standalone.bin", version="Layout v1", fallback_iso=part_standalone_iso),
    "partitions_dual": entry("partitions_dual.bin", version="Layout v1", fallback_iso=part_dual_iso),
    "xtype": entry("x4/XType.bin"),
    "crosspoint": entry("x4/CrossPoint-XType.bin", version=cp_version),
}
x4c_files = {
    "bootloader": entry("x4c/bootloader.bin", version="IDF 5.5.5"),
    "partitions_standalone": entry("partitions_standalone.bin", version="Layout v1", fallback_iso=part_standalone_iso),
    "partitions_dual": entry("partitions_dual.bin", version="Layout v1", fallback_iso=part_dual_iso),
    "xtype": entry("x4c/XType-x4c.bin", beta=True),
    "crosspoint": entry("x4c/CrossPoint-XType-x4c.bin", version=cp_version),
}
x4pro_files = {
    "bootloader": entry("x4pro/bootloader.bin", version="IDF 5.5.5"),
    "partitions_standalone": entry("partitions_standalone.bin", version="Layout v1", fallback_iso=part_standalone_iso),
    "partitions_dual": entry("partitions_dual.bin", version="Layout v1", fallback_iso=part_dual_iso),
    "xtype": entry("x4pro/XType-x4pro.bin"),
    "crosspoint": entry("x4pro/CrossPoint-XType-x4pro.bin", version=cp_version),
}

latest_xtype_date = max(
    f["xtype"]["updatedDate"] for f in (x3_files, x4_files, x4c_files, x4pro_files)
)

manifest = {
    "version": f"v{latest_xtype_date.replace('-', '.')}",
    "updatedDate": latest_xtype_date,
    "crosspointVersion": cp_version,
    "commit": commit,
    "builtAt": datetime.now().astimezone().isoformat(timespec="seconds"),
    "devices": {
        "x3": {
            "name": "Xteink X3",
            "chip": "ESP32-C3",
            "flashSize": "16MB",
            "version": x3_files["xtype"]["version"],
            "updatedDate": x3_files["xtype"]["updatedDate"],
            "crosspointVersion": x3_files["crosspoint"]["version"],
            "crosspointUpdatedDate": x3_files["crosspoint"]["updatedDate"],
            "files": x3_files,
        },
        "x4": {
            "name": "Xteink X4 v1 (USB-C)",
            "chip": "ESP32-C3",
            "flashSize": "16MB",
            "version": x4_files["xtype"]["version"],
            "updatedDate": x4_files["xtype"]["updatedDate"],
            "crosspointVersion": x4_files["crosspoint"]["version"],
            "crosspointUpdatedDate": x4_files["crosspoint"]["updatedDate"],
            "files": x4_files,
        },
        "x4c": {
            "name": 'Xteink X4 v2 ("Classic")',
            "chip": "ESP32-S3",
            "flashSize": "16MB",
            "beta": True,
            "version": x4c_files["xtype"]["version"],
            "updatedDate": x4c_files["xtype"]["updatedDate"],
            "crosspointVersion": x4c_files["crosspoint"]["version"],
            "crosspointUpdatedDate": x4c_files["crosspoint"]["updatedDate"],
            "files": x4c_files,
        },
        "x4pro": {
            "name": "Xteink X4 Pro",
            "chip": "ESP32-S3",
            "flashSize": "16MB",
            "version": x4pro_files["xtype"]["version"],
            "updatedDate": x4pro_files["xtype"]["updatedDate"],
            "crosspointVersion": x4pro_files["crosspoint"]["version"],
            "crosspointUpdatedDate": x4pro_files["crosspoint"]["updatedDate"],
            "files": x4pro_files,
        },
    },
}

with open(manifest_path, "w") as f:
    json.dump(manifest, f, indent=2)
    f.write("\n")

print(f"Built {manifest_path} ({manifest['version']}, commit {commit})")
PYEOF
