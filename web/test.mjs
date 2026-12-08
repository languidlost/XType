import test from "node:test";
import assert from "node:assert/strict";
import crypto from "node:crypto";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

import { ESPLoader, Transport } from "./vendor/esptool-js.bundle.js";
import { md5 } from "./md5.js";
import {
  APP_SLOT_BYTES,
  X3_STOCK_SLOT_BYTES,
  buildFlashPlan,
  buildOta1BootRecord,
  classifyLayout,
  crc32,
  dualBootBlankSegment,
  parsePartitionTable,
  validateAppImage,
  validateBootloaderImage,
} from "./partitions.js";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const FIRMWARE_DIR = path.join(__dirname, "firmware");

function makeTable(entries) {
  const buf = new Uint8Array(0xc00).fill(0xff);
  const view = new DataView(buf.buffer);
  const enc = new TextEncoder();
  entries.forEach((e, idx) => {
    const off = idx * 32;
    buf[off] = 0xaa;
    buf[off + 1] = 0x50;
    buf[off + 2] = e.type;
    buf[off + 3] = e.subtype;
    view.setUint32(off + 4, e.offset, true);
    view.setUint32(off + 8, e.size, true);
    buf.set(enc.encode(e.label).subarray(0, 16), off + 12);
  });
  return buf;
}

function makeFakeApp(size = 64, magic0 = 0xe9, desc = 0xabcd5432) {
  const buf = new Uint8Array(size);
  buf[0] = magic0;
  new DataView(buf.buffer).setUint32(32, desc, true);
  return buf;
}

test("md5 matches node:crypto across block boundaries", () => {
  const cases = [
    new Uint8Array(0),
    new TextEncoder().encode("abc"),
    new TextEncoder().encode("message digest"),
    new Uint8Array(55).fill(0x61),
    new Uint8Array(56).fill(0x62),
    new Uint8Array(63).fill(0x63),
    new Uint8Array(64).fill(0x64),
    new Uint8Array(65).fill(0x65),
    new Uint8Array(crypto.randomBytes(65537)),
  ];
  for (const input of cases) {
    const expected = crypto.createHash("md5").update(input).digest("hex");
    assert.equal(md5(input), expected, `mismatch for len=${input.length}`);
  }
});

