// Interactive WASM firmware emulator controller for Xteink X3, X4 v1 (USB-C), X4 v2 ("Classic") & X4 Pro.
// Lazy-loads ./emu/xtype_emu_*.js when the #emulator tab opens and caches each
// compiled WebAssembly.Module so switching devices is instant.

const STORAGE_KEY = "xtype_emu_v3";

const KEY = {
  None: 0,
  Char: 1,
  Enter: 2,
  Backspace: 3,
  Delete: 4,
  Tab: 5,
  Escape: 6,
  Left: 7,
  Right: 8,
  Up: 9,
  Down: 10,
  Home: 11,
  End: 12,
  PageUp: 13,
  PageDown: 14,
  BtnBack: 15,
  BtnBackLong: 16,
  BtnConfirm: 17,
  BtnConfirmLong: 18,
  BtnLeft: 19,
  BtnRight: 20,
  BtnUp: 21,
  BtnDown: 22,
  BtnPower: 23,
  BtnPowerLong: 24,
  BtnLight: 25,
};

const REFRESH_FAST = 0;
const REFRESH_PAGE = 1;
const REFRESH_CLEAN = 2;

const $ = (id) => document.getElementById(id);

const emu = {
  device: "x4",
  orientation: 1,
  logicalW: 800,
  logicalH: 480,
  active: false,
  booting: false,
  bridge: null,
  factories: {},
  wasms: {},
  lastState: {
    powerState: "active",
    btConnected: true,
    btName: "Demo Keyboard",
    driveSignedIn: false,
    driveWaiting: false,
    activeNote: "",
  },
};

const EMU_ARTIFACTS = {
  x3: { js: "./emu/xtype_emu_x3.js", wasm: "./emu/xtype_emu_x3.wasm", panelW: 792, panelH: 528 },
  x4: { js: "./emu/xtype_emu.js", wasm: "./emu/xtype_emu.wasm", panelW: 800, panelH: 480 },
  x4c: { js: "./emu/xtype_emu.js", wasm: "./emu/xtype_emu.wasm", panelW: 800, panelH: 480 },
  x4pro: { js: "./emu/xtype_emu_x4pro.js", wasm: "./emu/xtype_emu_x4pro.wasm", panelW: 800, panelH: 480 },
};

function wakeBridge(bridge) {
  if (bridge && !bridge.aborted && typeof bridge.wake === "function") {
    const fn = bridge.wake;
    bridge.wake = null;
    fn();
  }
}

function showEmuError(msg) {
  const el = $("emu-error");
  if (!el) return;
  if (!msg) {
    el.classList.add("hidden");
    el.textContent = "";
  } else {
    el.textContent = msg;
    el.classList.remove("hidden");
  }
}

function logicalToNative(lx, ly, orientation) {
  const art = EMU_ARTIFACTS[emu.device] || EMU_ARTIFACTS.x4;
  const maxX = art.panelW - 1;
  const maxY = art.panelH - 1;
  let nx = 0;
  let ny = 0;
  if (orientation === 0) {
    // Portrait
    nx = ly / maxX;
    ny = (maxY - lx) / maxY;
  } else if (orientation === 1) {
    // Landscape
    nx = lx / maxX;
    ny = ly / maxY;
  } else if (orientation === 2) {
    // PortraitFlipped
    nx = (maxX - ly) / maxX;
    ny = lx / maxY;
  } else {
    // LandscapeFlipped
    nx = (maxX - lx) / maxX;
    ny = (maxY - ly) / maxY;
  }
  return {
    nx: Math.max(0, Math.min(1, nx)),
    ny: Math.max(0, Math.min(1, ny)),
  };
}

function canvasLogicalPoint(canvas, clientX, clientY) {
  const rect = canvas.getBoundingClientRect();
  const lw = emu.logicalW || 800;
  const lh = emu.logicalH || 480;
  const lx = ((clientX - rect.left) / Math.max(1, rect.width)) * lw;
  const ly = ((clientY - rect.top) / Math.max(1, rect.height)) * lh;
  return {
    lx: Math.max(0, Math.min(lw - 1, lx)),
    ly: Math.max(0, Math.min(lh - 1, ly)),
  };
}

const ORIENT_NAMES = ["portrait", "landscape", "portrait-flipped", "landscape-flipped"];

function swapFrontUpDown() {
  return emu.orientation === 1 || emu.orientation === 2;
}

function swapSideUpDown() {
  return emu.orientation === 2 || emu.orientation === 3;
}

