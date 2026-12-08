import { ESPLoader, Transport } from "./vendor/esptool-js.bundle.js";
import { md5 } from "./md5.js";
import {
  buildFlashPlan,
  classifyLayout,
  ESP32C3_EXPECTED_FLASH_SIZE,
  parsePartitionTable,
} from "./partitions.js";

const DEVICES = {
  x3: { id: "x3", label: "Xteink X3", chip: "ESP32-C3", hasCrosspointDual: true },
  x4: { id: "x4", label: "Xteink X4 v1 (USB-C)", chip: "ESP32-C3", hasCrosspointDual: true },
  x4c: { id: "x4c", label: 'Xteink X4 v2 ("Classic")', chip: "ESP32-S3", hasCrosspointDual: true, beta: true },
  x4pro: { id: "x4pro", label: "Xteink X4 Pro", chip: "ESP32-S3", hasCrosspointDual: true },
};

const state = {
  device: "x4",
  mode: "dual",
  manifest: null,
  busy: false,
  port: null,
  transport: null,
  esploader: null,
  connectedChip: null,
  connectedDeviceId: null,
  connectedDesc: "",
  flashSize: "",
  mac: "",
  parsedTable: null,
  layout: null,
  otadataBytes: null,
  localXtype: null,
  localCrosspoint: null,
};

const $ = (id) => document.getElementById(id);

function appendLog(text) {
  const out = $("log-output");
  out.textContent += text;
  if (out.textContent.length > 60000) {
    out.textContent = out.textContent.slice(-45000);
  }
  out.scrollTop = out.scrollHeight;
}

function logLine(line) {
  appendLog(`${line}\n`);
}

function formatMB(bytes) {
  return `${(bytes / (1024 * 1024)).toFixed(2)} MB`;
}

function formatDlSize(bytes) {
  if (bytes < 100 * 1024) {
    return `${(bytes / 1024).toFixed(1)} KB`;
  }
  return formatMB(bytes);
}

const MONTH_NAMES = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];

function formatDate(dateStr) {
  if (!dateStr) return "";
  const parts = String(dateStr).split("-");
  if (parts.length !== 3) return String(dateStr);
  const year = Number(parts[0]);
  const month = Number(parts[1]);
  const day = Number(parts[2]);
  if (!year || month < 1 || month > 12 || !day) return String(dateStr);
  return `${MONTH_NAMES[month - 1]} ${day}, ${year}`;
}

function updateDeviceVersions() {
  for (const devId of Object.keys(DEVICES)) {
    const dev = state.manifest?.devices?.[devId];
    const ver = dev?.version;
    const dateStr = dev?.updatedDate ? formatDate(dev.updatedDate) : "";
    const text = ver
      ? `XType ${ver}${dateStr ? ` · Updated ${dateStr}` : ""}`
      : "Version unavailable until manifest loads";
    for (const prefix of ["tab-ver-", "emu-ver-"]) {
      const el = $(`${prefix}${devId}`);
      if (el) el.textContent = text;
    }
  }
}

function updateDirectDownloads() {
  for (const card of document.querySelectorAll("[data-dl-device][data-dl-key]")) {
    const devId = card.dataset.dlDevice;
    const key = card.dataset.dlKey;
    const meta = card.querySelector(".dl-meta");
    const badges = card.querySelector(".dl-badges");
    if (!meta) continue;
    const info = state.manifest?.devices?.[devId]?.files?.[key];
    if (badges) {
      let verBadge = badges.querySelector(".badge-ver");
      if (info?.version) {
        if (!verBadge) {
          verBadge = document.createElement("span");
          verBadge.className = "badge badge-ver";
          badges.prepend(verBadge);
        }
        verBadge.textContent = info.version;
      } else if (verBadge) {
        verBadge.remove();
      }
    }
    if (!info) {
      meta.textContent = "Version, size & SHA-256 unavailable until manifest loads";
      meta.removeAttribute("title");
      continue;
    }
    const verPart = info.version ? `${info.version} · ` : "";
    const datePart = info.updatedDate ? `Updated ${formatDate(info.updatedDate)} · ` : "";
    meta.textContent = `${verPart}${datePart}${formatDlSize(info.size)} (${info.size.toLocaleString()} bytes) · sha256: ${info.sha256.slice(0, 12)}…`;
    meta.title = [
      info.version ? `Version: ${info.version}` : "",
      info.updatedAt ? `Updated: ${info.updatedAt}` : "",
      `SHA-256: ${info.sha256}`,
    ]
      .filter(Boolean)
      .join(" · ");
  }
}