test("parsePartitionTable and classifyLayout handle compiled tables & synthetic layouts", () => {
  const standaloneBytes = new Uint8Array(fs.readFileSync(path.join(FIRMWARE_DIR, "partitions_standalone.bin")));
  const standaloneParsed = parsePartitionTable(standaloneBytes);
  const standaloneLayout = classifyLayout(standaloneParsed);
  assert.equal(standaloneLayout.id, "standalone");
  assert.equal(standaloneLayout.canUpdateXtypeOnly, true);
  assert.equal(standaloneLayout.xtypeUpdateOffset, 0x10000);
  assert.equal(standaloneLayout.nvsPreserved5Pages, false);
  assert.equal(standaloneLayout.isDual, false);
  assert.deepEqual(
    { address: dualBootBlankSegment(standaloneParsed).address, size: dualBootBlankSegment(standaloneParsed).size },
    { address: 0xd000, size: 0x3000 }
  );

  const dualBytes = new Uint8Array(fs.readFileSync(path.join(FIRMWARE_DIR, "partitions_dual.bin")));
  const dualParsed = parsePartitionTable(dualBytes);
  const dualLayout = classifyLayout(dualParsed);
  assert.equal(dualLayout.id, "dual");
  assert.equal(dualLayout.canUpdateXtypeOnly, true);
  assert.equal(dualLayout.xtypeUpdateOffset, 0x10000);
  assert.equal(dualLayout.nvsPreserved5Pages, true);
  assert.equal(dualLayout.isDual, true);
  assert.deepEqual(
    { address: dualBootBlankSegment(dualParsed).address, size: dualBootBlankSegment(dualParsed).size },
    { address: 0xe000, size: 0x2000 }
  );

  const launcherTable = makeTable([
    { label: "nvs", type: 1, subtype: 0x02, offset: 0x9000, size: 0x4000 },
    { label: "test", type: 0, subtype: 0x20, offset: 0x10000, size: 0x100000 },
    { label: "app0", type: 0, subtype: 0x10, offset: 0x650000, size: 0x640000 },
  ]);
  const launcherParsed = parsePartitionTable(launcherTable);
  const launcherLayout = classifyLayout(launcherParsed);
  assert.equal(launcherLayout.id, "launcher");
  assert.equal(launcherLayout.canUpdateXtypeOnly, true);
  assert.equal(launcherLayout.xtypeUpdateOffset, 0x650000);
  assert.equal(dualBootBlankSegment(launcherParsed).address, 0xd000);

  const stockX4ProTable = makeTable([
    { label: "nvs", type: 1, subtype: 0x02, offset: 0x9000, size: 0x5000 },
    { label: "otadata", type: 1, subtype: 0x00, offset: 0xe000, size: 0x2000 },
    { label: "app0", type: 0, subtype: 0x10, offset: 0x10000, size: 0x7e0000 },
    { label: "app1", type: 0, subtype: 0x11, offset: 0x7f0000, size: 0x7e0000 },
  ]);
  const proParsed = parsePartitionTable(stockX4ProTable);
  const proLayout = classifyLayout(proParsed);
  assert.equal(proLayout.id, "stock_x4pro");
  assert.equal(proLayout.canUpdateXtypeOnly, false);
  assert.equal(proLayout.nvsPreserved5Pages, true);
  assert.deepEqual(
    { address: dualBootBlankSegment(proParsed).address, size: dualBootBlankSegment(proParsed).size },
    { address: 0xe000, size: 0x2000 }
  );

  const emptyParsed = parsePartitionTable(new Uint8Array(64).fill(0xff));
  assert.equal(classifyLayout(emptyParsed).id, "unknown");

  const stockX3Table = makeTable([
    { label: "nvs", type: 1, subtype: 0x02, offset: 0x9000, size: 0x5000 },
    { label: "otadata", type: 1, subtype: 0x00, offset: 0xe000, size: 0x2000 },
    { label: "app0", type: 0, subtype: 0x10, offset: 0x10000, size: 0x770000 },
    { label: "app1", type: 0, subtype: 0x11, offset: 0x780000, size: 0x770000 },
  ]);
  const x3Parsed = parsePartitionTable(stockX3Table);
  const x3Layout = classifyLayout(x3Parsed);
  assert.equal(x3Layout.id, "stock_x3");
  assert.equal(x3Layout.canUpdateXtypeOnly, true);
  assert.equal(x3Layout.xtypeUpdateOffset, 0x780000);
  assert.equal(x3Layout.xtypeSlotSize, X3_STOCK_SLOT_BYTES);
  assert.equal(x3Layout.isDual, true);
});

test("crc32 & buildOta1BootRecord match ESP-IDF otadata selection for stock X3", () => {
  const mkRec = (seq, state = 0xffffffff) => {
    const rec = new Uint8Array(32).fill(0xff);
    const view = new DataView(rec.buffer);
    view.setUint32(0, seq, true);
    view.setUint32(24, state, true);
    view.setUint32(28, crc32(rec.subarray(0, 4), 0xffffffff), true);
    return rec;
  };
  assert.equal(crc32(new TextEncoder().encode("123456789")), 0xcbf43926);

  const blank = new Uint8Array(0x2000).fill(0xff);
  const fromBlank = buildOta1BootRecord(blank);
  assert.equal(fromBlank.skip, false);
  assert.equal(fromBlank.address, 0xe000);
  assert.equal(fromBlank.seq, 2);

  // Active ota_0 (seq=1) in sector 0 -> writes seq=2 into inactive sector 1 (0xf000)
  const ota0Sec0 = new Uint8Array(0x2000).fill(0xff);
  ota0Sec0.set(mkRec(1), 0x0000);
  const fromOta0Sec0 = buildOta1BootRecord(ota0Sec0);
  assert.equal(fromOta0Sec0.skip, false);
  assert.equal(fromOta0Sec0.address, 0xf000);
  assert.equal(fromOta0Sec0.seq, 2);

  // Active ota_1 (seq=2) -> skip
  const ota1Active = new Uint8Array(0x2000).fill(0xff);
  ota1Active.set(mkRec(1), 0x0000);
  ota1Active.set(mkRec(2), 0x1000);
  const fromOta1 = buildOta1BootRecord(ota1Active);
  assert.equal(fromOta1.skip, true);
  assert.equal(fromOta1.activeSeq, 2);

  // Active ota_0 (seq=3) in sector 1 -> writes seq=4 into inactive sector 0 (0xe000)
  const ota0Sec1 = new Uint8Array(0x2000).fill(0xff);
  ota0Sec1.set(mkRec(2), 0x0000);
  ota0Sec1.set(mkRec(3), 0x1000);
  const fromOta0Sec1 = buildOta1BootRecord(ota0Sec1);
  assert.equal(fromOta0Sec1.skip, false);
  assert.equal(fromOta0Sec1.address, 0xe000);
  assert.equal(fromOta0Sec1.seq, 4);

  const stockX3Parsed = parsePartitionTable(
    makeTable([
      { label: "nvs", type: 1, subtype: 0x02, offset: 0x9000, size: 0x5000 },
      { label: "otadata", type: 1, subtype: 0x00, offset: 0xe000, size: 0x2000 },
      { label: "app0", type: 0, subtype: 0x10, offset: 0x10000, size: 0x770000 },
      { label: "app1", type: 0, subtype: 0x11, offset: 0x780000, size: 0x770000 },
    ])
  );
  const x3App = makeFakeApp();
  const x3DualPlan = buildFlashPlan("x3_stock_dual", stockX3Parsed, { xtype: x3App, otadataCurrent: ota0Sec0 });
  assert.deepEqual(
    x3DualPlan.map((s) => [s.address, s.data.length]),
    [
      [0x780000, x3App.length],
      [0xf000, 32],
    ]
  );
  const x3UpdatePlan = buildFlashPlan("update_xtype", stockX3Parsed, { xtype: x3App });
  assert.deepEqual(
    x3UpdatePlan.map((s) => s.address),
    [0x780000]
  );
  const x3ResetSkip = buildFlashPlan("reset_otadata", stockX3Parsed, { otadataCurrent: ota1Active });
  assert.equal(x3ResetSkip.length, 0);
  const x3ResetWrite = buildFlashPlan("reset_otadata", stockX3Parsed, { otadataCurrent: ota0Sec0 });
  assert.deepEqual(
    x3ResetWrite.map((s) => [s.address, s.data.length]),
    [[0xf000, 32]]
  );
});

