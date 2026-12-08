// Emscripten WebAssembly platform & peripheral layer for XType.
// Compiles alongside unmodified src/App.cpp and lib/xcore/src/*.cpp so the
// website emulator runs the real firmware UI, editor, RTF codec, and QR generator.

#include <emscripten.h>

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

#include <Arduino.h>
#include <BleKeyboardHost.h>

#include "App.h"
#include "Console.h"
#include "Drive.h"
#include "Hw.h"
#include "Keyboard.h"
#include "Net.h"
#include "Storage.h"
#include "xcore/Canvas.h"
#include "xcore/FontData.h"
#include "xcore/RichText.h"
#include "xcore/Rtf.h"
#include "xcore/Ui.h"
#include "xcore/Util.h"

namespace {

// --- JS Bridge (pull-based for Asyncify safety) ------------------------------------

EM_JS(double, js_now_ms, (), {
  const b = window.__xtypeEmu;
  return b ? (performance.now() - b.startMs) : performance.now();
});

EM_JS(uint32_t, js_epoch_sec, (), {
  return Math.floor(Date.now() / 1000) >>> 0;
});

EM_JS(int, js_is_pro, (), {
  const b = window.__xtypeEmu;
  return (b && b.device === "x4pro") ? 1 : 0;
});

EM_ASYNC_JS(void, js_wait_ms, (uint32_t ms), {
  const b = window.__xtypeEmu;
  if (!b || b.aborted) {
    // Freeze aborted instances cleanly so old Asyncify stacks never mutate state.
    return new Promise(() => {});
  }
  const now = performance.now();
  const hasQueued = b.keys.length > 0 || b.buttons.length > 0 || b.touches.length > 0 || b.commands.length > 0;
  if (hasQueued) {
    if (now - (b.lastYieldMs || 0) < 16) return;
    b.lastYieldMs = now;
    await new Promise((resolve) => setTimeout(resolve, 0));
    return;
  }
  b.lastYieldMs = now;
  const wait = ms < 1 ? 1 : ms;
  await new Promise((resolve) => {
    let done = false;
    const timer = setTimeout(() => {
      if (done) return;
      done = true;
      b.wake = null;
      resolve();
    }, wait);
    b.wake = () => {
      if (done) return;
      done = true;
      clearTimeout(timer);
      b.wake = null;
      resolve();
    };
  });
  if (b.aborted) {
    return new Promise(() => {});
  }
});

EM_JS(int, js_pop_key, (int* keyOut, int* chOut, int* ctrlOut, int* altOut, int* shiftOut, int* repeatOut), {
  const b = window.__xtypeEmu;
  if (!b || b.aborted || b.keys.length === 0) return 0;
  const ev = b.keys.shift();
  HEAP32[keyOut >> 2] = ev.key | 0;
  HEAP32[chOut >> 2] = (ev.ch || 0) & 0xff;
  HEAP32[ctrlOut >> 2] = ev.ctrl ? 1 : 0;
  HEAP32[altOut >> 2] = ev.alt ? 1 : 0;
  HEAP32[shiftOut >> 2] = ev.shift ? 1 : 0;
  HEAP32[repeatOut >> 2] = ev.repeat ? 1 : 0;
  return 1;
});

EM_JS(int, js_pop_button, (int* keyOut, int* repeatOut), {
  const b = window.__xtypeEmu;
  if (!b || b.aborted || b.buttons.length === 0) return 0;
  const ev = b.buttons.shift();
  HEAP32[keyOut >> 2] = ev.key | 0;
  HEAP32[repeatOut >> 2] = ev.repeat ? 1 : 0;
  return 1;
});

EM_JS(int, js_pop_touch,
      (float* nxOut, float* nyOut, float* endNxOut, float* endNyOut, int* flagsOut, uint32_t* atMsOut), {
        const b = window.__xtypeEmu;
        if (!b || b.aborted || b.touches.length === 0) return 0;
        const ev = b.touches.shift();
        HEAPF32[nxOut >> 2] = ev.nx;
        HEAPF32[nyOut >> 2] = ev.ny;
        HEAPF32[endNxOut >> 2] = ev.endNx;
        HEAPF32[endNyOut >> 2] = ev.endNy;
        let flags = 0;
        if (ev.longPress) flags |= 1;
        if (ev.swipe) flags |= 2;
        if (ev.holdMove) flags |= 4;
        if (ev.holdEnd) flags |= 8;
        HEAP32[flagsOut >> 2] = flags;
        HEAPU32[atMsOut >> 2] = (ev.atMs || 0) >>> 0;
        return 1;
      });

EM_JS(int, js_read_pointer, (float* nxOut, float* nyOut), {
  const b = window.__xtypeEmu;
  if (!b || b.aborted || !b.pointer || !b.pointer.down) return 0;
  HEAPF32[nxOut >> 2] = b.pointer.nx;
  HEAPF32[nyOut >> 2] = b.pointer.ny;
  return 1;
});

EM_JS(int, js_pop_command, (char* buf, int cap), {
  const b = window.__xtypeEmu;
  if (!b || b.aborted || b.commands.length === 0) return 0;
  const cmd = b.commands.shift() || "";
  stringToUTF8(String(cmd), buf, cap);
  return 1;
});

EM_JS(void, js_on_frame,
      (const uint8_t* rgbaPtr, int w, int h, int orientation, int refreshMode, int flOn, int flBright, int flWarmth),
      {
        const b = window.__xtypeEmu;
        if (!b || b.aborted || typeof b.onFrame !== "function") return;
        const bytes = w * h * 4;
        const copy = new Uint8ClampedArray(HEAPU8.subarray(rgbaPtr, rgbaPtr + bytes));
        b.onFrame(copy, w, h, orientation, refreshMode, !!flOn, flBright, flWarmth);
      });

EM_JS(void, js_on_state,
      (const char* powerState, int btConnected, const char* btName, int driveSignedIn, int driveWaiting,
       const char* activeNote),
      {
        const b = window.__xtypeEmu;
        if (!b || b.aborted || typeof b.onState !== "function") return;
        b.onState({
          powerState: UTF8ToString(powerState),
          btConnected: !!btConnected,
          btName: UTF8ToString(btName),
          driveSignedIn: !!driveSignedIn,
          driveWaiting: !!driveWaiting,
          activeNote: UTF8ToString(activeNote),
        });
      });

EM_JS(int, js_load_state_len, (), {
  const b = window.__xtypeEmu;
  if (b && b.aborted) return 0;
  let raw = "";
  try {
    raw = localStorage.getItem("xtype_emu_v3") || "";
  } catch (_) {
    raw = "";
  }
  b._cachedStore = raw;
  return lengthBytesUTF8(raw);
});

EM_JS(void, js_load_state_copy, (char* outPtr, int cap), {
  const b = window.__xtypeEmu;
  const raw = (b && b._cachedStore) || "";
  stringToUTF8(raw, outPtr, cap);
});

EM_JS(void, js_save_state_str, (const char* dataPtr), {
  const b = window.__xtypeEmu;
  if (!b || b.aborted) return;
  const raw = UTF8ToString(dataPtr);
  try {
    localStorage.setItem("xtype_emu_v3", raw);
  } catch (_) {}
  if (typeof b.onNotesChanged === "function") b.onNotesChanged();
});

EM_JS(void, js_log_line, (const char* msgPtr), {
  console.debug("[xtype-emu]", UTF8ToString(msgPtr));
});

// --- Persistent Virtual SD + Settings Store ----------------------------------------

struct StoredNote {
  std::string name;
  std::string rtf;
  uint32_t words = 0;
  uint32_t savedAt = 0;
  uint32_t syncedAt = 0;
  uint32_t syncedWords = 0;
};

struct EmuStore {
  bool loaded = false;
  std::vector<StoredNote> notes;
  storage::Settings settings;
  std::vector<storage::WifiCredential> wifi;
  std::string tz = "PST8PDT,M3.2.0,M11.1.0";
  bool driveSignedIn = false;
  uint32_t driveLastSyncedAt = 0;
  bool driveWaitingApproval = false;
  bool driveApproved = false;
  std::string powerState = "active";  // active, sleeping, launcher, crosspoint
};

EmuStore g_store;
bool g_isPro = false;
bool g_flOn = false;
int g_flBright = 50;
int g_flWarmth = 50;

uint8_t g_fb[xcore::Canvas::kBufferBytes];
xcore::Canvas g_canvas(g_fb);
uint32_t g_rgba[xcore::Canvas::kPanelW * xcore::Canvas::kPanelH];

// Word counter matching src/Storage.cpp exactly.
struct WordCounter {
  uint32_t words = 0;
  bool inWord = false;
};

void countWords(WordCounter& w, const char* data, size_t len) {
  for (size_t i = 0; i < len; ++i) {
    const char ch = data[i];
    if (xcore::rt::isCode(ch)) continue;
    const bool space = ch == ' ' || ch == '\n' || ch == '\t' || ch == '\r';
    if (!space && !w.inWord) ++w.words;
    w.inWord = !space;
  }
}

void countSink(void* ctx, const char* data, size_t len) { countWords(*static_cast<WordCounter*>(ctx), data, len); }

uint32_t countWordsInRtf(const std::string& rtf) {
  WordCounter w;
  xcore::rtf::Reader reader(countSink, &w);
  reader.feed(rtf.data(), rtf.size());
  reader.finish();
  return w.words;
}

void rtfStringSink(void* ctx, const char* data, size_t len) {
  static_cast<std::string*>(ctx)->append(data, len);
}

std::string serializeRtf(const xcore::TextBuffer& buf) {
  std::string out;
  xcore::rtf::write(buf, rtfStringSink, &out);
  return out;
}

void appendRich(std::string& dst, const char* s) { dst.append(s); }
void appendStyle(std::string& dst, uint8_t bits) { dst.push_back(xcore::rt::styleCode(bits)); }
void appendKind(std::string& dst, xcore::rt::Kind k) { dst.push_back(xcore::rt::kindCode(k)); }

std::string makeStarterRtf(const std::string& rawRichText) {
  xcore::TextBuffer buf;
  buf.allocate(16384);
  if (!rawRichText.empty()) buf.insert(0, rawRichText.data(), rawRichText.size());
  std::string rtf = serializeRtf(buf);
  buf.release();
  return rtf;
}

std::string hexEncode(const std::string& in) {
  static const char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(in.size() * 2);
  for (unsigned char c : in) {
    out.push_back(kHex[(c >> 4) & 0xF]);
    out.push_back(kHex[c & 0xF]);
  }
  return out;
}

std::string hexDecode(const std::string& in) {
  auto val = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  std::string out;
  out.reserve(in.size() / 2);
  for (size_t i = 0; i + 1 < in.size(); i += 2) {
    const int hi = val(in[i]);
    const int lo = val(in[i + 1]);
    if (hi < 0 || lo < 0) break;
    out.push_back(static_cast<char>((hi << 4) | lo));
  }
  return out;
}

void saveStore() {
  // Simple line-oriented key=value format (strings hex-encoded so any UTF-8/RTF round-trips safely).
  std::string out;
  out += "v=1\n";
  out += "fontSize=" + std::to_string(g_store.settings.fontSize) + "\n";
  out += "fontFamily=" + std::to_string(g_store.settings.fontFamily) + "\n";
  out += "orientation=" + std::to_string(static_cast<int>(g_store.settings.orientation)) + "\n";
  out += "lastNote=" + hexEncode(g_store.settings.lastNote) + "\n";
  out += "cursor=" + std::to_string(g_store.settings.cursor) + "\n";
  out += "blOn=" + std::to_string(g_store.settings.backlightOn ? 1 : 0) + "\n";
  out += "blBright=" + std::to_string(g_store.settings.backlightBrightness) + "\n";
  out += "blWarmth=" + std::to_string(g_store.settings.backlightWarmth) + "\n";
  out += "tz=" + hexEncode(g_store.tz) + "\n";
  out += "driveSignedIn=" + std::to_string(g_store.driveSignedIn ? 1 : 0) + "\n";
  out += "driveLastSyncedAt=" + std::to_string(g_store.driveLastSyncedAt) + "\n";
  for (const std::string& r : g_store.settings.recent) {
    out += "recent=" + hexEncode(r) + "\n";
  }
  for (const auto& w : g_store.wifi) {
    out += "wifi=" + hexEncode(w.ssid) + "|" + hexEncode(w.password) + "\n";
  }
  for (const auto& n : g_store.notes) {
    out += "note=" + hexEncode(n.name) + "|" + hexEncode(n.rtf) + "|" + std::to_string(n.words) + "|" +
           std::to_string(n.savedAt) + "|" + std::to_string(n.syncedAt) + "|" + std::to_string(n.syncedWords) + "\n";
  }
  js_save_state_str(out.c_str());
}

void seedDefaults() {
  const uint32_t nowSec = js_epoch_sec();
  g_store.notes.clear();
  g_store.wifi.clear();
  g_store.settings = storage::Settings{};
  g_store.tz = "PST8PDT,M3.2.0,M11.1.0";
  g_store.driveSignedIn = false;

  {
    std::string s;
    appendKind(s, xcore::rt::Kind::Heading1);
    appendRich(s, "Welcome to XType\n");
    appendRich(s, "Start typing right here using your computer keyboard, or explore ");
    appendStyle(s, xcore::rt::kBold);
    appendRich(s, "bold");
    appendStyle(s, 0);
    appendRich(s, ", ");
    appendStyle(s, xcore::rt::kItalic);
    appendRich(s, "italic");
    appendStyle(s, 0);
    appendRich(s, ", and ");
    appendStyle(s, xcore::rt::kUnderline);
    appendRich(s, "underline");
    appendStyle(s, 0);
    appendRich(s, ".\n\n");

    appendKind(s, xcore::rt::Kind::Heading2);
    appendRich(s, "Quick tips\n");

    appendKind(s, xcore::rt::Kind::Bullet);
    appendRich(s, "Press OK or Ctrl/Cmd+, (X3 / X4 v1 / X4 v2 (\"Classic\")) or tap the top bar / bottom button (X4 Pro) to open this note's menu; Esc goes Home.\n");

    appendKind(s, xcore::rt::Kind::Bullet);
    appendRich(s, "Format with Cmd/Ctrl + B/I/U & Shift+1/2/3/7/8, or type Markdown live (# , **bold**, *italic*, > , `code`, - , 1. , ---).\n");

    appendKind(s, xcore::rt::Kind::Bullet);
    appendRich(s, "Arrow keys move through menus cleanly; use Up from Row 1 on X3 / X4 v1 / X4 v2 (\"Classic\") inner menus to focus Back.\n");

    StoredNote n;
    n.name = "Welcome to XType";
    n.rtf = makeStarterRtf(s);
    n.words = countWordsInRtf(n.rtf);
    n.savedAt = nowSec > 300 ? nowSec - 300 : nowSec;
    n.syncedAt = 0;
    n.syncedWords = 0;
    g_store.notes.push_back(std::move(n));
  }

  {
    std::string s;
    appendKind(s, xcore::rt::Kind::Heading1);
    appendRich(s, "Morning pages\n");
    appendRich(s, "Three slow paragraphs before checking messages.\n\n");
    appendKind(s, xcore::rt::Kind::Numbered);
    appendRich(s, "Monochrome e-paper keeps every thought calm and distraction-free.\n");
    appendKind(s, xcore::rt::Kind::Numbered);
    appendRich(s, "Notes save cleanly as standard Rich Text (.rtf) files ready for Google Drive.\n");

    StoredNote n;
    n.name = "Morning pages";
    n.rtf = makeStarterRtf(s);
    n.words = countWordsInRtf(n.rtf);
    n.savedAt = nowSec > 3600 ? nowSec - 3600 : nowSec;
    n.syncedAt = nowSec > 3600 ? nowSec - 3500 : nowSec;
    n.syncedWords = n.words;
    g_store.notes.push_back(std::move(n));
  }

  {
    std::string s;
    appendKind(s, xcore::rt::Kind::Heading1);
    appendRich(s, "Field notes\n");
    appendRich(s, "Ideas for the train ride home:\n");
    appendKind(s, xcore::rt::Kind::Bullet);
    appendRich(s, "Finish Chapter 4 outline\n");
    appendKind(s, xcore::rt::Kind::Bullet);
    appendRich(s, "Try warm frontlight at dusk on X4 Pro\n");

    StoredNote n;
    n.name = "Field notes";
    n.rtf = makeStarterRtf(s);
    n.words = countWordsInRtf(n.rtf);
    n.savedAt = nowSec > 86400 ? nowSec - 86400 : nowSec;
    g_store.notes.push_back(std::move(n));
  }

  g_store.wifi.push_back({"Studio Wi-Fi", "demo-passphrase"});
  g_store.wifi.push_back({"Phone Hotspot", "demo-hotspot"});
  g_store.settings.fontFamily = 1;  // Sans
  g_store.settings.orientation = xcore::Orientation::Landscape;
  g_store.settings.lastNote.clear();
  g_store.settings.recent = {"Welcome to XType", "Morning pages", "Field notes"};
  saveStore();
}

void ensureLoaded() {
  if (g_store.loaded) return;
  g_store.loaded = true;
  const int len = js_load_state_len();
  if (len <= 0) {
    seedDefaults();
    return;
  }
  std::vector<char> buf(static_cast<size_t>(len) + 1, '\0');
  js_load_state_copy(buf.data(), len + 1);
  const std::string raw(buf.data(), static_cast<size_t>(len));
  if (raw.rfind("v=1\n", 0) != 0) {
    seedDefaults();
    return;
  }

  g_store.notes.clear();
  g_store.wifi.clear();
  g_store.settings = storage::Settings{};
  g_store.settings.recent.clear();

  size_t pos = 0;
  while (pos < raw.size()) {
    size_t nl = raw.find('\n', pos);
    if (nl == std::string::npos) nl = raw.size();
    const std::string line = raw.substr(pos, nl - pos);
    pos = nl + 1;
    const size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string k = line.substr(0, eq);
    const std::string v = line.substr(eq + 1);

    if (k == "fontSize") {
      const int fs = std::atoi(v.c_str());
      if (fs >= 0 && fs < xcore::kNumBodySizes) g_store.settings.fontSize = fs;
    } else if (k == "fontFamily") {
      g_store.settings.fontFamily = std::atoi(v.c_str());
    } else if (k == "orientation") {
      const int o = std::atoi(v.c_str());
      if (o >= 0 && o < xcore::kOrientationCount) {
        g_store.settings.orientation = static_cast<xcore::Orientation>(o);
      }
    } else if (k == "lastNote") {
      g_store.settings.lastNote = hexDecode(v);
    } else if (k == "cursor") {
      g_store.settings.cursor = static_cast<uint32_t>(std::strtoul(v.c_str(), nullptr, 10));
    } else if (k == "blOn") {
      g_store.settings.backlightOn = std::atoi(v.c_str()) != 0;
    } else if (k == "blBright") {
      g_store.settings.backlightBrightness = std::atoi(v.c_str());
    } else if (k == "blWarmth") {
      g_store.settings.backlightWarmth = std::atoi(v.c_str());
    } else if (k == "tz") {
      const std::string decoded = hexDecode(v);
      if (!decoded.empty()) g_store.tz = decoded;
    } else if (k == "driveSignedIn") {
      g_store.driveSignedIn = std::atoi(v.c_str()) != 0;
    } else if (k == "driveLastSyncedAt") {
      g_store.driveLastSyncedAt = static_cast<uint32_t>(std::strtoul(v.c_str(), nullptr, 10));
    } else if (k == "recent") {
      g_store.settings.recent.push_back(hexDecode(v));
    } else if (k == "wifi") {
      const size_t sep = v.find('|');
      if (sep != std::string::npos) {
        g_store.wifi.push_back({hexDecode(v.substr(0, sep)), hexDecode(v.substr(sep + 1))});
      }
    } else if (k == "note") {
      std::vector<std::string> parts;
      size_t start = 0;
      for (;;) {
        const size_t bar = v.find('|', start);
        if (bar == std::string::npos) {
          parts.push_back(v.substr(start));
          break;
        }
        parts.push_back(v.substr(start, bar - start));
        start = bar + 1;
      }
      if (parts.size() >= 6) {
        StoredNote n;
        n.name = hexDecode(parts[0]);
        n.rtf = hexDecode(parts[1]);
        n.words = static_cast<uint32_t>(std::strtoul(parts[2].c_str(), nullptr, 10));
        n.savedAt = static_cast<uint32_t>(std::strtoul(parts[3].c_str(), nullptr, 10));
        n.syncedAt = static_cast<uint32_t>(std::strtoul(parts[4].c_str(), nullptr, 10));
        n.syncedWords = static_cast<uint32_t>(std::strtoul(parts[5].c_str(), nullptr, 10));
        if (!n.name.empty()) g_store.notes.push_back(std::move(n));
      }
    }
  }
  if (g_store.notes.empty()) seedDefaults();
  setenv("TZ", g_store.tz.c_str(), 1);
  tzset();
}

StoredNote* findNote(const std::string& name) {
  ensureLoaded();
  for (auto& n : g_store.notes) {
    if (n.name == name) return &n;
  }
  return nullptr;
}

// --- Simulated BLE Keyboard State --------------------------------------------------

struct BleSim {
  bool running = false;
  bool connected = true;
  bool connecting = false;
  bool scanning = false;
  bool capsLock = false;
  uint32_t scanEndMs = 0;
  uint32_t connectStartMs = 0;
  std::string pendingAddr;
  std::vector<freeink::PairedDevice> paired;
  std::vector<freeink::DiscoveredDevice> discovered;
  std::string connectedName = "Demo Keyboard";
  std::string connectedAddr = "D0:1E:00:00:00:01";
  std::vector<xcore::KeyEvent> queue;
};

BleSim g_ble;

void initBleDefaults() {
  if (!g_ble.paired.empty()) return;
  freeink::PairedDevice d{};
  strlcpy(d.name, "Demo Keyboard", sizeof(d.name));
  strlcpy(d.addr, "D0:1E:00:00:00:01", sizeof(d.addr));
  g_ble.paired.push_back(d);
}

void pushStateToJs() {
  js_on_state(g_store.powerState.c_str(), (g_ble.running && g_ble.connected) ? 1 : 0, g_ble.connectedName.c_str(),
              g_store.driveSignedIn ? 1 : 0, g_store.driveWaitingApproval ? 1 : 0, g_store.settings.lastNote.c_str());
}

void pumpCommands() {
  char buf[64];
  while (js_pop_command(buf, sizeof(buf))) {
    const std::string cmd(buf);
    if (cmd == "btConnect") {
      initBleDefaults();
      g_ble.running = true;
      g_ble.connecting = false;
      g_ble.connected = true;
      if (g_ble.paired.empty()) {
        freeink::PairedDevice d{};
        strlcpy(d.name, "Demo Keyboard", sizeof(d.name));
        strlcpy(d.addr, "D0:1E:00:00:00:01", sizeof(d.addr));
        g_ble.paired.push_back(d);
      }
      g_ble.connectedName = g_ble.paired.front().name;
      g_ble.connectedAddr = g_ble.paired.front().addr;
      pushStateToJs();
    } else if (cmd == "btDisconnect") {
      g_ble.connected = false;
      g_ble.connecting = false;
      g_ble.connectedAddr.clear();
      g_ble.queue.clear();
      pushStateToJs();
    } else if (cmd == "driveApprove") {
      g_store.driveApproved = true;
      pushStateToJs();
    } else if (cmd == "capsOn") {
      g_ble.capsLock = true;
    } else if (cmd == "capsOff") {
      g_ble.capsLock = false;
    }
  }
}

void populateDiscovered() {
  g_ble.discovered.clear();
  freeink::DiscoveredDevice d1{};
  strlcpy(d1.name, "Demo Keyboard", sizeof(d1.name));
  strlcpy(d1.addr, "D0:1E:00:00:00:01", sizeof(d1.addr));
  d1.rssi = -42;
  d1.hasName = true;
  d1.hid = true;
  d1.connectable = true;
  g_ble.discovered.push_back(d1);

  freeink::DiscoveredDevice d2{};
  strlcpy(d2.name, "Cardputer BLE", sizeof(d2.name));
  strlcpy(d2.addr, "D0:1E:00:00:00:02", sizeof(d2.addr));
  d2.rssi = -58;
  d2.hasName = true;
  d2.hid = true;
  d2.connectable = true;
  g_ble.discovered.push_back(d2);
}

void updateBleTimers() {
  const uint32_t now = millis();
  if (g_ble.scanning) {
    if (now >= g_ble.scanEndMs) {
      g_ble.scanning = false;
    } else if (g_ble.discovered.empty() && g_ble.scanEndMs - now <= 9650) {
      populateDiscovered();
    }
  }
  if (g_ble.connecting && now - g_ble.connectStartMs >= 300) {
    g_ble.connecting = false;
    g_ble.connected = true;
    std::string pickedName = "Demo Keyboard";
    for (const auto& d : g_ble.discovered) {
      if (g_ble.pendingAddr == d.addr) {
        pickedName = d.name;
        break;
      }
    }
    for (const auto& p : g_ble.paired) {
      if (g_ble.pendingAddr == p.addr && p.name[0]) {
        pickedName = p.name;
        break;
      }
    }
    g_ble.connectedName = pickedName;
    g_ble.connectedAddr = g_ble.pendingAddr;
    bool already = false;
    for (const auto& p : g_ble.paired) {
      if (g_ble.pendingAddr == p.addr) {
        already = true;
        break;
      }
    }
    if (!already) {
      freeink::PairedDevice p{};
      strlcpy(p.name, pickedName.c_str(), sizeof(p.name));
      strlcpy(p.addr, g_ble.pendingAddr.c_str(), sizeof(p.addr));
      g_ble.paired.push_back(p);
    }
    BleHid.prioritizeBond(g_ble.pendingAddr.c_str());
    pushStateToJs();
  }
}

// --- Simulated Wi-Fi State ----------------------------------------------------------

bool g_wifiConnected = false;

}  // namespace