function sha256Hex(bytes) {
  const slice = bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength);
  return crypto.subtle.digest("SHA-256", slice).then((buf) => {
    const view = new Uint8Array(buf);
    let hex = "";
    for (let i = 0; i < view.length; i++) {
      hex += view[i].toString(16).padStart(2, "0");
    }
    return hex;
  });
}

function setBanner(id, message) {
  const el = $(id);
  if (!message) {
    el.classList.add("hidden");
    el.textContent = "";
  } else {
    el.textContent = message;
    el.classList.remove("hidden");
  }
}

function clearFeedback() {
  setBanner("status-ok", "");
  setBanner("status-err", "");
}

function setProgress(active, label = "", pct = 0, detail = "") {
  const wrap = $("progress-wrap");
  if (!active) {
    wrap.classList.add("hidden");
    return;
  }
  wrap.classList.remove("hidden");
  $("progress-label").textContent = label;
  const clamped = Math.max(0, Math.min(100, Math.round(pct)));
  $("progress-pct").textContent = `${clamped}%`;
  $("progress-fill").style.width = `${clamped}%`;
  $("progress-detail").textContent = detail;
}

function updateSizes() {
  const devManifest = state.manifest?.devices?.[state.device];
  if (!devManifest?.files) {
    $("dual-versions").textContent = "Versions unavailable until manifest loads";
    $("standalone-versions").textContent = "Version unavailable until manifest loads";
    $("dual-size").textContent = "Sizes unavailable until manifest loads";
    $("standalone-size").textContent = "Sizes unavailable until manifest loads";
    return;
  }
  const f = devManifest.files;
  const xtypeVer = f.xtype.version || devManifest.version || "";
  const xtypeDate = f.xtype.updatedDate ? formatDate(f.xtype.updatedDate) : "";
  const cpVer = f.crosspoint.version || devManifest.crosspointVersion || "";
  const cpDate = f.crosspoint.updatedDate ? formatDate(f.crosspoint.updatedDate) : "";

  $("standalone-versions").textContent = state.localXtype
    ? `Local XType: ${state.localXtype.name}`
    : `XType ${xtypeVer}${xtypeDate ? ` · Updated ${xtypeDate}` : ""}`;

  const xtypeDualLabel = state.localXtype
    ? `Local XType (${state.localXtype.name})`
    : `XType ${xtypeVer}${xtypeDate ? ` (${xtypeDate})` : ""}`;
  const cpDualLabel = state.localCrosspoint
    ? `Local CrossPoint (${state.localCrosspoint.name})`
    : `CrossPoint ${cpVer}${cpDate ? ` (${cpDate})` : ""}`;
  $("dual-versions").textContent = `${xtypeDualLabel} · ${cpDualLabel}`;

  const xtypeSize = state.localXtype ? state.localXtype.bytes.length : f.xtype.size;
  const standaloneTotal = f.bootloader.size + f.partitions_standalone.size + xtypeSize;
  $("standalone-size").textContent = `${DEVICES[state.device].label} download: ${formatMB(standaloneTotal)}`;

  const cpSize = state.localCrosspoint ? state.localCrosspoint.bytes.length : f.crosspoint.size;
  const dualTotal = f.bootloader.size + f.partitions_dual.size + xtypeSize + cpSize;
  $("dual-size").textContent =
    `${DEVICES[state.device].label} download: ${formatMB(dualTotal)} ` +
    `(XType ${formatMB(xtypeSize)} + CrossPoint ${formatMB(cpSize)})`;
}