test("validateAppImage & buildFlashPlan enforce safety rules", () => {
  assert.throws(() => validateAppImage(makeFakeApp(64, 0x00, 0xabcd5432)), /0xE9/);
  assert.throws(() => validateAppImage(makeFakeApp(64, 0xe9, 0x12345678)), /0xABCD5432/);
  assert.throws(() => validateAppImage(makeFakeApp(APP_SLOT_BYTES + 1)), /exceeding/);
  assert.throws(() => validateBootloaderImage(new Uint8Array(0x8001).fill(0xe9)), /0x8000/);

  const images = {
    bootloader: new Uint8Array(fs.readFileSync(path.join(FIRMWARE_DIR, "x4/bootloader.bin"))),
    partitionsStandalone: new Uint8Array(fs.readFileSync(path.join(FIRMWARE_DIR, "partitions_standalone.bin"))),
    partitionsDual: new Uint8Array(fs.readFileSync(path.join(FIRMWARE_DIR, "partitions_dual.bin"))),
    xtype: makeFakeApp(),
    crosspoint: makeFakeApp(),
  };

  const standaloneParsed = parsePartitionTable(images.partitionsStandalone);
  const dualParsed = parsePartitionTable(images.partitionsDual);

  const dualFromStandalone = buildFlashPlan("dual", standaloneParsed, images);
  assert.deepEqual(
    dualFromStandalone.map((s) => [s.address, s.data.length]),
    [
      [0x0, images.bootloader.length],
      [0x8000, images.partitionsStandalone.length],
      [0xd000, 0x3000],
      [0x10000, images.xtype.length],
      [0x650000, images.crosspoint.length],
    ]
  );

  const stockX3Parsed = parsePartitionTable(
    makeTable([
      { label: "nvs", type: 1, subtype: 0x02, offset: 0x9000, size: 0x5000 },
      { label: "otadata", type: 1, subtype: 0x00, offset: 0xe000, size: 0x2000 },
      { label: "app0", type: 0, subtype: 0x10, offset: 0x10000, size: 0x770000 },
      { label: "app1", type: 0, subtype: 0x11, offset: 0x780000, size: 0x770000 },
    ])
  );
  const dualFromStockX3 = buildFlashPlan("dual", stockX3Parsed, images);
  assert.deepEqual(
    dualFromStockX3.map((s) => [s.address, s.data.length]),
    [
      [0x0, images.bootloader.length],
      [0x8000, images.partitionsDual.length],
      [0xe000, 0x2000],
      [0x10000, images.xtype.length],
      [0x650000, images.crosspoint.length],
    ]
  );

  const dualFromDual = buildFlashPlan("dual", dualParsed, images);
  assert.equal(dualFromDual[2].address, 0xe000);
  assert.equal(dualFromDual[2].data.length, 0x2000);

  const standalonePlan = buildFlashPlan("standalone", dualParsed, images);
  assert.deepEqual(
    standalonePlan.map((s) => s.address),
    [0x0, 0x8000, 0x10000]
  );

  assert.throws(() => buildFlashPlan("update_xtype", parsePartitionTable(new Uint8Array(32).fill(0xff)), images));
  assert.throws(() => buildFlashPlan("reset_otadata", standaloneParsed, images));
  const resetPlan = buildFlashPlan("reset_otadata", dualParsed, images);
  assert.equal(resetPlan[0].address, 0xe000);
  assert.equal(resetPlan[0].data.length, 0x2000);
});