// --- Arduino.h implementation -------------------------------------------------------

uint32_t millis() {
  const double m = js_now_ms();
  return m < 0 ? 0 : static_cast<uint32_t>(m);
}

uint32_t micros() {
  const double m = js_now_ms();
  return m < 0 ? 0 : static_cast<uint32_t>(m * 1000.0);
}

void delay(uint32_t ms) {
  pumpCommands();
  js_wait_ms(ms);
  pumpCommands();
}

EmuSerial Serial;

void EmuSerial::print(const char* s) const {
  if (s && *s) js_log_line(s);
}

void EmuSerial::println(const char* s) const {
  if (s && *s) js_log_line(s);
}

int EmuSerial::printf(const char* fmt, ...) const {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  const int n = vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  js_log_line(buf);
  return n;
}

// --- BleKeyboardHost implementation -------------------------------------------------

namespace freeink {

bool BleKeyboardHost::isRunning() const { return g_ble.running; }
bool BleKeyboardHost::isConnected() const { return g_ble.running && g_ble.connected; }
bool BleKeyboardHost::isConnecting() const { return g_ble.running && g_ble.connecting; }
const char* BleKeyboardHost::connectedName() const { return g_ble.connectedName.c_str(); }
const char* BleKeyboardHost::connectedAddr() const { return g_ble.connectedAddr.c_str(); }

bool BleKeyboardHost::prioritizeBond(const char* addr) {
  if (!addr || !*addr) return false;
  for (size_t i = 0; i < g_ble.paired.size(); ++i) {
    if (std::strcmp(g_ble.paired[i].addr, addr) == 0) {
      if (i > 0) {
        const freeink::PairedDevice chosen = g_ble.paired[i];
        g_ble.paired.erase(g_ble.paired.begin() + static_cast<ptrdiff_t>(i));
        g_ble.paired.insert(g_ble.paired.begin(), chosen);
      }
      return true;
    }
  }
  return false;
}

uint8_t BleKeyboardHost::pairedCount() const { return static_cast<uint8_t>(g_ble.paired.size()); }

const PairedDevice& BleKeyboardHost::paired(uint8_t index) const {
  static const PairedDevice kEmpty{};
  return index < g_ble.paired.size() ? g_ble.paired[index] : kEmpty;
}

bool BleKeyboardHost::forget(const char* addr) {
  if (!addr) return false;
  for (size_t i = 0; i < g_ble.paired.size(); ++i) {
    if (std::strcmp(g_ble.paired[i].addr, addr) == 0) {
      if (g_ble.connected && g_ble.connectedAddr == g_ble.paired[i].addr) {
        g_ble.connected = false;
        g_ble.connectedAddr.clear();
        g_ble.queue.clear();
        pushStateToJs();
      }
      g_ble.paired.erase(g_ble.paired.begin() + static_cast<ptrdiff_t>(i));
      return true;
    }
  }
  return false;
}

bool BleKeyboardHost::startScan(uint32_t durationMs) {
  g_ble.scanning = true;
  g_ble.scanEndMs = millis() + (durationMs > 0 ? durationMs : 10000);
  g_ble.discovered.clear();
  return true;
}

void BleKeyboardHost::stopScan() { g_ble.scanning = false; }
bool BleKeyboardHost::isScanning() const { return g_ble.scanning; }
uint8_t BleKeyboardHost::deviceCount() const { return static_cast<uint8_t>(g_ble.discovered.size()); }

const DiscoveredDevice& BleKeyboardHost::device(uint8_t index) const {
  static const DiscoveredDevice kEmpty{};
  return index < g_ble.discovered.size() ? g_ble.discovered[index] : kEmpty;
}

void BleKeyboardHost::releaseScanResults() { g_ble.discovered.clear(); }

bool BleKeyboardHost::connect(const char* addr) {
  if (!addr || !*addr) return false;
  g_ble.connecting = true;
  g_ble.connected = false;
  g_ble.connectStartMs = millis();
  g_ble.pendingAddr = addr;
  return true;
}

bool BleKeyboardHost::takePairingPasskey(uint32_t&) { return false; }
bool BleKeyboardHost::takeConnectFailure(char*, size_t) { return false; }

BleKeyboardHost BleHid;

}  // namespace freeink