function updateDeviceChrome() {
  const isX3 = emu.device === "x3";
  const isX4 = emu.device === "x4";
  const isX4c = emu.device === "x4c";
  const isPro = emu.device === "x4pro";
  const isLandscape = emu.orientation === 1 || emu.orientation === 3;
  const orientName = ORIENT_NAMES[emu.orientation] || "landscape";

  $("emu-tab-x3").classList.toggle("selected", isX3);
  $("emu-tab-x3").setAttribute("aria-selected", String(isX3));
  $("emu-tab-x4").classList.toggle("selected", isX4);
  $("emu-tab-x4").setAttribute("aria-selected", String(isX4));
  $("emu-tab-x4c").classList.toggle("selected", isX4c);
  $("emu-tab-x4c").setAttribute("aria-selected", String(isX4c));
  $("emu-tab-x4pro").classList.toggle("selected", isPro);
  $("emu-tab-x4pro").setAttribute("aria-selected", String(isPro));

  const devEl = $("emu-device");
  devEl.dataset.device = emu.device;
  devEl.dataset.orient = orientName;
  document.querySelector(".emu-workspace")?.classList.toggle("is-landscape", isLandscape);

  $("emu-x4-front").classList.toggle("hidden", isPro);
  $("emu-x4pro-front").classList.toggle("hidden", !isPro);
  $("btn-side-light").classList.toggle("hidden", !isPro);

  $("emu-guide-x4").classList.toggle("hidden", isPro);
  $("emu-guide-x4pro").classList.toggle("hidden", !isPro);

  const frontUp = swapFrontUpDown();
  const frontUpBtn = $("btn-x4-up");
  const frontDownBtn = $("btn-x4-down");
  frontUpBtn.querySelector(".emu-btn-icon").textContent = frontUp ? "▲" : "▼";
  frontUpBtn.title = frontUp ? "Up / Previous" : "Down / Next";
  frontUpBtn.setAttribute("aria-label", frontUpBtn.title);
  frontDownBtn.querySelector(".emu-btn-icon").textContent = frontUp ? "▼" : "▲";
  frontDownBtn.title = frontUp ? "Down / Next" : "Up / Previous";
  frontDownBtn.setAttribute("aria-label", frontDownBtn.title);

  const sideFlip = swapSideUpDown();
  const sideUpBtn = $("btn-side-up");
  const sideDownBtn = $("btn-side-down");
  const sideUpLbl = sideFlip ? "PgDn" : "PgUp";
  const sideDownLbl = sideFlip ? "PgUp" : "PgDn";
  sideUpBtn.querySelector(".emu-edge-lbl").textContent = sideUpLbl;
  sideUpBtn.title = sideFlip ? "Page Down / Next" : "Page Up / Previous";
  sideDownBtn.querySelector(".emu-edge-lbl").textContent = sideDownLbl;
  sideDownBtn.title = sideFlip ? "Page Up / Previous" : "Page Down / Next";

  scheduleRePresent();
}

function updateFrontlightOverlay(on, brightness, warmth) {
  const fl = $("emu-frontlight");
  if (!on || emu.device !== "x4pro" || brightness <= 0) {
    fl.style.opacity = "0";
    fl.style.boxShadow = "";
    return;
  }
  const b = Math.max(0, Math.min(100, brightness)) / 100;
  const w = Math.max(0, Math.min(100, warmth)) / 100;
  // Blend cool daylight tint (232,243,255) to warm amber paper lamp (255,210,136).
  const r = Math.round(232 + (255 - 232) * w);
  const g = Math.round(243 + (210 - 243) * w);
  const bl = Math.round(255 + (136 - 255) * w);
  fl.style.backgroundColor = `rgb(${r}, ${g}, ${bl})`;
  fl.style.opacity = (0.1 + b * 0.24).toFixed(3);
  fl.style.boxShadow = `inset 0 0 ${Math.round(10 + b * 28)}px rgba(${r}, ${g}, ${bl}, ${(0.35 + b * 0.45).toFixed(2)})`;
}

function updateStateUI(st) {
  emu.lastState = st;
  const asleep = st.powerState === "sleeping" || st.powerState === "launcher" || st.powerState === "crosspoint" || st.powerState === "restarting";
  $("btn-emu-wake").classList.toggle("hidden", !asleep);
  $("btn-emu-approve-drive").classList.toggle("hidden", !st.driveWaiting);

  const btBtn = $("btn-emu-bt");
  btBtn.textContent = st.btConnected ? `BLE Keyboard: ${st.btName || "Connected"}` : "BLE Keyboard: Disconnected (click to connect)";

  const noteLabel = st.activeNote ? `Active note: ${st.activeNote}` : "No active note";
  $("emu-note-indicator").textContent = noteLabel;

  const pill = $("emu-status-pill");
  const devName =
    emu.device === "x4pro"
      ? "X4 Pro"
      : emu.device === "x4c"
        ? 'X4 v2 ("Classic")'
        : emu.device === "x3"
          ? "X3"
          : "X4 v1";
  if (st.powerState === "sleeping") {
    pill.textContent = `${devName} · Sleeping`;
  } else if (st.powerState === "launcher") {
    pill.textContent = `${devName} · Launcher`;
  } else if (st.powerState === "crosspoint") {
    pill.textContent = `${devName} · CrossPoint`;
  } else {
    pill.textContent = `${devName} · Running (real firmware)`;
  }
}