test("manifest.json entries exist and match SHA-256 and image headers for x3, x4, x4c, and x4pro", () => {
  const manifest = JSON.parse(fs.readFileSync(path.join(FIRMWARE_DIR, "manifest.json"), "utf8"));
  assert.match(manifest.version || "", /^v\d{4}\.\d{2}\.\d{2}$/, "missing top-level calver version");
  assert.match(manifest.updatedDate || "", /^\d{4}-\d{2}-\d{2}$/, "missing top-level updatedDate");
  for (const devId of ["x3", "x4", "x4c", "x4pro"]) {
    const dev = manifest.devices[devId];
    assert.ok(dev, `missing device ${devId}`);
    assert.ok(dev.version && dev.version.length > 0, `${devId} missing version`);
    assert.match(dev.updatedDate || "", /^\d{4}-\d{2}-\d{2}$/, `${devId} missing updatedDate`);
    assert.ok(dev.crosspointVersion && dev.crosspointVersion.length > 0, `${devId} missing crosspointVersion`);
    assert.match(dev.crosspointUpdatedDate || "", /^\d{4}-\d{2}-\d{2}$/, `${devId} missing crosspointUpdatedDate`);
    for (const reqKey of ["bootloader", "partitions_standalone", "partitions_dual", "xtype", "crosspoint"]) {
      assert.ok(dev.files[reqKey], `${devId} missing ${reqKey}`);
    }
    for (const [key, info] of Object.entries(dev.files)) {
      const full = path.join(__dirname, info.path);
      const data = new Uint8Array(fs.readFileSync(full));
      assert.equal(data.length, info.size, `${devId}.${key} size mismatch`);
      const sha = crypto.createHash("sha256").update(data).digest("hex");
      assert.equal(sha, info.sha256, `${devId}.${key} sha256 mismatch`);
      assert.ok(info.version && info.version.length > 0, `${devId}.${key} missing version`);
      assert.match(info.updatedDate || "", /^\d{4}-\d{2}-\d{2}$/, `${devId}.${key} missing updatedDate`);
      assert.ok(info.updatedAt && info.updatedAt.length > 0, `${devId}.${key} missing updatedAt`);
      if (key === "bootloader") validateBootloaderImage(data);
      if (key === "xtype" || key === "crosspoint") validateAppImage(data, APP_SLOT_BYTES, `${devId}.${key}`);
    }
  }
});

