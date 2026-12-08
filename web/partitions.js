// Pure-JS ESP32 partition-table inspection and flash-plan construction.
// Mirrors scripts/flash_dual.sh and scripts/flash_app.sh so the Web Serial
// flasher preserves X3, X4 v1 (USB-C), X4 v2 ("Classic"), and X4 Pro settings (NVS)
// and blocks unsafe layouts or bad images.

export const APP_SLOT_BYTES = 0x640000;
export const X3_STOCK_SLOT_BYTES = 0x770000;
export const ESP32C3_EXPECTED_FLASH_SIZE = "16MB";

const CRC32_TABLE = (() => {
  const tbl = new Uint32Array(256);
  for (let i = 0; i < 256; i++) {
    let c = i;
    for (let k = 0; k < 8; k++) {
      c = (c & 1) !== 0 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    }
    tbl[i] = c >>> 0;
  }
  return tbl;
})();

export function crc32(bytes, init = 0) {
  if (!(bytes instanceof Uint8Array)) {
    throw new TypeError("crc32() expects a Uint8Array");
  }
  let crc = (init ^ 0xffffffff) >>> 0;
  for (let i = 0; i < bytes.length; i++) {
    crc = (CRC32_TABLE[(crc ^ bytes[i]) & 0xff] ^ (crc >>> 8)) >>> 0;
  }
  return (crc ^ 0xffffffff) >>> 0;
}

export function parsePartitionTable(bytes) {
  if (!(bytes instanceof Uint8Array)) {
    throw new TypeError("parsePartitionTable() expects a Uint8Array");
  }
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const decoder = new TextDecoder("ascii");
  const entries = [];

  let nvs = null;
  let otadata = null;
  let factory = null;
  let ota0 = null;
  let ota1 = null;
  let launcher = null;

  for (let i = 0; i + 32 <= bytes.length; i += 32) {
    if (bytes[i] !== 0xaa || bytes[i + 1] !== 0x50) break;
    const type = bytes[i + 2];
    const subtype = bytes[i + 3];
    const offset = view.getUint32(i + 4, true);
    const size = view.getUint32(i + 8, true);
    let labelEnd = i + 12;
    while (labelEnd < i + 28 && bytes[labelEnd] !== 0) labelEnd++;
    const label = decoder.decode(bytes.subarray(i + 12, labelEnd));
    const flags = view.getUint32(i + 28, true);

    const entry = { label, type, subtype, offset, size, flags };
    entries.push(entry);

    if (type === 1 && subtype === 0x02) nvs = entry; // data, nvs
    if (type === 1 && subtype === 0x00) otadata = entry; // data, ota
    if (type === 0 && subtype === 0x00) factory = entry; // app, factory
    if (type === 0 && subtype === 0x10) ota0 = entry; // app, ota_0
    if (type === 0 && subtype === 0x11) ota1 = entry; // app, ota_1
    if (type === 0 && subtype === 0x20) launcher = entry; // app, test (Launcher-X4)
  }

  return { entries, nvs, otadata, factory, ota0, ota1, launcher };
}