// --- keyboard:: implementation ------------------------------------------------------

namespace keyboard {

bool begin() {
  initBleDefaults();
  g_ble.running = true;
  pushStateToJs();
  return true;
}

bool end() {
  g_ble.running = false;
  g_ble.scanning = false;
  g_ble.queue.clear();
  pushStateToJs();
  return true;
}

bool running() { return g_ble.running; }

void poll() {
  pumpCommands();
  updateBleTimers();
  int k = 0, ch = 0, ctrl = 0, alt = 0, shift = 0, rep = 0;
  while (js_pop_key(&k, &ch, &ctrl, &alt, &shift, &rep)) {
    if (!g_ble.running || !g_ble.connected) continue;
    xcore::KeyEvent ev;
    ev.key = static_cast<xcore::Key>(k);
    ev.ch = static_cast<char>(ch);
    ev.ctrl = ctrl != 0;
    ev.alt = alt != 0;
    ev.shift = shift != 0;
    ev.repeat = rep != 0;
    g_ble.queue.push_back(ev);
  }
}

bool pop(xcore::KeyEvent& ev) {
  if (g_ble.queue.empty()) return false;
  ev = g_ble.queue.front();
  g_ble.queue.erase(g_ble.queue.begin());
  return true;
}

void cancelRepeat() {}
bool connected() { return BleHid.isConnected(); }
const char* connectedName() { return BleHid.connectedName(); }
bool capsLock() { return g_ble.capsLock; }
bool hasPairedDevices() { return BleHid.pairedCount() > 0; }

}  // namespace keyboard