test("index.html direct-download .bin links exist and match manifest.json", () => {
  const html = fs.readFileSync(path.join(__dirname, "index.html"), "utf8");
  assert.ok(html.includes("Xteink X4 v1 (USB-C)"), "missing Xteink X4 v1 (USB-C) label in web/index.html");
  assert.ok(html.includes('Xteink X4 v2 ("Classic")'), 'missing Xteink X4 v2 ("Classic") label in web/index.html');
  assert.ok(html.includes("Beta. Not device tested."), "missing Beta. Not device tested. badge in web/index.html");
  assert.ok(html.includes('id="tab-x4c"'), "missing #tab-x4c device tab in web/index.html");
  assert.ok(html.includes('id="emu-tab-x4c"'), "missing #emu-tab-x4c emulator tab in web/index.html");
  for (const id of ["tab-ver-x3", "tab-ver-x4", "tab-ver-x4c", "tab-ver-x4pro", "emu-ver-x3", "emu-ver-x4", "emu-ver-x4c", "emu-ver-x4pro", "dual-versions", "standalone-versions"]) {
    assert.ok(html.includes(`id="${id}"`), `missing #${id} version element in web/index.html`);
  }
  const startIdx = html.search(/<details\b[^>]*id="direct-downloads"[^>]*>/);
  assert.ok(startIdx >= 0, "missing #direct-downloads accordion in web/index.html");
  const openTagMatch = /<details\b[^>]*id="direct-downloads"[^>]*>/.exec(html.slice(startIdx));
  assert.ok(openTagMatch && !/\bopen\b/.test(openTagMatch[0]), "#direct-downloads must be collapsed by default");
  const endIdx = html.indexOf('id="view-emulator"', startIdx);
  assert.ok(endIdx > startIdx, "missing #view-emulator after #direct-downloads");
  const sectionHtml = html.slice(startIdx, endIdx);

  const manifest = JSON.parse(fs.readFileSync(path.join(FIRMWARE_DIR, "manifest.json"), "utf8"));

  const hrefRe = /<a\b[^>]*href="\.\/(firmware\/[^"]+\.bin)"[^>]*>/g;
  const hrefs = [];
  for (const m of sectionHtml.matchAll(hrefRe)) {
    hrefs.push(m[1]);
  }
  assert.ok(hrefs.length >= 13, `expected at least 13 .bin download links, got ${hrefs.length}`);

  for (const relPath of hrefs) {
    const full = path.join(__dirname, relPath);
    assert.ok(fs.existsSync(full), `direct download target missing: ${relPath}`);
    assert.ok(fs.statSync(full).size > 0, `direct download target empty: ${relPath}`);
  }

  const cardRe = /<article\b[^>]*data-dl-device="([^"]+)"[^>]*data-dl-key="([^"]+)"[^>]*>[\s\S]*?<\/article>/g;
  const cards = [...sectionHtml.matchAll(cardRe)];
  assert.ok(cards.length >= 13, `expected at least 13 download cards with manifest keys, got ${cards.length}`);

  for (const m of cards) {
    const devId = m[1];
    const key = m[2];
    const entry = manifest.devices?.[devId]?.files?.[key];
    assert.ok(entry, `manifest missing devices.${devId}.files.${key}`);
    const linkMatch = /href="\.\/(firmware\/[^"]+\.bin)"/.exec(m[0]);
    assert.ok(linkMatch, `card ${devId}.${key} missing .bin href`);
    assert.equal(linkMatch[1], entry.path, `card ${devId}.${key} href mismatch`);
  }
});

function slipEncode(payload) {
  const out = [0xc0];
  for (let i = 0; i < payload.length; i++) {
    const b = payload[i];
    if (b === 0xc0) out.push(0xdb, 0xdc);
    else if (b === 0xdb) out.push(0xdb, 0xdd);
    else out.push(b);
  }
  out.push(0xc0);
  return new Uint8Array(out);
}

function makeSlipDecoder(onFrame) {
  let frame = null;
  let escaping = false;
  return (chunk) => {
    for (let i = 0; i < chunk.length; i++) {
      const b = chunk[i];
      if (frame === null) {
        if (b === 0xc0) frame = [];
      } else if (escaping) {
        escaping = false;
        if (b === 0xdc) frame.push(0xc0);
        else if (b === 0xdd) frame.push(0xdb);
      } else if (b === 0xdb) {
        escaping = true;
      } else if (b === 0xc0) {
        onFrame(new Uint8Array(frame));
        frame = null;
      } else {
        frame.push(b);
      }
    }
  };
}