export function classifyLayout(parsed) {
  const { nvs, otadata, factory, ota0, ota1, launcher } = parsed;
  const nvsSize = nvs ? nvs.size : 0;
  const nvsPreserved5Pages = Boolean(nvs && nvs.offset === 0x9000 && nvs.size === 0x5000);

  if (
    ota0 &&
    ota1 &&
    ota0.offset === 0x10000 &&
    ota1.offset === 0x650000 &&
    ota0.offset + ota0.size <= ota1.offset &&
    otadata &&
    otadata.offset === 0xe000 &&
    otadata.size === 0x2000 &&
    !launcher &&
    !factory
  ) {
    return {
      id: "dual",
      label: "Two-slot layout (XType + CrossPoint / stock CrossPoint)",
      nvsSize,
      nvsPreserved5Pages,
      canUpdateXtypeOnly: true,
      xtypeUpdateOffset: ota0.offset,
      xtypeSlotSize: ota0.size,
      isDual: true,
    };
  }

  if (launcher && ota0 && ota0.offset === 0x650000 && !factory && !ota1) {
    return {
      id: "launcher",
      label: "Launcher-X4 layout (ota_0 at 0x650000)",
      nvsSize,
      nvsPreserved5Pages,
      canUpdateXtypeOnly: true,
      xtypeUpdateOffset: ota0.offset,
      xtypeSlotSize: ota0.size,
      isDual: false,
    };
  }

  if (factory && factory.offset === 0x10000 && !launcher && !ota0 && !ota1) {
    return {
      id: "standalone",
      label: "XType standalone layout (factory at 0x10000)",
      nvsSize,
      nvsPreserved5Pages,
      canUpdateXtypeOnly: true,
      xtypeUpdateOffset: factory.offset,
      xtypeSlotSize: factory.size,
      isDual: false,
    };
  }

  if (
    ota0 &&
    ota1 &&
    ota0.offset === 0x10000 &&
    ota1.offset === 0x7f0000 &&
    otadata &&
    otadata.offset === 0xe000 &&
    otadata.size === 0x2000 &&
    !launcher &&
    !factory
  ) {
    return {
      id: "stock_x4pro",
      label: 'Stock Xteink X4 v2 ("Classic") / X4 Pro layout (0x7E0000 slots)',
      nvsSize,
      nvsPreserved5Pages,
      canUpdateXtypeOnly: false,
      xtypeUpdateOffset: null,
      xtypeSlotSize: 0,
      isDual: false,
    };
  }

  if (
    ota0 &&
    ota1 &&
    ota0.offset === 0x10000 &&
    ota0.size === X3_STOCK_SLOT_BYTES &&
    ota1.offset === 0x780000 &&
    ota1.size === X3_STOCK_SLOT_BYTES &&
    otadata &&
    otadata.offset === 0xe000 &&
    otadata.size === 0x2000 &&
    !launcher &&
    !factory
  ) {
    return {
      id: "stock_x3",
      label: "Stock Xteink X3 layout (0x770000 slots)",
      nvsSize,
      nvsPreserved5Pages,
      canUpdateXtypeOnly: true,
      xtypeUpdateOffset: ota1.offset,
      xtypeSlotSize: ota1.size,
      isDual: true,
    };
  }

  return {
    id: "unknown",
    label: parsed.entries.length === 0 ? "Blank or unreadable partition table" : "Unrecognized partition layout",
    nvsSize,
    nvsPreserved5Pages,
    canUpdateXtypeOnly: false,
    xtypeUpdateOffset: null,
    xtypeSlotSize: 0,
    isDual: false,
  };
}

export function dualBootBlankSegment(parsed) {
  const nvs = parsed?.nvs;
  if (nvs && nvs.offset === 0x9000 && nvs.size === 0x5000) {
    return {
      address: 0xe000,
      size: 0x2000,
      note: "Blanking otadata (0xE000-0xFFFF) so the device starts XType; 20 KB settings storage (0x9000-0xDFFF) kept whole.",
    };
  }
  return {
    address: 0xd000,
    size: 0x3000,
    note: "Blanking 0xD000-0xDFFF (new settings page) and otadata (0xE000-0xFFFF) while preserving existing settings (0x9000-0xCFFF).",
  };
}

export function buildOta1BootRecord(otadataBytes) {
  if (!(otadataBytes instanceof Uint8Array) || otadataBytes.length < 0x2000) {
    throw new Error("Current otadata (0x2000 bytes) is required to select slot ota_1 on stock X3.");
  }
  const view = new DataView(otadataBytes.buffer, otadataBytes.byteOffset, otadataBytes.byteLength);
  let activeIdx = -1;
  let activeSeq = 0;
  for (let idx = 0; idx < 2; idx++) {
    const off = idx * 0x1000;
    const seq = view.getUint32(off, true);
    if (seq === 0xffffffff) continue;
    const state = view.getUint32(off + 24, true);
    const storedCrc = view.getUint32(off + 28, true);
    const expectedCrc = crc32(otadataBytes.subarray(off, off + 4), 0xffffffff);
    if (storedCrc !== expectedCrc || state === 3 || state === 4) continue;
    if (activeIdx < 0 || seq > activeSeq) {
      activeIdx = idx;
      activeSeq = seq;
    }
  }
  if (activeIdx >= 0 && (activeSeq - 1) % 2 === 1) {
    return { skip: true, activeSeq };
  }
  let newSeq = (activeSeq + 1) >>> 0;
  while ((newSeq - 1) % 2 !== 1) {
    newSeq = (newSeq + 1) >>> 0;
  }
  const record = new Uint8Array(32).fill(0xff);
  const recView = new DataView(record.buffer);
  recView.setUint32(0, newSeq, true);
  recView.setUint32(24, 0xffffffff, true);
  const crc = crc32(record.subarray(0, 4), 0xffffffff);
  recView.setUint32(28, crc, true);
  const address = activeIdx === 0 ? 0xf000 : 0xe000;
  return { skip: false, address, seq: newSeq, crc, record };
}