function safetyAssessment() {
  if (!state.esploader) return { ok: false, text: "Not connected" };
  const expected = DEVICES[state.device];
  if (!state.connectedDeviceId) {
    return {
      ok: false,
      text: `Unsupported chip (${state.connectedChip || "unknown"}) — only X3 / X4 v1 (USB-C) (ESP32-C3) and X4 v2 ("Classic") / X4 Pro (ESP32-S3) are supported.`,
    };
  }
  if (state.connectedChip !== expected.chip) {
    return {
      ok: false,
      text: `Device mismatch: connected board is ${DEVICES[state.connectedDeviceId].label} (${state.connectedChip}), but ${expected.label} is selected above.`,
    };
  }
  if (state.flashSize !== ESP32C3_EXPECTED_FLASH_SIZE) {
    return {
      ok: false,
      text: `Unexpected flash size (${state.flashSize || "unknown"}); expected ${ESP32C3_EXPECTED_FLASH_SIZE}.`,
    };
  }
  const layoutId = state.layout?.id;
  if (state.device === "x3" && layoutId === "launcher") {
    return {
      ok: false,
      text: "Device mismatch: partition table matches Xteink X4 v1 (USB-C) (Launcher-X4), but Xteink X3 is selected above.",
    };
  }
  if (state.device === "x4" && layoutId === "stock_x3") {
    return {
      ok: false,
      text: "Device mismatch: partition table matches stock Xteink X3, but Xteink X4 v1 (USB-C) is selected above.",
    };
  }
  if (state.connectedChip === "ESP32-C3" && layoutId !== "stock_x3" && layoutId !== "launcher") {
    return {
      ok: true,
      text: `Ready — ${expected.label} (${state.connectedChip}, ${state.flashSize} — confirm X3 vs X4 v1 (USB-C) tab above)`,
    };
  }
  if (state.connectedChip === "ESP32-S3") {
    return {
      ok: true,
      text: `Ready — ${expected.label} (${state.connectedChip}, ${state.flashSize} — confirm X4 v2 ("Classic") vs X4 Pro tab above)`,
    };
  }
  return { ok: true, text: `Ready — ${expected.label} (${state.connectedChip}, ${state.flashSize})` };
}

function updateUI() {
  const isX3 = state.device === "x3";
  const isX4 = state.device === "x4";
  const isX4c = state.device === "x4c";
  const isPro = state.device === "x4pro";
  $("tab-x3").classList.toggle("selected", isX3);
  $("tab-x3").setAttribute("aria-selected", String(isX3));
  $("tab-x4").classList.toggle("selected", isX4);
  $("tab-x4").setAttribute("aria-selected", String(isX4));
  $("tab-x4c").classList.toggle("selected", isX4c);
  $("tab-x4c").setAttribute("aria-selected", String(isX4c));
  $("tab-x4pro").classList.toggle("selected", isPro);
  $("tab-x4pro").setAttribute("aria-selected", String(isPro));
  $("x3-notice").classList.toggle("hidden", !isX3);
  $("x4c-notice").classList.toggle("hidden", !isX4c);
  $("x4pro-notice").classList.toggle("hidden", !isPro);

  $("mode-dual").classList.toggle("selected", state.mode === "dual");
  $("mode-standalone").classList.toggle("selected", state.mode === "standalone");

  for (const el of document.querySelectorAll(".device-tab, .mode-card")) {
    el.disabled = state.busy;
  }

  updateDeviceVersions();
  updateSizes();
  updateDirectDownloads();

  const devLabel = DEVICES[state.device].label;
  $("btn-flash").textContent =
    state.mode === "dual"
      ? `Flash ${devLabel}: Dual Boot (XType + CrossPoint)`
      : `Flash ${devLabel}: XType Only`;

  const connected = Boolean(state.esploader);
  const serialSupported = "serial" in navigator;
  $("btn-connect").disabled = state.busy || !serialSupported || connected;
  $("btn-connect-all").disabled = state.busy || !serialSupported || connected;
  $("btn-disconnect").classList.toggle("hidden", !connected);
  $("btn-disconnect").disabled = state.busy;

  const safety = safetyAssessment();
  const manifestReady = Boolean(state.manifest?.devices?.[state.device]);
  const hasLocalForMode = Boolean(state.localXtype && (state.mode !== "dual" || state.localCrosspoint));
  const canFlash = !state.busy && connected && safety.ok && (manifestReady || hasLocalForMode);

  $("btn-flash").disabled = !canFlash;
  $("btn-backup").disabled = state.busy || !connected || !state.connectedDeviceId;
  $("btn-update-xtype").disabled =
    state.busy || !connected || !safety.ok || !manifestReady || !state.layout?.canUpdateXtypeOnly;
  $("btn-force-xtype").disabled =
    state.busy || !connected || !safety.ok || !state.layout?.isDual;

  const hasLocal = Boolean(state.localXtype || state.localCrosspoint);
  $("btn-clear-local").classList.toggle("hidden", !hasLocal);

  const badge = $("connection-badge");
  const info = $("device-info");
  if (!connected) {
    badge.textContent = "Not connected";
    badge.className = "badge";
    info.classList.add("hidden");
  } else {
    badge.textContent = safety.ok ? `${devLabel} connected` : "Check device warning";
    badge.className = safety.ok ? "badge badge-ok" : "badge badge-err";
    info.classList.remove("hidden");
    $("info-chip").textContent = state.connectedDesc || state.connectedChip || "Unknown";
    $("info-flash").textContent = `${state.flashSize || "?"} · ${state.mac || "MAC unknown"}`;
    $("info-layout").textContent = state.layout
      ? `${state.layout.label} (NVS ${Math.round(state.layout.nvsSize / 1024)} KB)`
      : "Unknown";
    $("info-safety").textContent = safety.text;
  }
}