async function getFactory(device) {
  if (!emu.factories[device]) {
    const art = EMU_ARTIFACTS[device] || EMU_ARTIFACTS.x4;
    emu.factories[device] = import(art.js)
      .then((mod) => mod.default || mod)
      .catch(async (err) => {
        if (device === "x4pro") return getFactory("x4");
        throw err;
      });
  }
  return emu.factories[device];
}

async function getCompiledWasm(device) {
  if (!emu.wasms[device]) {
    const art = EMU_ARTIFACTS[device] || EMU_ARTIFACTS.x4;
    const wasmUrl = new URL(art.wasm, import.meta.url).toString();
    emu.wasms[device] = (async () => {
      try {
        if (typeof WebAssembly.compileStreaming === "function") {
          const resp = await fetch(wasmUrl);
          if (resp.ok) return await WebAssembly.compileStreaming(resp);
        }
      } catch (_) {
        // Fallback for dev servers serving .wasm without application/wasm MIME type.
      }
      const resp = await fetch(wasmUrl);
      if (!resp.ok) {
        if (device === "x4pro") return getCompiledWasm("x4");
        throw new Error(`HTTP ${resp.status} loading ${art.wasm}`);
      }
      const buf = await resp.arrayBuffer();
      return await WebAssembly.compile(buf);
    })();
  }
  return emu.wasms[device];
}

const PAL_R = new Uint8Array(256);
const PAL_G = new Uint8Array(256);
const PAL_B = new Uint8Array(256);
for (let i = 0; i < 256; i++) {
  const t = Math.max(0, Math.min(1, (i - 21) / 226));
  const tOut = Math.pow(t, 1.12);
  PAL_R[i] = Math.round(21 + (247 - 21) * tOut);
  PAL_G[i] = Math.round(21 + (246 - 21) * tOut);
  PAL_B[i] = Math.round(19 + (241 - 19) * tOut);
}

const resampler = {
  sat: null,
  xIx: null,
  xFx: null,
  prevEdge: null,
  curEdge: null,
  outImg: null,
  outW: 0,
  outH: 0,
};

function computeTargetCanvasSize(srcW, srcH, canvas) {
  const rect = canvas.getBoundingClientRect();
  if (rect.width < 1 || rect.height < 1) return { dstW: srcW, dstH: srcH };
  const dpr = window.devicePixelRatio || 1;
  return {
    dstW: Math.min(2400, Math.max(1, Math.round(rect.width * dpr))),
    dstH: Math.min(2400, Math.max(1, Math.round(rect.height * dpr))),
  };
}

function resampleEinkToCanvas(srcRgba, srcW, srcH, canvas, ctx) {
  const { dstW, dstH } = computeTargetCanvasSize(srcW, srcH, canvas);
  if (canvas.width !== dstW || canvas.height !== dstH) {
    canvas.width = dstW;
    canvas.height = dstH;
  }

  if (dstW === srcW && dstH === srcH) {
    ctx.putImageData(new ImageData(srcRgba, srcW, srcH), 0, 0);
    return;
  }

  const stride = srcW + 1;
  const satLen = stride * (srcH + 1);
  if (!resampler.sat || resampler.sat.length < satLen) {
    resampler.sat = new Uint32Array(satLen);
  }
  const sat = resampler.sat;
  sat.fill(0, 0, stride);
  for (let y = 0; y < srcH; y++) {
    let rowSum = 0;
    const srcRow = y * srcW * 4;
    const prevOff = y * stride;
    const curOff = (y + 1) * stride;
    sat[curOff] = 0;
    for (let x = 0; x < srcW; x++) {
      rowSum += srcRgba[srcRow + x * 4];
      sat[curOff + x + 1] = sat[prevOff + x + 1] + rowSum;
    }
  }

  const edgeLen = dstW + 1;
  if (!resampler.xIx || resampler.xIx.length < edgeLen) {
    resampler.xIx = new Int32Array(edgeLen);
    resampler.xFx = new Float64Array(edgeLen);
    resampler.prevEdge = new Float64Array(edgeLen);
    resampler.curEdge = new Float64Array(edgeLen);
  }
  const xIx = resampler.xIx;
  const xFx = resampler.xFx;
  for (let k = 0; k <= dstW; k++) {
    const x = (k * srcW) / dstW;
    const ix = x >= srcW ? srcW - 1 : Math.floor(x);
    xIx[k] = ix;
    xFx[k] = x - ix;
  }

  const fillEdgeRow = (outEdge, y) => {
    const iy = y >= srcH ? srcH - 1 : Math.floor(y);
    const fy = y - iy;
    const row0 = iy * stride;
    const row1 = row0 + stride;
    for (let k = 0; k <= dstW; k++) {
      const ix = xIx[k];
      const fx = xFx[k];
      const s00 = sat[row0 + ix];
      const s10 = sat[row0 + ix + 1];
      const s01 = sat[row1 + ix];
      const s11 = sat[row1 + ix + 1];
      const top = s00 + fx * (s10 - s00);
      const bot = s01 + fx * (s11 - s01);
      outEdge[k] = top + fy * (bot - top);
    }
  };

  if (!resampler.outImg || resampler.outW !== dstW || resampler.outH !== dstH) {
    resampler.outImg = new ImageData(dstW, dstH);
    resampler.outW = dstW;
    resampler.outH = dstH;
  }
  const out = resampler.outImg.data;
  const invArea = (dstW * dstH) / (srcW * srcH);

  let prevEdge = resampler.prevEdge;
  let curEdge = resampler.curEdge;
  fillEdgeRow(prevEdge, 0);

  for (let dy = 0; dy < dstH; dy++) {
    fillEdgeRow(curEdge, ((dy + 1) * srcH) / dstH);
    const dstRow = dy * dstW * 4;
    for (let dx = 0; dx < dstW; dx++) {
      const avg = (curEdge[dx + 1] - curEdge[dx] - (prevEdge[dx + 1] - prevEdge[dx])) * invArea;
      const idx = avg <= 0 ? 0 : avg >= 255 ? 255 : Math.round(avg);
      const p = dstRow + dx * 4;
      out[p] = PAL_R[idx];
      out[p + 1] = PAL_G[idx];
      out[p + 2] = PAL_B[idx];
      out[p + 3] = 255;
    }
    const tmp = prevEdge;
    prevEdge = curEdge;
    curEdge = tmp;
  }
  resampler.prevEdge = prevEdge;
  resampler.curEdge = curEdge;

  ctx.putImageData(resampler.outImg, 0, 0);
}