export function validateAppImage(bytes, maxBytes = APP_SLOT_BYTES, name = "image") {
  if (!(bytes instanceof Uint8Array)) {
    throw new Error(`${name} must be a Uint8Array`);
  }
  if (bytes.length < 40) {
    throw new Error(`${name} is too small (${bytes.length} bytes) to be an ESP32 app image.`);
  }
  if (bytes[0] !== 0xe9) {
    throw new Error(`${name} is missing the ESP32 image magic (expected 0xE9, got 0x${bytes[0].toString(16)}).`);
  }
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const descMagic = view.getUint32(32, true);
  if (descMagic !== 0xabcd5432) {
    throw new Error(`${name} is missing the ESP app descriptor magic (0xABCD5432).`);
  }
  if (bytes.length > maxBytes) {
    throw new Error(`${name} is ${bytes.length} bytes, exceeding the ${maxBytes}-byte slot.`);
  }
}

export function validateBootloaderImage(bytes) {
  if (!(bytes instanceof Uint8Array) || bytes.length < 32) {
    throw new Error("Bootloader image is missing or truncated.");
  }
  if (bytes[0] !== 0xe9) {
    throw new Error("Bootloader image is missing the ESP32 image magic (0xE9).");
  }
  if (bytes.length > 0x8000) {
    throw new Error(`Bootloader image (${bytes.length} bytes) overlaps partition table at 0x8000.`);
  }
}

export function buildFlashPlan(mode, parsed, images) {
  const layout = classifyLayout(parsed);

  if (mode === "standalone") {
    validateBootloaderImage(images.bootloader);
    if (!(images.partitionsStandalone instanceof Uint8Array) || images.partitionsStandalone.length === 0) {
      throw new Error("Standalone partition table image is missing.");
    }
    validateAppImage(images.xtype, APP_SLOT_BYTES, "XType image");
    return [
      { label: "Bootloader", address: 0x0, data: images.bootloader },
      { label: "Partition table (standalone)", address: 0x8000, data: images.partitionsStandalone },
      { label: "XType firmware", address: 0x10000, data: images.xtype },
    ];
  }

  if (mode === "dual") {
    validateBootloaderImage(images.bootloader);
    if (!(images.partitionsDual instanceof Uint8Array) || images.partitionsDual.length === 0) {
      throw new Error("Dual-boot partition table image is missing.");
    }
    validateAppImage(images.xtype, APP_SLOT_BYTES, "XType image");
    validateAppImage(images.crosspoint, APP_SLOT_BYTES, "CrossPoint image");
    const blank = dualBootBlankSegment(parsed);
    const blankBytes = new Uint8Array(blank.size).fill(0xff);
    return [
      { label: "Bootloader", address: 0x0, data: images.bootloader },
      { label: "Partition table (dual boot)", address: 0x8000, data: images.partitionsDual },
      { label: "Reset boot slot & expand NVS", address: blank.address, data: blankBytes },
      { label: "XType firmware (slot 0)", address: 0x10000, data: images.xtype },
      { label: "CrossPoint firmware (slot 1)", address: 0x650000, data: images.crosspoint },
    ];
  }

  if (mode === "x3_stock_dual") {
    if (layout.id !== "stock_x3") {
      throw new Error(
        `Side-by-Side with Stock X3 requires the stock X3 two-slot partition layout (detected: ${layout.label}).`
      );
    }
    validateAppImage(images.xtype, layout.xtypeSlotSize || X3_STOCK_SLOT_BYTES, "XType image");
    const rec = buildOta1BootRecord(images.otadataCurrent);
    const plan = [{ label: "XType firmware (slot 1)", address: 0x780000, data: images.xtype }];
    if (!rec.skip) {
      plan.push({ label: "Select XType slot (otadata)", address: rec.address, data: rec.record });
    }
    return plan;
  }

  if (mode === "update_xtype") {
    if (!layout.canUpdateXtypeOnly) {
      throw new Error(`Cannot update XType in place on this partition layout (${layout.label}). Choose Dual Boot or XType Only instead.`);
    }
    validateAppImage(images.xtype, layout.xtypeSlotSize || APP_SLOT_BYTES, "XType image");
    return [
      { label: `XType firmware (0x${layout.xtypeUpdateOffset.toString(16)})`, address: layout.xtypeUpdateOffset, data: images.xtype },
    ];
  }

  if (mode === "reset_otadata") {
    if (layout.id === "stock_x3") {
      const rec = buildOta1BootRecord(images.otadataCurrent);
      if (rec.skip) return [];
      return [{ label: "Select XType slot (otadata)", address: rec.address, data: rec.record }];
    }
    if (!layout.isDual) {
      throw new Error("Force boot to XType only applies to two-slot layouts (XType + CrossPoint or stock X3).");
    }
    return [
      { label: "Blank boot selection record (otadata)", address: 0xe000, data: new Uint8Array(0x2000).fill(0xff) },
    ];
  }

  throw new Error(`Unknown flash mode: ${mode}`);
}