// --- console:: implementation -------------------------------------------------------

namespace console {
bool poll(xcore::KeyEvent&) { return false; }
}  // namespace console

// --- hw:: implementation ------------------------------------------------------------

namespace hw {

void confirmWake() {}

bool begin() {
  g_isPro = js_is_pro() != 0;
  std::memset(g_fb, 0xFF, sizeof(g_fb));
  g_store.powerState = "active";
  ensureLoaded();
  pushStateToJs();
  return true;
}

bool hasTouch() { return g_isPro; }
bool hasFrontlight() { return g_isPro; }
bool hasFrontlightWarmth() { return g_isPro; }
#ifdef XTYPE_EMU_X3
bool launcherPresent() { return false; }
#else
bool launcherPresent() { return !g_isPro; }
#endif
bool otherAppPresent() { return true; }

void setFrontlight(bool on, int brightness, int warmth) {
  g_flOn = on && g_isPro;
  g_flBright = std::clamp(brightness, 0, 100);
  g_flWarmth = std::clamp(warmth, 0, 100);
}

void setFastFrames(int) {}
int defaultFastFrames() {
#ifdef XTYPE_EMU_X3
  return 11;
#else
  return g_isPro ? 12 : 4;
#endif
}

xcore::Canvas& canvas() { return g_canvas; }
const uint8_t* frameBuffer() { return g_fb; }

void restoreFrameBuffer(const uint8_t* saved) {
  if (saved) std::memcpy(g_fb, saved, sizeof(g_fb));
}

void show(Refresh mode) {
  const int w = g_canvas.width();
  const int h = g_canvas.height();
  const xcore::Orientation orient = g_canvas.orientation();
  // Colors in little-endian RGBA uint32_t (bytes: R, G, B, A):
  // E-paper white (#f7f6f1), crisp ink (#151513).
  constexpr uint32_t kPaper = 0xFFF1F6F7u;
  constexpr uint32_t kInk = 0xFF131515u;

  for (int y = 0; y < h; ++y) {
    uint32_t* dst = &g_rgba[y * w];
    for (int x = 0; x < w; ++x) {
      int px = x;
      int py = y;
      switch (orient) {
        case xcore::Orientation::Portrait:
          px = y;
          py = xcore::Canvas::kPanelH - 1 - x;
          break;
        case xcore::Orientation::Landscape:
          break;
        case xcore::Orientation::PortraitFlipped:
          px = xcore::Canvas::kPanelW - 1 - y;
          py = x;
          break;
        case xcore::Orientation::LandscapeFlipped:
          px = xcore::Canvas::kPanelW - 1 - x;
          py = xcore::Canvas::kPanelH - 1 - y;
          break;
      }
      const bool isWhite = (g_fb[py * xcore::Canvas::kPanelStride + (px >> 3)] & (0x80u >> (px & 7))) != 0;
      dst[x] = isWhite ? kPaper : kInk;
    }
  }
  js_on_frame(reinterpret_cast<const uint8_t*>(g_rgba), w, h, static_cast<int>(orient), static_cast<int>(mode),
              g_flOn ? 1 : 0, g_flBright, g_flWarmth);
  pushStateToJs();
}

void idle() {}

void parkPanel() {}

bool pollButton(xcore::KeyEvent& ev) {
  pumpCommands();
  int k = 0, rep = 0;
  if (!js_pop_button(&k, &rep)) return false;
  ev = xcore::KeyEvent{};
  ev.key = static_cast<xcore::Key>(k);
  ev.repeat = rep != 0;
  return true;
}

void drainBackButtons() {
  // Drain only pending button presses; keep typed keyboard queue intact.
  int k = 0, rep = 0;
  while (js_pop_button(&k, &rep)) {}
}

void registerInputTask() {}
void notifyInput() {}
void waitInput(uint32_t maxMs) { delay(maxMs); }

void setPowerSaving(bool) {}
void setBleActive(bool) {}

bool pollTouch(TouchEvent& ev) {
  if (!g_isPro) return false;
  int flags = 0;
  uint32_t atMs = 0;
  if (!js_pop_touch(&ev.nx, &ev.ny, &ev.endNx, &ev.endNy, &flags, &atMs)) return false;
  ev.atMs = atMs;
  ev.longPress = (flags & 1) != 0;
  ev.swipe = (flags & 2) != 0;
  ev.holdMove = (flags & 4) != 0;
  ev.holdEnd = (flags & 8) != 0;
  return true;
}

bool touchDown(float& nx, float& ny) {
  if (!g_isPro) return false;
  return js_read_pointer(&nx, &ny) != 0;
}

int batteryPercent() { return 92; }

uint32_t freeHeap() { return g_isPro ? 4194304u : 180000u; }
uint32_t largestFreeBlock() { return g_isPro ? 2097152u : 96000u; }

[[noreturn]] void deepSleep() {
  g_store.powerState = "sleeping";
  pushStateToJs();
  for (;;) delay(100);
}

[[noreturn]] void restart() {
  g_store.powerState = "restarting";
  pushStateToJs();
  for (;;) delay(100);
}

[[noreturn]] void exitToLauncher() {
  g_store.powerState = "launcher";
  g_canvas.clear();
  xcore::ui::drawStatusBar(g_canvas, "Xteink Launcher", "92%");
  xcore::ui::drawMessage(g_canvas, "Exited to Xteink Launcher",
                         "On hardware, this reboots into the stock launcher.\n\nUse the Wake / Return button in the "
                         "simulator panel to boot back into XType.");
  show(Refresh::Clean);
  for (;;) delay(100);
}

bool switchToOtherApp() {
  g_store.powerState = "crosspoint";
  g_canvas.clear();
  xcore::ui::drawStatusBar(g_canvas, "CrossPoint Reader", "92%");
  xcore::ui::drawMessage(g_canvas, "Switched to CrossPoint Reader",
                         "On a dual-boot device, this reboots directly into the other firmware slot.\n\nUse Wake / "
                         "Return to XType in the simulator panel to switch back.");
  show(Refresh::Clean);
  for (;;) delay(100);
}

}  // namespace hw