let rePresentRaf = 0;

function rePresentActiveFrame() {
  const b = emu.bridge;
  if (!b || b.aborted || !b.presentedBuf || !emu.active) return;
  const canvas = $("emu-canvas");
  if (!canvas) return;
  const rect = canvas.getBoundingClientRect();
  if (rect.width < 1 || rect.height < 1) return;
  const ctx = canvas.getContext("2d", { alpha: false });
  resampleEinkToCanvas(b.presentedBuf, b.presentedW, b.presentedH, canvas, ctx);
}

function scheduleRePresent() {
  if (rePresentRaf) cancelAnimationFrame(rePresentRaf);
  rePresentRaf = requestAnimationFrame(() => {
    rePresentRaf = 0;
    rePresentActiveFrame();
  });
}

function applyEinkVisual(canvas, stress, settling) {
  canvas.style.transition = settling ? "filter 0.18s ease-out" : "filter 0.06s linear";
  if (stress <= 0.01) {
    canvas.style.filter = "none";
    return;
  }
  const isPro = emu.device === "x4pro";
  const brightness = 1 - stress * (isPro ? 0.28 : 0.14);
  const contrast = 1 - stress * (isPro ? 0.24 : 0.12);
  canvas.style.filter = `brightness(${brightness.toFixed(3)}) contrast(${contrast.toFixed(3)})`;
}