async function fetchVerifiedBinary(entry, label) {
  setProgress(true, `Downloading ${label}…`, 0, `${formatMB(entry.size)}`);
  const res = await fetch(`./${entry.path}`, { cache: "no-store" });
  if (!res.ok) {
    throw new Error(`Failed to fetch ${entry.path} (HTTP ${res.status})`);
  }
  const bytes = new Uint8Array(await res.arrayBuffer());
  if (bytes.length !== entry.size) {
    throw new Error(`${label} size mismatch: expected ${entry.size} bytes, got ${bytes.length}`);
  }
  const digest = await sha256Hex(bytes);
  if (digest !== entry.sha256) {
    throw new Error(`${label} SHA-256 verification failed`);
  }
  logLine(`[verify] ${label}: ${bytes.length} bytes, sha256=${digest.slice(0, 16)}…`);
  return bytes;
}

async function loadImagesForMode(mode) {
  if (mode === "reset_otadata") {
    return { otadataCurrent: state.otadataBytes };
  }

  const devManifest = state.manifest?.devices?.[state.device];
  if (!devManifest?.files && !state.localXtype) {
    throw new Error("Build manifest is not loaded.");
  }
  const f = devManifest?.files;

  const images = { otadataCurrent: state.otadataBytes };
  if (mode === "dual" || mode === "standalone") {
    if (!f) throw new Error("Build manifest is not loaded.");
    images.bootloader = await fetchVerifiedBinary(f.bootloader, "bootloader");
    images.partitionsStandalone =
      mode === "standalone" ? await fetchVerifiedBinary(f.partitions_standalone, "standalone partition table") : null;
    images.partitionsDual =
      mode === "dual" ? await fetchVerifiedBinary(f.partitions_dual, "dual-boot partition table") : null;
  }

  if (state.localXtype) {
    images.xtype = state.localXtype.bytes;
    logLine(`[local] Using local XType file: ${state.localXtype.name} (${images.xtype.length} bytes)`);
  } else {
    images.xtype = await fetchVerifiedBinary(f.xtype, "XType firmware");
  }

  if (mode === "dual") {
    if (state.localCrosspoint) {
      images.crosspoint = state.localCrosspoint.bytes;
      logLine(`[local] Using local CrossPoint file: ${state.localCrosspoint.name} (${images.crosspoint.length} bytes)`);
    } else {
      images.crosspoint = await fetchVerifiedBinary(f.crosspoint, "CrossPoint firmware");
    }
  }

  return images;
}