function createMockStubPort(flash, opts = {}) {
  let rxController = null;
  let closed = false;
  let activeRead = null;
  const readCmdCalls = [];
  const acks = [];
  const state = { openOptions: null, open: false, corruptDigest: Boolean(opts.corruptDigest) };

  function pushUsbFrames(rawBytes) {
    for (let off = 0; off < rawBytes.length; off += 64) {
      const slice = rawBytes.subarray(off, Math.min(rawBytes.length, off + 64));
      if (!closed && rxController) rxController.enqueue(slice);
    }
  }

  function startReadTransfer(offset, size, blockSize, maxInFlight) {
    const target = flash.subarray(offset, offset + size);
    const respHdr = new Uint8Array(10);
    respHdr[0] = 0x01;
    respHdr[1] = 0xd2;
    respHdr[2] = 0x02;
    activeRead = {
      offset,
      size,
      blockSize,
      maxInFlight,
      target,
      sent: 0,
      acked: 0,
      digestSent: false,
    };
    pushUsbFrames(slipEncode(respHdr));
    pumpReadTransfer();
  }

  function pumpReadTransfer() {
    if (!activeRead) return;
    while (activeRead.sent < activeRead.size && activeRead.sent - activeRead.acked < activeRead.maxInFlight * activeRead.blockSize) {
      const len = Math.min(activeRead.blockSize, activeRead.size - activeRead.sent);
      const pkt = activeRead.target.subarray(activeRead.sent, activeRead.sent + len);
      activeRead.sent += len;
      pushUsbFrames(slipEncode(pkt));
    }
    if (!activeRead.digestSent && activeRead.acked >= activeRead.size) {
      activeRead.digestSent = true;
      const digest = new Uint8Array(crypto.createHash("md5").update(activeRead.target).digest());
      if (state.corruptDigest) digest[0] ^= 0xff;
      pushUsbFrames(slipEncode(digest));
      activeRead = null;
    }
  }

  const decodeHostFrame = makeSlipDecoder((frame) => {
    if (activeRead && frame.length === 4) {
      const ack = new DataView(frame.buffer, frame.byteOffset, frame.byteLength).getUint32(0, true);
      acks.push(ack);
      activeRead.acked = ack;
      pumpReadTransfer();
      return;
    }
    if (frame.length >= 24 && frame[0] === 0x00 && frame[1] === 0xd2) {
      const dv = new DataView(frame.buffer, frame.byteOffset, frame.byteLength);
      const offset = dv.getUint32(8, true);
      const size = dv.getUint32(12, true);
      const blockSize = dv.getUint32(16, true);
      const maxInFlight = dv.getUint32(20, true);
      readCmdCalls.push({ offset, size, blockSize, maxInFlight });
      setTimeout(() => startReadTransfer(offset, size, blockSize, maxInFlight), 2);
    }
  });

  const readable = new ReadableStream({
    start(controller) {
      rxController = controller;
    },
    cancel() {
      closed = true;
    },
  });

  const writable = new WritableStream({
    write(chunk) {
      decodeHostFrame(chunk);
    },
  });

  const port = {
    getInfo: () => ({ usbVendorId: 0x303a, usbProductId: 0x1001 }),
    async open(options) {
      state.openOptions = options;
      state.open = true;
    },
    async close() {
      closed = true;
      state.open = false;
      try {
        rxController?.close();
      } catch (_) {
        // already closed/cancelled
      }
    },
    async setSignals() {},
    readable,
    writable,
  };

  return { port, state, readCmdCalls, acks };
}

test("esptool-js Transport + ESPLoader.readFlash uses 64 KiB buffer, maxInFlight=4, ACKs, and MD5 digest", async () => {
  const flash = new Uint8Array(0x14000).fill(0xff);
  for (let i = 0; i < flash.length; i++) {
    flash[i] = i % 251;
  }
  // Inject raw SLIP control bytes (0xC0, 0xDB) inside read regions across 64-byte USB chunks
  flash.set([0xc0, 0xdb, 0xdc, 0xdd, 0xc0, 0xdb], 0x803e);
  flash.set([0xc0, 0xdb, 0xaa, 0x50, 0xc0], 0xeffe);

  const mock = createMockStubPort(flash);
  const transport = new Transport(mock.port, false);
  const terminal = { clean() {}, writeLine() {}, write() {} };
  const loader = new ESPLoader({ transport, baudrate: 115200, romBaudrate: 115200, terminal });
  loader.FLASH_READ_TIMEOUT = 2000;

  await transport.connect(115200);
  void transport.readLoop();

  try {
    assert.equal(mock.state.openOptions.bufferSize, 65536);

    const tableBytes = await loader.readFlash(0x8000, 0xc00);
    assert.deepEqual(tableBytes, flash.subarray(0x8000, 0x8000 + 0xc00));
    assert.equal(transport.inWaiting(), 0);
    assert.deepEqual(mock.readCmdCalls[0], {
      offset: 0x8000,
      size: 0xc00,
      blockSize: 4096,
      maxInFlight: 4,
    });
    assert.deepEqual(mock.acks, [0xc00]);

    const otadataBytes = await loader.readFlash(0xe000, 0x2000);
    assert.deepEqual(otadataBytes, flash.subarray(0xe000, 0xe000 + 0x2000));
    assert.equal(transport.inWaiting(), 0);
    assert.deepEqual(mock.acks, [0xc00, 0x1000, 0x2000]);

    mock.state.corruptDigest = true;
    await assert.rejects(() => loader.readFlash(0x8000, 0xc00), /Digest mismatch/);
  } finally {
    await transport.disconnect();
  }
});