async function bootDevice(device) {
  const art = EMU_ARTIFACTS[device] || EMU_ARTIFACTS.x4;
  emu.device = device;
  emu.logicalW = art.panelW;
  emu.logicalH = art.panelH;
  updateDeviceChrome();
  showEmuError("");

  if (emu.bridge) {
    emu.bridge.aborted = true;
    if (emu.bridge.settleTimer) {
      clearTimeout(emu.bridge.settleTimer);
      emu.bridge.settleTimer = null;
    }
    wakeBridge(emu.bridge);
    emu.bridge = null;
  }

  const myBoot = ++bootSeq;
  emu.booting = true;
  $("emu-status-pill").textContent = "Starting WASM…";

  try {
    const [createXTypeEmu, wasmModule] = await Promise.all([getFactory(device), getCompiledWasm(device)]);
    if (myBoot !== bootSeq || !emu.active) return;

    const canvas = $("emu-canvas");
    const ctx = canvas.getContext("2d", { alpha: false });
    const screenWrap = $("emu-screen-wrap");
    applyEinkVisual(canvas, 0, false);

    const bridge = {
      device,
      aborted: false,
      startMs: performance.now(),
      lastYieldMs: 0,
      lastFastMs: 0,
      einkStress: 0,
      settleTimer: null,
      lastFrame: null,
      displayBuf: null,
      presentedBuf: null,
      presentedW: 0,
      presentedH: 0,
      keys: [],
      buttons: [],
      touches: [],
      commands: [],
      pointer: { down: false, nx: 0, ny: 0 },
      wake: null,
      present(buf, w, h) {
        bridge.presentedBuf = buf;
        bridge.presentedW = w;
        bridge.presentedH = h;
        resampleEinkToCanvas(buf, w, h, canvas, ctx);
      },
      onFrame(rgbaCopy, w, h, orientation, refreshMode, flOn, flBright, flWarmth) {
        if (bridge.aborted) return;
        if (emu.orientation !== orientation) {
          emu.orientation = orientation;
          updateDeviceChrome();
        }
        if (emu.logicalW !== w || emu.logicalH !== h) {
          emu.logicalW = w;
          emu.logicalH = h;
          bridge.displayBuf = null;
        }
        bridge.lastFrame = { data: rgbaCopy, w, h };

        if (refreshMode === REFRESH_CLEAN || refreshMode === REFRESH_PAGE) {
          if (bridge.settleTimer) {
            clearTimeout(bridge.settleTimer);
            bridge.settleTimer = null;
          }
          bridge.einkStress = 0;
          if (!bridge.displayBuf || bridge.displayBuf.length !== rgbaCopy.length) {
            bridge.displayBuf = new Uint8ClampedArray(rgbaCopy.length);
          }
          bridge.displayBuf.set(rgbaCopy);
          bridge.present(bridge.displayBuf, w, h);
          applyEinkVisual(canvas, 0, true);
          if (refreshMode === REFRESH_CLEAN) {
            screenWrap.classList.remove("clean-flash");
            void screenWrap.offsetWidth;
            screenWrap.classList.add("clean-flash");
          }
        } else {
          // REFRESH_FAST: fast typing gradually darkens/softens the paper and leaves
          // subtle trails, then settles back to crisp white after a ~650 ms pause.
          const now = performance.now();
          const dt = bridge.lastFastMs ? now - bridge.lastFastMs : 1000;
          bridge.lastFastMs = now;

          if (dt > 320) {
            bridge.einkStress = Math.max(0, bridge.einkStress - (dt - 320) / 1400);
          }
          const delta = dt < 130 ? 0.11 : dt < 260 ? 0.065 : dt < 450 ? 0.035 : 0.012;
          bridge.einkStress = Math.min(1, bridge.einkStress + delta);

          if (!bridge.displayBuf || bridge.displayBuf.length !== rgbaCopy.length) {
            bridge.displayBuf = new Uint8ClampedArray(rgbaCopy);
          } else if (bridge.einkStress > 0.12) {
            const ghost = Math.min(0.24, bridge.einkStress * 0.24);
            const keep = 1 - ghost;
            const db = bridge.displayBuf;
            for (let i = 0; i < rgbaCopy.length; i += 4) {
              if (db[i] !== rgbaCopy[i] || db[i + 1] !== rgbaCopy[i + 1] || db[i + 2] !== rgbaCopy[i + 2]) {
                db[i] = Math.round(rgbaCopy[i] * keep + db[i] * ghost);
                db[i + 1] = Math.round(rgbaCopy[i + 1] * keep + db[i + 1] * ghost);
                db[i + 2] = Math.round(rgbaCopy[i + 2] * keep + db[i + 2] * ghost);
              }
              db[i + 3] = 255;
            }
          } else {
            bridge.displayBuf.set(rgbaCopy);
          }
          bridge.present(bridge.displayBuf, w, h);
          applyEinkVisual(canvas, bridge.einkStress, false);

          if (bridge.settleTimer) clearTimeout(bridge.settleTimer);
          bridge.settleTimer = setTimeout(() => {
            bridge.settleTimer = null;
            if (bridge.aborted || !bridge.lastFrame) return;
            bridge.einkStress = 0;
            const f = bridge.lastFrame;
            if (bridge.displayBuf && bridge.displayBuf.length === f.data.length) {
              bridge.displayBuf.set(f.data);
              bridge.present(bridge.displayBuf, f.w, f.h);
            } else {
              bridge.present(f.data, f.w, f.h);
            }
            applyEinkVisual(canvas, 0, true);
          }, 650);
        }

        updateFrontlightOverlay(flOn, flBright, flWarmth);
      },
      onState(st) {
        if (bridge.aborted) return;
        if (st.powerState === "restarting") {
          setTimeout(() => {
            if (emu.active && !bridge.aborted) bootDevice(emu.device);
          }, 40);
          return;
        }
        updateStateUI(st);
      },
    };

    emu.bridge = bridge;
    window.__xtypeEmu = bridge;

    createXTypeEmu({
      instantiateWasm(imports, receiveInstance) {
        WebAssembly.instantiate(wasmModule, imports)
          .then((instance) => receiveInstance(instance, wasmModule))
          .catch((err) => showEmuError(`WASM instantiation failed: ${err.message || err}`));
        return {};
      },
    }).catch((err) => {
      if (!bridge.aborted) showEmuError(`Emulator failed to start: ${err.message || err}`);
    });
  } catch (err) {
    if (myBoot === bootSeq) {
      showEmuError(
        `Could not load WASM emulator (${err.message || err}). Run ./scripts/build_emu.sh or ./scripts/dev_emu.sh.`
      );
      $("emu-status-pill").textContent = "Not built";
    }
  } finally {
    if (myBoot === bootSeq) emu.booting = false;
  }
}

let bootSeq = 0;

function pushButton(key, repeat = false) {
  const b = emu.bridge;
  if (!b || b.aborted) return;
  b.buttons.push({ key, repeat });
  wakeBridge(b);
}