async function disconnectDevice() {
  if (state.transport) {
    try {
      await state.transport.disconnect();
    } catch (_) {
      // ignore disconnect noise
    }
  }
  if (state.port) {
    try {
      await state.port.close();
    } catch (_) {
      // already closed by transport
    }
  }
  state.transport = null;
  state.esploader = null;
  state.port = null;
  state.connectedChip = null;
  state.connectedDeviceId = null;
  state.connectedDesc = "";
  state.flashSize = "";
  state.mac = "";
  state.parsedTable = null;
  state.layout = null;
  state.otadataBytes = null;
  updateUI();
}

async function connectDevice(useFilters) {
  clearFeedback();
  setProgress(true, "Waiting for USB serial permission…", 0, "Select your device in the browser dialog.");
  let port;
  try {
    port = useFilters
      ? await navigator.serial.requestPort({ filters: [{ usbVendorId: 0x303a }] })
      : await navigator.serial.requestPort();
  } catch (err) {
    setProgress(false);
    if (err?.name !== "NotFoundError") {
      setBanner("status-err", err?.message || String(err));
    }
    return;
  }

  state.busy = true;
  updateUI();
  await disconnectDevice();

  let capturedMac = "";
  const terminal = {
    clean() {
      $("log-output").textContent = "";
    },
    writeLine(data) {
      const m = /^MAC:\s*(.+)$/i.exec(data.trim());
      if (m) capturedMac = m[1].trim();
      appendLog(`${data}\n`);
    },
    write(data) {
      appendLog(data);
    },
  };

  try {
    setProgress(true, "Connecting to bootloader…", 5, "Holding reset lines stable at 115200 baud…");
    const transport = new Transport(port, false);
    const loader = new ESPLoader({
      transport,
      baudrate: 115200,
      romBaudrate: 115200,
      serialOptions: { bufferSize: 65536 },
      terminal,
    });
    loader.FLASH_READ_TIMEOUT = 15000;

    const chipDesc = await loader.main();
    const chipName = loader.chip?.CHIP_NAME || "";
    const flashSize = await loader.detectFlashSize();

    setProgress(true, "Reading current partition table…", 65, "Checking flash layout so settings (NVS) stay intact…");
    const tableBytes = await loader.readFlash(0x8000, 0xc00);
    const parsed = parsePartitionTable(tableBytes);
    const layout = classifyLayout(parsed);
    let otadataBytes = null;
    if (layout.id === "stock_x3") {
      setProgress(true, "Reading boot selection record…", 80, "Checking current X3 active slot in otadata…");
      otadataBytes = await loader.readFlash(0xe000, 0x2000);
    }

    state.port = port;
    state.transport = transport;
    state.esploader = loader;
    state.connectedChip = chipName;
    state.connectedDesc = chipDesc;
    state.flashSize = flashSize || "";
    state.mac = capturedMac;
    state.parsedTable = parsed;
    state.layout = layout;
    state.otadataBytes = otadataBytes;

    if (chipName === "ESP32-C3") {
      if (layout.id === "stock_x3") {
        state.connectedDeviceId = "x3";
        state.device = "x3";
      } else if (layout.id === "launcher") {
        state.connectedDeviceId = "x4";
        state.device = "x4";
      } else {
        state.device = state.device === "x3" ? "x3" : "x4";
        state.connectedDeviceId = state.device;
      }
    } else if (chipName === "ESP32-S3") {
      state.device = state.device === "x4c" ? "x4c" : "x4pro";
      state.connectedDeviceId = state.device;
    } else {
      state.connectedDeviceId = null;
    }

    logLine(`[info] Detected ${chipDesc} (${chipName}), flash=${flashSize}, layout=${layout.id}`);
    setProgress(false);
  } catch (err) {
    const errText = String(err?.message || err).replace(/\.+$/, "");
    logLine(`[error] ${errText}`);
    $("log-accordion").open = true;
    await disconnectDevice();
    setProgress(false);
    setBanner(
      "status-err",
      `Could not connect: ${errText}. Make sure the device is awake and no other serial monitor is open.`
    );
  } finally {
    state.busy = false;
    updateUI();
  }
}