// --- storage:: implementation -------------------------------------------------------

namespace storage {

bool begin() {
  ensureLoaded();
  return true;
}

SelfTest selfTest(int) { return {}; }

bool noteExists(const std::string& name) { return findNote(name) != nullptr; }

std::vector<std::string> listNotes() {
  ensureLoaded();
  std::vector<std::string> names;
  names.reserve(g_store.notes.size());
  for (const auto& n : g_store.notes) names.push_back(n.name);
  std::sort(names.begin(), names.end(), xcore::nameLess);
  return names;
}

LoadResult loadNote(const std::string& name, xcore::TextBuffer& buf) {
  buf.clear();
  const StoredNote* n = findNote(name);
  if (!n) return LoadResult::NotFound;

  struct Ctx {
    xcore::TextBuffer* buf;
    bool full = false;
  } ctx{&buf};
  xcore::rtf::Reader reader(
      [](void* p, const char* data, size_t len) {
        auto* c = static_cast<Ctx*>(p);
        if (!c->full && !c->buf->insert(c->buf->size(), data, len)) c->full = true;
      },
      &ctx);
  reader.feed(n->rtf.data(), n->rtf.size());
  reader.finish();
  if (ctx.full) {
    buf.clear();
    return LoadResult::TooLarge;
  }
  g_store.settings.lastNote = name;
  pushStateToJs();
  return LoadResult::Ok;
}

bool saveNote(const std::string& name, const xcore::TextBuffer& buf) {
  ensureLoaded();
  std::string rtf = serializeRtf(buf);
  const uint32_t words = countWordsInRtf(rtf);
  StoredNote* n = findNote(name);
  if (n) {
    n->rtf = std::move(rtf);
    n->words = words;
  } else {
    StoredNote created;
    created.name = name;
    created.rtf = std::move(rtf);
    created.words = words;
    g_store.notes.push_back(std::move(created));
  }
  saveStore();
  return true;
}

bool hasMarkdownNotes() { return false; }
int convertMarkdownNotes(xcore::TextBuffer&) { return 0; }

bool clockValid() { return true; }
uint32_t now() { return js_epoch_sec(); }
void clockSynced() {}
void clockCheckpoint() {}

std::string timezone() {
  ensureLoaded();
  return g_store.tz;
}

bool setTimezone(const std::string& tz) {
  ensureLoaded();
  g_store.tz = tz.empty() ? "UTC0" : tz;
  setenv("TZ", g_store.tz.c_str(), 1);
  tzset();
  saveStore();
  return true;
}

std::string formatWhen(uint32_t when, bool compact) {
  if (when == 0) return {};
  ensureLoaded();
  const time_t t = static_cast<time_t>(when);
  struct tm tm {};
  localtime_r(&t, &tm);
  char buf[40];
  const int hour12 = tm.tm_hour % 12 == 0 ? 12 : tm.tm_hour % 12;
  const char* ampm = tm.tm_hour < 12 ? "AM" : "PM";
  static const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  if (compact) {
    snprintf(buf, sizeof(buf), "%02d/%02d/%02d %d:%02d %s", tm.tm_mon + 1, tm.tm_mday, tm.tm_year % 100, hour12,
             tm.tm_min, ampm);
  } else {
    snprintf(buf, sizeof(buf), "%s %d, %d:%02d %s", kMonths[tm.tm_mon], tm.tm_mday, hour12, tm.tm_min, ampm);
  }
  return buf;
}

std::string formatDate(uint32_t when) {
  if (when == 0) return {};
  ensureLoaded();
  const time_t t = static_cast<time_t>(when);
  struct tm tm {};
  localtime_r(&t, &tm);
  static const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  char buf[32];
  snprintf(buf, sizeof(buf), "%s %02d, %04d", kMonths[tm.tm_mon], tm.tm_mday, tm.tm_year + 1900);
  return buf;
}

std::string formatTime12(uint32_t when) {
  if (when == 0) return {};
  ensureLoaded();
  const time_t t = static_cast<time_t>(when);
  struct tm tm {};
  localtime_r(&t, &tm);
  const int hour12 = tm.tm_hour % 12 == 0 ? 12 : tm.tm_hour % 12;
  const char* ampm = tm.tm_hour < 12 ? "AM" : "PM";
  char buf[16];
  snprintf(buf, sizeof(buf), "%02d:%02d %s", hour12, tm.tm_min, ampm);
  return buf;
}

std::vector<NoteInfo> noteInfos(const std::vector<std::string>& names) {
  std::vector<NoteInfo> out(names.size());
  for (size_t i = 0; i < names.size(); ++i) {
    if (const StoredNote* n = findNote(names[i])) {
      out[i].words = n->words;
      out[i].savedAt = n->savedAt;
      out[i].syncedAt = n->syncedAt;
      out[i].syncedWords = n->syncedWords;
    }
  }
  return out;
}

bool recordSaved(const std::string& name, uint32_t words, uint32_t when) {
  StoredNote* n = findNote(name);
  if (!n) return false;
  n->words = words;
  if (when > 0) n->savedAt = when;
  saveStore();
  return true;
}

bool recordSynced(const std::vector<SyncRecord>& records) {
  ensureLoaded();
  for (const auto& rec : records) {
    if (StoredNote* n = findNote(rec.name)) {
      n->syncedAt = rec.when;
      n->syncedWords = rec.words;
    }
  }
  saveStore();
  return true;
}

bool renameNote(const std::string& from, const std::string& to) {
  if (from == to || to.empty() || findNote(to)) return false;
  StoredNote* n = findNote(from);
  if (!n) return false;
  n->name = to;
  if (g_store.settings.lastNote == from) g_store.settings.lastNote = to;
  saveStore();
  pushStateToJs();
  return true;
}

bool deleteNote(const std::string& name) {
  ensureLoaded();
  const size_t before = g_store.notes.size();
  g_store.notes.erase(
      std::remove_if(g_store.notes.begin(), g_store.notes.end(),
                     [&](const StoredNote& n) { return n.name == name; }),
      g_store.notes.end());
  if (g_store.notes.size() == before) return false;
  if (g_store.settings.lastNote == name) {
    g_store.settings.lastNote.clear();
    g_store.settings.cursor = 0;
  }
  g_store.settings.recent.erase(
      std::remove(g_store.settings.recent.begin(), g_store.settings.recent.end(), name),
      g_store.settings.recent.end());
  saveStore();
  pushStateToJs();
  return true;
}

Settings loadSettings() {
  ensureLoaded();
  return g_store.settings;
}

bool saveSettings(const Settings& s) {
  ensureLoaded();
  g_store.settings = s;
  saveStore();
  pushStateToJs();
  return true;
}

std::vector<WifiCredential> loadWifi() {
  ensureLoaded();
  return g_store.wifi;
}

void rememberWifi(const WifiCredential& net) {
  ensureLoaded();
  g_store.wifi.erase(
      std::remove_if(g_store.wifi.begin(), g_store.wifi.end(),
                     [&](const WifiCredential& w) { return w.ssid == net.ssid; }),
      g_store.wifi.end());
  g_store.wifi.insert(g_store.wifi.begin(), net);
  if (g_store.wifi.size() > static_cast<size_t>(kMaxWifiNetworks)) {
    g_store.wifi.resize(static_cast<size_t>(kMaxWifiNetworks));
  }
  saveStore();
}

void forgetWifi(const std::string& ssid) {
  ensureLoaded();
  const size_t before = g_store.wifi.size();
  g_store.wifi.erase(
      std::remove_if(g_store.wifi.begin(), g_store.wifi.end(), [&](const WifiCredential& w) { return w.ssid == ssid; }),
      g_store.wifi.end());
  if (g_store.wifi.size() != before) saveStore();
}

}  // namespace storage