function pushKey(ev) {
  const b = emu.bridge;
  if (!b || b.aborted) return;
  b.keys.push(ev);
  wakeBridge(b);
}

function pushTouch(tev) {
  const b = emu.bridge;
  if (!b || b.aborted) return;
  b.touches.push(tev);
  wakeBridge(b);
}

function pushCommand(cmd) {
  const b = emu.bridge;
  if (!b || b.aborted) return;
  b.commands.push(cmd);
  wakeBridge(b);
}

function bindHoldButton(btnId, shortKeyFn, longKeyFn = null) {
  const el = $(btnId);
  if (!el) return;
  let timer = null;
  let longFired = false;
  let active = false;
  let pointerHandled = false;

  const cancel = () => {
    if (timer) {
      clearTimeout(timer);
      timer = null;
    }
    el.classList.remove("pressed");
  };

  el.addEventListener("pointerdown", (e) => {
    if (e.pointerType === "mouse" && e.button !== 0) return;
    e.preventDefault();
    pointerHandled = true;
    active = true;
    longFired = false;
    el.classList.add("pressed");
    try {
      el.setPointerCapture(e.pointerId);
    } catch (_) {}
    if (longKeyFn) {
      timer = setTimeout(() => {
        timer = null;
        if (!active) return;
        longFired = true;
        pushButton(longKeyFn());
      }, 700);
    }
  });

  el.addEventListener("pointerup", () => {
    if (!active) return;
    active = false;
    cancel();
    if (!longFired) pushButton(shortKeyFn());
    $("emu-screen-wrap").focus({ preventScroll: true });
    setTimeout(() => {
      pointerHandled = false;
    }, 0);
  });

  el.addEventListener("pointercancel", () => {
    active = false;
    cancel();
    pointerHandled = false;
  });

  el.addEventListener("click", () => {
    if (pointerHandled) {
      pointerHandled = false;
      return;
    }
    pushButton(shortKeyFn());
    $("emu-screen-wrap").focus({ preventScroll: true });
  });
}

function bindCanvasTouch() {
  const canvas = $("emu-canvas");
  let tracking = false;
  let pointerId = -1;
  let startLx = 0;
  let startLy = 0;
  let startNx = 0;
  let startNy = 0;
  let lastHoldSentMs = 0;
  let holdTimer = null;
  let holding = false;

  const clearHold = () => {
    if (holdTimer) {
      clearTimeout(holdTimer);
      holdTimer = null;
    }
  };

  canvas.addEventListener("pointerdown", (e) => {
    if (e.pointerType === "mouse" && e.button !== 0) return;
    $("emu-screen-wrap").focus({ preventScroll: true });
    if (emu.device !== "x4pro" || !emu.bridge || emu.bridge.aborted) return;

    e.preventDefault();
    tracking = true;
    pointerId = e.pointerId;
    holding = false;
    try {
      canvas.setPointerCapture(e.pointerId);
    } catch (_) {}

    const pt = canvasLogicalPoint(canvas, e.clientX, e.clientY);
    startLx = pt.lx;
    startLy = pt.ly;
    const nat = logicalToNative(pt.lx, pt.ly, emu.orientation);
    startNx = nat.nx;
    startNy = nat.ny;
    emu.bridge.pointer = { down: true, nx: nat.nx, ny: nat.ny };
    wakeBridge(emu.bridge);

    clearHold();
    holdTimer = setTimeout(() => {
      holdTimer = null;
      if (!tracking || !emu.bridge || emu.bridge.aborted) return;
      holding = true;
      lastHoldSentMs = performance.now();
      pushTouch({
        nx: startNx,
        ny: startNy,
        endNx: startNx,
        endNy: startNy,
        longPress: true,
        swipe: false,
        holdMove: false,
        holdEnd: false,
        atMs: Math.round(performance.now() - emu.bridge.startMs),
      });
    }, 380);
  });

  canvas.addEventListener("pointermove", (e) => {
    if (!tracking || e.pointerId !== pointerId || !emu.bridge || emu.bridge.aborted) return;
    const pt = canvasLogicalPoint(canvas, e.clientX, e.clientY);
    const nat = logicalToNative(pt.lx, pt.ly, emu.orientation);
    emu.bridge.pointer.nx = nat.nx;
    emu.bridge.pointer.ny = nat.ny;

    const dist = Math.hypot(pt.lx - startLx, pt.ly - startLy);
    if (!holding && dist >= 22) {
      clearHold();
    } else if (holding) {
      const now = performance.now();
      if (now - lastHoldSentMs >= 45) {
        lastHoldSentMs = now;
        pushTouch({
          nx: startNx,
          ny: startNy,
          endNx: nat.nx,
          endNy: nat.ny,
          longPress: false,
          swipe: false,
          holdMove: true,
          holdEnd: false,
          atMs: Math.round(now - emu.bridge.startMs),
        });
      }
    }
  });

  const finishPointer = (e, cancelled) => {
    if (!tracking || e.pointerId !== pointerId) return;
    tracking = false;
    pointerId = -1;
    clearHold();
    if (!emu.bridge || emu.bridge.aborted) return;

    const pt = canvasLogicalPoint(canvas, e.clientX, e.clientY);
    const nat = logicalToNative(pt.lx, pt.ly, emu.orientation);
    emu.bridge.pointer = { down: false, nx: nat.nx, ny: nat.ny };
    if (cancelled) return;

    const atMs = Math.round(performance.now() - emu.bridge.startMs);
    if (holding) {
      pushTouch({
        nx: startNx,
        ny: startNy,
        endNx: nat.nx,
        endNy: nat.ny,
        longPress: false,
        swipe: false,
        holdMove: false,
        holdEnd: true,
        atMs,
      });
    } else {
      const dist = Math.hypot(pt.lx - startLx, pt.ly - startLy);
      pushTouch({
        nx: startNx,
        ny: startNy,
        endNx: nat.nx,
        endNy: nat.ny,
        longPress: false,
        swipe: dist >= 28,
        holdMove: false,
        holdEnd: false,
        atMs,
      });
    }
  };

  canvas.addEventListener("pointerup", (e) => finishPointer(e, false));
  canvas.addEventListener("pointercancel", (e) => finishPointer(e, true));
}