async function runFlashMode(mode) {
  if (!state.esploader) return;
  clearFeedback();
  state.busy = true;
  updateUI();

  try {
    const images = await loadImagesForMode(mode);
    const plan = buildFlashPlan(mode, state.parsedTable, images);
    const totalBytes = plan.reduce((sum, seg) => sum + seg.data.length, 0);
    const segmentStarts = [];
    let acc = 0;
    for (const seg of plan) {
      segmentStarts.push(acc);
      acc += seg.data.length;
    }

    if (plan.length === 0) {
      logLine(`[flash] ${DEVICES[state.device].label} otadata already selects XType; restarting.`);
      setProgress(true, "Restarting device…", 100, "Boot record already selects XType.");
    } else {
      logLine(`[flash] Starting mode=${mode} for ${DEVICES[state.device].label} (${plan.length} region(s), ${totalBytes} bytes)`);
      setProgress(true, "Flashing over USB…", 1, `Writing ${plan.length} flash region(s)…`);

      await state.esploader.writeFlash({
        fileArray: plan.map((seg) => ({ data: seg.data, address: seg.address })),
        flashSize: "keep",
        flashMode: "keep",
        flashFreq: "keep",
        eraseAll: false,
        compress: true,
        calculateMD5Hash: md5,
        reportProgress(fileIndex, written, fileTotal) {
          const seg = plan[fileIndex];
          const segBytes = seg ? seg.data.length : fileTotal;
          const segDone = fileTotal > 0 ? Math.min(segBytes, (written / fileTotal) * segBytes) : segBytes;
          const done = segmentStarts[fileIndex] + segDone;
          const pct = totalBytes > 0 ? (100 * done) / totalBytes : 100;
          const label = seg ? `Writing ${seg.label}…` : "Writing…";
          const detail = seg
            ? `Region ${fileIndex + 1}/${plan.length} at 0x${seg.address.toString(16)} (${formatMB(written)} / ${formatMB(fileTotal)} compressed)`
            : "";
          setProgress(true, label, pct, detail);
        },
      });

      setProgress(true, "Restarting device…", 100, "All MD5 flash checksums verified.");
    }
    try {
      const usbOtg = await state.esploader.usesUsbOtg();
      if (usbOtg) {
        await state.esploader.after("hard_reset", true);
      } else {
        await state.esploader.after("custom_reset", false, "D0|R1|W100|R0|W100");
      }
    } catch (resetErr) {
      logLine(`[info] Device reset sent (${resetErr?.message || resetErr})`);
    }
    await disconnectDevice();
    setProgress(false);

    if (mode === "dual") {
      setBanner(
        "status-ok",
        `Done! Dual Boot (XType + CrossPoint) is flashed to your ${DEVICES[state.device].label} and restarting into XType. Use "Switch to CrossPoint" in XType's menu, and "Switch to XType" on CrossPoint's home screen.`
      );
    } else if (mode === "standalone") {
      setBanner(
        "status-ok",
        `Done! XType Only is flashed to your ${DEVICES[state.device].label} and restarting directly into XType.`
      );
    } else if (mode === "update_xtype") {
      setBanner("status-ok", `Done! XType was updated in place and your ${DEVICES[state.device].label} is restarting.`);
    } else if (mode === "reset_otadata") {
      setBanner("status-ok", `Done! Boot selection points to XType and your ${DEVICES[state.device].label} is restarting into XType.`);
    }
  } catch (err) {
    logLine(`[error] ${err?.message || err}`);
    $("log-accordion").open = true;
    setProgress(false);
    setBanner("status-err", `Flashing failed: ${err?.message || err}`);
  } finally {
    state.busy = false;
    updateUI();
  }
}