// --- net:: implementation -----------------------------------------------------------

namespace net {

std::vector<Network> scan() {
  delay(220);
  return {
      {"Studio Wi-Fi", -46, false},
      {"Coffee Shop", -67, false},
      {"Phone Hotspot", -74, false},
  };
}

ConnectResult connect(const std::string& ssid, const std::string&, uint32_t, CancelFn cancel) {
  for (int i = 0; i < 6; ++i) {
    if (cancel && cancel()) return ConnectResult::Cancelled;
    delay(45);
  }
  if (ssid.empty()) return ConnectResult::NotFound;
  g_wifiConnected = true;
  return ConnectResult::Connected;
}

bool connected() { return g_wifiConnected; }

void off() { g_wifiConnected = false; }

bool syncClock(const char*, bool alreadyValid, uint32_t, CancelFn, bool* fresh, bool* cancelled) {
  if (cancelled) *cancelled = false;
  if (fresh) *fresh = !alreadyValid;
  return true;
}

Response request(const char*, const String&, const String&, const char*, const String&) { return {}; }
Response upload(const char*, const String&, const String&, const char*, FsFile&, size_t) { return {}; }

}  // namespace net

// --- drive:: implementation ---------------------------------------------------------

namespace drive {

bool configured() { return true; }

bool signedIn() {
  ensureLoaded();
  return g_store.driveSignedIn;
}

void signOut() {
  ensureLoaded();
  g_store.driveSignedIn = false;
  g_store.driveLastSyncedAt = 0;
  g_store.driveWaitingApproval = false;
  g_store.driveApproved = false;
  saveStore();
  pushStateToJs();
}

uint32_t lastSyncedAt() {
  ensureLoaded();
  uint32_t at = g_store.driveLastSyncedAt;
  for (const auto& n : g_store.notes) {
    if (n.syncedAt > at) at = n.syncedAt;
  }
  return at;
}

void noteRenamed(const std::string&, const std::string&) {}
void noteDeleted(const std::string&) {}

Result sync(Ui& ui, const char*) {
  ensureLoaded();
  Result res;
  if (!g_store.driveSignedIn) {
    g_store.driveWaitingApproval = true;
    g_store.driveApproved = false;
    pushStateToJs();
    ui.showSignIn("https://www.google.com/device", "XTYP-DEMO");
    while (!g_store.driveApproved) {
      if (ui.cancelled()) {
        g_store.driveWaitingApproval = false;
        pushStateToJs();
        res.message = "Google Drive sign-in cancelled.";
        return res;
      }
      delay(40);
    }
    g_store.driveWaitingApproval = false;
    g_store.driveSignedIn = true;
    saveStore();
    pushStateToJs();
  }

  const std::vector<std::string> names = storage::listNotes();
  std::vector<storage::SyncRecord> synced;
  const uint32_t nowSec = storage::now();
  for (size_t i = 0; i < names.size(); ++i) {
    if (ui.cancelled()) {
      res.message = "Sync cancelled.";
      return res;
    }
    char line[160];
    snprintf(line, sizeof(line), "Uploading %zu of %zu: %s", i + 1, names.size(), names[i].c_str());
    ui.status(line);
    delay(220);
    const std::vector<storage::NoteInfo> infos = storage::noteInfos({names[i]});
    const uint32_t words = infos.empty() ? 0 : infos.front().words;
    synced.push_back({names[i], words, nowSec});
    ++res.uploaded;
  }
  storage::recordSynced(synced);
  if (nowSec != 0) g_store.driveLastSyncedAt = nowSec;
  saveStore();
  res.ok = true;
  res.message = "Synced " + std::to_string(res.uploaded) + (res.uploaded == 1 ? " note" : " notes") +
                " to simulated Google Drive (local browser storage).";
  return res;
}

}  // namespace drive

// --- Entrypoint ---------------------------------------------------------------------

int main() {
  App app;
  app.begin();
  app.run();
  return 0;
}