function mapCtrlChar(e) {
  if (/^Key[A-Z]$/.test(e.code)) return e.code.slice(3).toLowerCase();
  if (/^Digit[0-9]$/.test(e.code)) return e.code.slice(5);
  if (e.code === "Comma") return ",";
  if (e.code === "Equal" || e.code === "NumpadAdd") return "=";
  if (e.code === "Minus" || e.code === "NumpadSubtract") return "-";
  if (e.key && e.key.length === 1) return e.key.toLowerCase();
  return "";
}

let lastCaps = null;

function onKeyDown(e) {
  if (!emu.active || !emu.bridge || emu.bridge.aborted) return;
  if (e.isComposing) return;

  const activeEl = document.activeElement;
  if (activeEl && (activeEl.tagName === "INPUT" || activeEl.tagName === "TEXTAREA" || activeEl.tagName === "SELECT")) {
    return;
  }

  const caps = typeof e.getModifierState === "function" && e.getModifierState("CapsLock");
  if (caps !== lastCaps) {
    lastCaps = caps;
    pushCommand(caps ? "capsOn" : "capsOff");
  }

  const ctrl = e.ctrlKey || e.metaKey;
  const shift = e.shiftKey;
  const alt = e.altKey;

  if (ctrl) {
    const c = mapCtrlChar(e);
    // Keep standard browser navigation/dev shortcuts intact unless inside focused canvas.
    if (["t", "w", "n", "q"].includes(c) || (shift && ["i", "j", "c"].includes(c))) {
      return;
    }
    if ((c === "l" || c === "r") && activeEl !== $("emu-screen-wrap")) {
      return;
    }
    const allowedCtrl = [
      "b", "i", "u", "f", "h", "l", "o", "r", "s", "z", "a", "c", "x", "v", ",", "=", "-", "1", "2", "3", "7", "8",
    ];
    if (allowedCtrl.includes(c)) {
      e.preventDefault();
      pushKey({ key: KEY.Char, ch: c.charCodeAt(0), ctrl: true, alt, shift, repeat: e.repeat });
      return;
    }
  }

  // Let Space/Enter activate sidebar buttons if user specifically focused one with Tab.
  if (
    activeEl &&
    activeEl.tagName === "BUTTON" &&
    activeEl !== $("emu-screen-wrap") &&
    !activeEl.closest(".emu-device") &&
    (e.key === "Enter" || e.key === " ")
  ) {
    return;
  }

  const special = {
    Enter: KEY.Enter,
    Backspace: KEY.Backspace,
    Delete: KEY.Delete,
    Tab: KEY.Tab,
    Escape: KEY.Escape,
    ArrowLeft: KEY.Left,
    ArrowRight: KEY.Right,
    ArrowUp: KEY.Up,
    ArrowDown: KEY.Down,
    Home: KEY.Home,
    End: KEY.End,
    PageUp: KEY.PageUp,
    PageDown: KEY.PageDown,
  };

  if (special[e.key] !== undefined) {
    e.preventDefault();
    pushKey({ key: special[e.key], ch: 0, ctrl, alt, shift, repeat: e.repeat });
    return;
  }

  if (!ctrl && !alt && e.key.length === 1) {
    const code = e.key.charCodeAt(0);
    if (code >= 0x20 && code <= 0x7e) {
      e.preventDefault();
      pushKey({ key: KEY.Char, ch: code, ctrl: false, alt: false, shift, repeat: e.repeat });
    }
  }
}