async function runFullBackup() {
  if (!state.esploader) return;
  clearFeedback();
  state.busy = true;
  updateUI();

  const totalSize = 16 * 1024 * 1024;
  try {
    const chunkSize = 64 * 1024;
    const data = new Uint8Array(totalSize);
    setProgress(true, "Reading 16 MB flash backup…", 0, "Do not unplug USB while reading.");
    for (let offset = 0; offset < totalSize; offset += chunkSize) {
      const len = Math.min(chunkSize, totalSize - offset);
      const chunk = await state.esploader.readFlash(offset, len, (_pkt, received) => {
        const done = offset + received;
        const pct = (100 * done) / totalSize;
        setProgress(true, "Reading 16 MB flash backup…", pct, `${formatMB(done)} / ${formatMB(totalSize)}`);
      });
      data.set(chunk, offset);
    }
    const stamp = new Date().toISOString().slice(0, 10);
    const filename = `${state.device}-flash-backup-${stamp}.bin`;
    const blob = new Blob([data], { type: "application/octet-stream" });
    const url = URL.createObjectURL(blob);
    const link = document.createElement("a");
    link.href = url;
    link.download = filename;
    document.body.appendChild(link);
    link.click();
    link.remove();
    URL.revokeObjectURL(url);
    setProgress(false);
    setBanner("status-ok", `Saved ${filename} (${formatMB(data.length)}).`);
    logLine(`[backup] Downloaded ${filename} (${data.length} bytes)`);
  } catch (err) {
    logLine(`[error] Backup failed: ${err?.message || err}`);
    $("log-accordion").open = true;
    setProgress(false);
    setBanner("status-err", `Backup failed: ${err?.message || err}`);
  } finally {
    state.busy = false;
    updateUI();
  }
}

async function loadLocalFile(input, targetKey) {
  const file = input.files?.[0];
  if (!file) {
    state[targetKey] = null;
    updateUI();
    return;
  }
  const bytes = new Uint8Array(await file.arrayBuffer());
  state[targetKey] = { name: file.name, bytes };
  updateUI();
}

async function loadManifest() {
  try {
    const res = await fetch("./firmware/manifest.json", { cache: "no-store" });
    if (!res.ok) throw new Error(`HTTP ${res.status}`);
    state.manifest = await res.json();
    const verLabel = state.manifest.version || (state.manifest.commit ? `Build ${state.manifest.commit}` : "Ready");
    const dateLabel = state.manifest.updatedDate ? ` · Updated ${formatDate(state.manifest.updatedDate)}` : "";
    $("build-badge").textContent = `${verLabel}${dateLabel}`;
    $("build-badge").title = [
      state.manifest.commit ? `Commit ${state.manifest.commit}` : "",
      state.manifest.builtAt ? `Built ${state.manifest.builtAt}` : "",
    ]
      .filter(Boolean)
      .join(" · ");
    setBanner("manifest-error", "");
  } catch (err) {
    $("build-badge").textContent = "Manifest unavailable";
    setBanner(
      "manifest-error",
      `Could not load firmware manifest (./firmware/manifest.json: ${err?.message || err}). Run scripts/build_web.sh before serving.`
    );
  }
  updateUI();
}