function hexDecodeUtf8(hex) {
  const bytes = new Uint8Array(hex.length / 2);
  for (let i = 0; i < bytes.length; i++) {
    bytes[i] = parseInt(hex.slice(i * 2, i * 2 + 2), 16) || 0;
  }
  return new TextDecoder().decode(bytes);
}

function downloadActiveNoteRtf() {
  let raw = "";
  try {
    raw = localStorage.getItem(STORAGE_KEY) || "";
  } catch (_) {
    raw = "";
  }
  const notes = [];
  for (const line of raw.split("\n")) {
    if (!line.startsWith("note=")) continue;
    const parts = line.slice(5).split("|");
    if (parts.length >= 2) {
      notes.push({
        name: hexDecodeUtf8(parts[0]),
        rtf: hexDecodeUtf8(parts[1]),
      });
    }
  }
  if (notes.length === 0) return;
  const preferred = notes.find((n) => n.name === emu.lastState.activeNote) || notes[0];
  const blob = new Blob([preferred.rtf], { type: "application/rtf" });
  const url = URL.createObjectURL(blob);
  const a = document.createElement("a");
  a.href = url;
  a.download = `${preferred.name || "XType-note"}.rtf`;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}

function initEmulatorUI() {
  $("emu-tab-x3").addEventListener("click", () => {
    if (emu.device !== "x3" || emu.bridge?.aborted) bootDevice("x3");
    $("emu-screen-wrap")?.focus({ preventScroll: true });
  });
  $("emu-tab-x4").addEventListener("click", () => {
    if (emu.device !== "x4" || emu.bridge?.aborted) bootDevice("x4");
    $("emu-screen-wrap")?.focus({ preventScroll: true });
  });
  $("emu-tab-x4c").addEventListener("click", () => {
    if (emu.device !== "x4c" || emu.bridge?.aborted) bootDevice("x4c");
    $("emu-screen-wrap")?.focus({ preventScroll: true });
  });
  $("emu-tab-x4pro").addEventListener("click", () => {
    if (emu.device !== "x4pro" || emu.bridge?.aborted) bootDevice("x4pro");
    $("emu-screen-wrap")?.focus({ preventScroll: true });
  });

  bindHoldButton("btn-x4-back", () => KEY.BtnBack, () => KEY.BtnBackLong);
  bindHoldButton("btn-x4-ok", () => KEY.BtnConfirm, () => KEY.BtnConfirmLong);
  bindHoldButton("btn-x4-up", () => KEY.BtnRight);
  bindHoldButton("btn-x4-down", () => KEY.BtnLeft);
  bindHoldButton("btn-pro-home", () => KEY.BtnBack, () => KEY.BtnBackLong);

  bindHoldButton("btn-side-up", () => KEY.BtnUp);
  bindHoldButton("btn-side-down", () => KEY.BtnDown);
  bindHoldButton("btn-side-light", () => KEY.BtnLight);
  bindHoldButton("btn-side-power", () => KEY.BtnPower, () => KEY.BtnPowerLong);

  bindCanvasTouch();
  window.addEventListener("keydown", onKeyDown);

  $("btn-emu-wake").addEventListener("click", () => {
    bootDevice(emu.device);
  });

  $("btn-emu-bt").addEventListener("click", () => {
    pushCommand(emu.lastState.btConnected ? "btDisconnect" : "btConnect");
    $("emu-screen-wrap").focus({ preventScroll: true });
  });

  $("btn-emu-approve-drive").addEventListener("click", () => {
    pushCommand("driveApprove");
    $("emu-screen-wrap").focus({ preventScroll: true });
  });

  $("btn-emu-download-rtf").addEventListener("click", downloadActiveNoteRtf);

  $("btn-emu-reset").addEventListener("click", () => {
    try {
      localStorage.removeItem(STORAGE_KEY);
    } catch (_) {}
    bootDevice(emu.device);
  });

  window.addEventListener("xtype-view-change", (e) => {
    const isEmu = e.detail?.view === "emulator";
    emu.active = isEmu;
    if (isEmu) {
      if (!emu.bridge && !emu.booting) {
        bootDevice(emu.device);
      } else {
        scheduleRePresent();
      }
      setTimeout(() => $("emu-screen-wrap")?.focus({ preventScroll: true }), 20);
    }
  });

  if (typeof ResizeObserver === "function") {
    const ro = new ResizeObserver(() => scheduleRePresent());
    ro.observe($("emu-screen-wrap"));
  }
  window.addEventListener("resize", scheduleRePresent);

  const watchDpr = () => {
    if (typeof window.matchMedia !== "function") return;
    window.matchMedia(`(resolution: ${window.devicePixelRatio}dppx)`).addEventListener(
      "change",
      () => {
        scheduleRePresent();
        watchDpr();
      },
      { once: true }
    );
  };
  watchDpr();

  if (location.hash === "#emulator") {
    emu.active = true;
    bootDevice(emu.device);
    setTimeout(() => $("emu-screen-wrap")?.focus({ preventScroll: true }), 20);
  }
}

initEmulatorUI();