function initEvents() {
  if (!("serial" in navigator)) {
    $("serial-unsupported").classList.remove("hidden");
  }

  $("tab-x3").addEventListener("click", () => {
    if (state.busy) return;
    state.device = "x3";
    if (state.connectedChip === "ESP32-C3") state.connectedDeviceId = "x3";
    updateUI();
  });
  $("tab-x4").addEventListener("click", () => {
    if (state.busy) return;
    state.device = "x4";
    if (state.connectedChip === "ESP32-C3") state.connectedDeviceId = "x4";
    updateUI();
  });
  $("tab-x4c").addEventListener("click", () => {
    if (state.busy) return;
    state.device = "x4c";
    if (state.connectedChip === "ESP32-S3") state.connectedDeviceId = "x4c";
    updateUI();
  });
  $("tab-x4pro").addEventListener("click", () => {
    if (state.busy) return;
    state.device = "x4pro";
    if (state.connectedChip === "ESP32-S3") state.connectedDeviceId = "x4pro";
    updateUI();
  });

  $("mode-dual").addEventListener("click", () => {
    if (state.busy) return;
    state.mode = "dual";
    updateUI();
  });
  $("mode-standalone").addEventListener("click", () => {
    if (state.busy) return;
    state.mode = "standalone";
    updateUI();
  });

  $("btn-connect").addEventListener("click", () => connectDevice(true));
  $("btn-connect-all").addEventListener("click", () => connectDevice(false));
  $("btn-disconnect").addEventListener("click", async () => {
    await disconnectDevice();
    clearFeedback();
  });

  $("btn-flash").addEventListener("click", () => runFlashMode(state.mode));
  $("btn-update-xtype").addEventListener("click", () => runFlashMode("update_xtype"));
  $("btn-force-xtype").addEventListener("click", () => runFlashMode("reset_otadata"));
  $("btn-backup").addEventListener("click", () => runFullBackup());

  $("file-xtype").addEventListener("change", (e) => loadLocalFile(e.target, "localXtype"));
  $("file-crosspoint").addEventListener("change", (e) => loadLocalFile(e.target, "localCrosspoint"));
  $("btn-clear-local").addEventListener("click", () => {
    $("file-xtype").value = "";
    $("file-crosspoint").value = "";
    state.localXtype = null;
    state.localCrosspoint = null;
    updateUI();
  });

  $("btn-copy-log").addEventListener("click", async () => {
    try {
      await navigator.clipboard.writeText($("log-output").textContent);
      $("btn-copy-log").textContent = "Copied";
      setTimeout(() => {
        $("btn-copy-log").textContent = "Copy log";
      }, 1500);
    } catch (_) {
      // ignore clipboard errors
    }
  });

  function setDownloadFilter(filter) {
    for (const btn of document.querySelectorAll(".dl-filter-btn")) {
      const match = btn.dataset.dlFilter === filter;
      btn.classList.toggle("selected", match);
      btn.setAttribute("aria-selected", String(match));
    }
    for (const card of document.querySelectorAll("#direct-downloads .dl-card")) {
      const devs = (card.dataset.devices || "").split(/\s+/).filter(Boolean);
      card.classList.toggle("hidden", filter !== "all" && !devs.includes(filter));
    }
  }

  for (const btn of document.querySelectorAll(".dl-filter-btn")) {
    btn.addEventListener("click", () => setDownloadFilter(btn.dataset.dlFilter || "all"));
  }

  function setSiteView(view, updateHash) {
    const isEmu = view === "emulator";
    $("nav-flasher").classList.toggle("selected", !isEmu);
    $("nav-flasher").setAttribute("aria-selected", String(!isEmu));
    $("nav-emulator").classList.toggle("selected", isEmu);
    $("nav-emulator").setAttribute("aria-selected", String(isEmu));
    $("view-flasher").classList.toggle("hidden", isEmu);
    $("view-emulator").classList.toggle("hidden", !isEmu);
    document.querySelector(".page")?.classList.toggle("emu-wide", isEmu);
    if (updateHash) {
      const targetHash = isEmu ? "#emulator" : "#flasher";
      if (location.hash !== targetHash) history.replaceState(null, "", targetHash);
    }
    window.dispatchEvent(new CustomEvent("xtype-view-change", { detail: { view } }));
  }

  function openDirectDownloads() {
    const el = $("direct-downloads");
    if (el) {
      el.open = true;
      requestAnimationFrame(() => el.scrollIntoView());
    }
  }

  document.querySelector('a[href="#direct-downloads"]')?.addEventListener("click", () => {
    setSiteView("flasher", false);
    openDirectDownloads();
  });

  $("nav-flasher").addEventListener("click", () => setSiteView("flasher", true));
  $("nav-emulator").addEventListener("click", () => setSiteView("emulator", true));
  window.addEventListener("hashchange", () => {
    const isEmu = location.hash === "#emulator";
    setSiteView(isEmu ? "emulator" : "flasher", false);
    if (!isEmu && location.hash === "#direct-downloads") {
      openDirectDownloads();
    }
  });

  if (location.hash === "#emulator") {
    setSiteView("emulator", false);
  } else if (location.hash === "#direct-downloads") {
    openDirectDownloads();
  }
}

initEvents();
updateUI();
loadManifest();
