#include "Drive.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <SDCardManager.h>

#include <cctype>
#include <cstring>
#include <vector>

#include "Net.h"
#include "Storage.h"
#include "xcore/Util.h"

#if __has_include("OAuthDefaults.h")
#include "OAuthDefaults.h"
#endif

namespace drive {

namespace {

constexpr const char* kDeviceCodeUrl = "https://oauth2.googleapis.com/device/code";
constexpr const char* kTokenUrl = "https://oauth2.googleapis.com/token";
// drive.file: the app can only see and change files it created itself. It is
// also the only Drive scope Google allows for the device flow.
constexpr const char* kScope = "https://www.googleapis.com/auth/drive.file";
constexpr const char* kFilesUrl = "https://www.googleapis.com/drive/v3/files";
constexpr const char* kUploadUrl = "https://www.googleapis.com/upload/drive/v3/files";
constexpr const char* kFolderName = "XType";
constexpr const char* kFolderMime = "application/vnd.google-apps.folder";
constexpr const char* kNoteMime = "application/rtf";
constexpr const char* kNoteFormat = "rtf";  // what the files recorded in the manifest hold
constexpr const char* kForm = "application/x-www-form-urlencoded";
constexpr const char* kJson = "application/json; charset=UTF-8";
constexpr int kMaxPollNetworkErrors = 5;

struct Config {
  String clientId;
  String clientSecret;
};

struct Session {
  Config cfg;
  String accessToken;
  Ui* ui = nullptr;
  std::string wifiSsid;
};

struct ErrorInfo {
  FailureKind kind = FailureKind::None;
  std::string title;
  std::string body;
};

#ifndef XTYPE_DEFAULT_GOOGLE_CLIENT_ID
#define XTYPE_DEFAULT_GOOGLE_CLIENT_ID ""
#endif
#ifndef XTYPE_DEFAULT_GOOGLE_CLIENT_SECRET
#define XTYPE_DEFAULT_GOOGLE_CLIENT_SECRET ""
#endif

#if __has_include("OAuthDefaults.h")
String decodeDefault(const uint8_t* enc, size_t len) {
  String out;
  out.reserve(len);
  for (size_t i = 0; i < len; ++i) {
    const uint8_t mask = static_cast<uint8_t>(
        drive_defaults::kMaskBase + i * drive_defaults::kMaskStep);
    out += static_cast<char>(enc[i] ^ mask);
  }
  return out;
}
#endif

bool loadConfig(Config& cfg) {
  FsFile f = SdMan.open(storage::kConfigPath, O_RDONLY);
  if (f) {
    JsonDocument doc;
    const DeserializationError err = deserializeJson(doc, f);
    f.close();
    if (!err) {
      cfg.clientId = doc["google_client_id"] | "";
      cfg.clientSecret = doc["google_client_secret"] | "";
      cfg.clientId.trim();
      cfg.clientSecret.trim();
    }
  }
  if (cfg.clientId.length() == 0 || cfg.clientSecret.length() == 0) {
    cfg.clientId = XTYPE_DEFAULT_GOOGLE_CLIENT_ID;
    cfg.clientSecret = XTYPE_DEFAULT_GOOGLE_CLIENT_SECRET;
    cfg.clientId.trim();
    cfg.clientSecret.trim();
  }
#if __has_include("OAuthDefaults.h")
  if (cfg.clientId.length() == 0 || cfg.clientSecret.length() == 0) {
    if (drive_defaults::kClientIdLen > 0 && drive_defaults::kClientSecretLen > 0) {
      cfg.clientId = decodeDefault(drive_defaults::kClientIdEnc, drive_defaults::kClientIdLen);
      cfg.clientSecret =
          decodeDefault(drive_defaults::kClientSecretEnc, drive_defaults::kClientSecretLen);
      cfg.clientId.trim();
      cfg.clientSecret.trim();
    }
  }
#endif
  return cfg.clientId.length() > 0 && cfg.clientSecret.length() > 0;
}

String enc(const String& v) { return String(xcore::urlEncode(std::string(v.c_str())).c_str()); }

bool containsIgnoreCase(const char* haystack, const char* needle) {
  if (!haystack || !needle || !*needle) return false;
  const size_t nlen = strlen(needle);
  for (const char* p = haystack; *p; ++p) {
    size_t i = 0;
    while (i < nlen && p[i] &&
           std::tolower(static_cast<unsigned char>(p[i])) == std::tolower(static_cast<unsigned char>(needle[i]))) {
      ++i;
    }
    if (i == nlen) return true;
  }
  return false;
}

std::string connectedOn(const Session& s) {
  return s.wifiSsid.empty() ? std::string("Wi-Fi is connected") : "Connected to \"" + s.wifiSsid + "\"";
}

ErrorInfo unexpectedReply() {
  return {FailureKind::Network, "Unexpected reply",
          "Got an unexpected reply instead of Google Drive.\n\nIf you're on hotel or cafe Wi-Fi, it may need a "
          "browser login. Try switching to a phone hotspot under Wi-Fi."};
}

ErrorInfo describe(const Session& s, const net::Response& r) {
  if (r.status < 0) {
    switch (r.error) {
      case net::ErrorKind::WifiLost:
        return {FailureKind::Wifi, "Wi-Fi disconnected",
                "Lost the Wi-Fi connection during sync.\n\nMove closer to your router or hotspot, or switch to "
                "another network under Wi-Fi, then try again."};
      case net::ErrorKind::DnsFailed:
        return {FailureKind::Network, "No internet access",
                connectedOn(s) + ", but couldn't look up Google Drive.\n\nCheck that this network has internet "
                                 "access (open a webpage on your phone to clear any login page), or switch to a phone "
                                 "hotspot under Wi-Fi."};
      case net::ErrorKind::TlsCert:
        return {FailureKind::Network, "Secure connection blocked",
                connectedOn(s) + ", but the secure connection to Google was rejected.\n\nHotel or cafe Wi-Fi login "
                                 "pages or a wrong clock can cause this. Try a phone hotspot or another network under "
                                 "Wi-Fi."};
      case net::ErrorKind::TlsHandshake:
        return {FailureKind::Network, "Couldn't connect securely",
                connectedOn(s) + ", but the secure handshake with Google Drive failed.\n\nTry again in a moment. If it "
                                 "keeps happening, switch to a phone hotspot or another network under Wi-Fi."};
      case net::ErrorKind::ConnectFailed:
        return {FailureKind::Network, "Can't reach Google Drive",
                connectedOn(s) + ", but Google Drive didn't answer.\n\nCheck that this network has internet access "
                                 "and isn't blocking Google, or switch to a phone hotspot under Wi-Fi."};
      case net::ErrorKind::ConnectionLost:
        return {FailureKind::Network, "Connection dropped",
                "The connection to Google Drive cut out mid-transfer.\n\nTry syncing again—notes already uploaded were "
                "saved. If it keeps dropping, move closer to your router or switch networks under Wi-Fi."};
      case net::ErrorKind::Timeout:
        return {FailureKind::Network, "Google Drive timed out",
                connectedOn(s) + ", but Google Drive took too long to respond.\n\nTry again in a moment, move closer "
                                 "to your router, or switch to a faster network under Wi-Fi."};
      case net::ErrorKind::LowMemory:
        return {FailureKind::Storage, "Low memory during sync",
                "XType ran low on memory while opening a secure connection.\n\nTry sleeping and waking XType (hold "
                "Power, then wake) and syncing again from the Home screen."};
      case net::ErrorKind::None:
      case net::ErrorKind::Unknown:
        break;
    }
    return {FailureKind::Network, "Network error",
            connectedOn(s) + ", but couldn't talk to Google Drive.\n\nTry again in a moment, or switch to a phone "
                             "hotspot or another network under Wi-Fi."};
  }

  JsonDocument doc;
  const bool parsed = !deserializeJson(doc, r.body);
  const char* msg = nullptr;
  const char* reason = nullptr;
  if (parsed) {
    msg = doc["error"]["message"] | static_cast<const char*>(nullptr);
    if (!msg) msg = doc["error_description"] | static_cast<const char*>(nullptr);
    if (!msg && doc["error"].is<const char*>()) msg = doc["error"].as<const char*>();
    reason = doc["error"]["errors"][0]["reason"] | static_cast<const char*>(nullptr);
  }

  if (r.status == 401) {
    return {FailureKind::Auth, "Google sign-in expired",
            "Google didn't accept this device's saved sign-in.\n\nOpen Sync / Save, choose Disconnect Google Drive, "
            "and sync again to sign in fresh."};
  }
  if (r.status == 403) {
    if (containsIgnoreCase(msg, "quota") || containsIgnoreCase(reason, "storageQuotaExceeded")) {
      return {FailureKind::Server, "Google Drive is full",
              "Your Google Drive storage is full.\n\nFree up space in Google Drive, then try syncing again."};
    }
    return {FailureKind::Auth, "Google Drive refused access",
            "Google Drive denied access to backup files.\n\nOpen Sync / Save, choose Disconnect Google Drive, and sync "
            "again to grant access fresh."};
  }
  if (r.status == 429 || (r.status >= 500 && r.status <= 599)) {
    return {FailureKind::Server, "Google Drive is busy",
            "Google Drive had a temporary server error.\n\nWait a minute and try syncing again."};
  }

  std::string body;
  if (msg && *msg) {
    body = "Google Drive couldn't complete the request: ";
    std::string detail = msg;
    if (detail.size() > 140) detail.resize(140);
    body += detail;
    if (body.back() != '.') body += '.';
  } else {
    char buf[64];
    snprintf(buf, sizeof(buf), "Google Drive returned an unexpected error (HTTP %d).", r.status);
    body = buf;
  }
  body += "\n\nTry syncing again, or disconnect and reconnect Google Drive under Sync / Save.";
  return {FailureKind::Server, "Google Drive error", body};
}

// Waits `ms`, polling for cancel. Returns false if cancelled.
bool waitMs(Session& s, uint32_t ms) {
  const uint32_t start = millis();
  while (millis() - start < ms) {
    if (s.ui->cancelled()) return false;
    delay(50);
  }
  return true;
}

// --- OAuth ---------------------------------------------------------------------

// Device flow: show a code, wait for the user to approve it on another device.
bool deviceSignIn(Session& s, ErrorInfo& err) {
  s.ui->status("Contacting Google...");
  const String body = "client_id=" + enc(s.cfg.clientId) + "&scope=" + enc(kScope);
  const net::Response r = net::request("POST", kDeviceCodeUrl, "", kForm, body);
  if (!r.ok()) {
    err = describe(s, r);
    return false;
  }
  JsonDocument doc;
  if (deserializeJson(doc, r.body)) {
    err = unexpectedReply();
    return false;
  }
  const String deviceCode = doc["device_code"] | "";
  const String userCode = doc["user_code"] | "";
  const String url = doc["verification_url"] | "https://www.google.com/device";
  uint32_t intervalMs = (doc["interval"] | 5) * 1000u;
  const uint32_t expiresMs = (doc["expires_in"] | 1800) * 1000u;
  if (!deviceCode.length() || !userCode.length()) {
    err = unexpectedReply();
    return false;
  }
  s.ui->showSignIn(url.c_str(), userCode.c_str());

  const String pollBody = "client_id=" + enc(s.cfg.clientId) + "&client_secret=" + enc(s.cfg.clientSecret) +
                          "&device_code=" + enc(deviceCode) +
                          "&grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code";
  const uint32_t start = millis();
  int networkErrors = 0;
  while (millis() - start < expiresMs) {
    if (!waitMs(s, intervalMs)) {
      err = {FailureKind::Cancelled, "Sync cancelled", "Sign-in cancelled."};
      return false;
    }
    const net::Response p = net::request("POST", kTokenUrl, "", kForm, pollBody);
    if (p.status < 0) {
      if (++networkErrors > kMaxPollNetworkErrors) {
        err = describe(s, p);
        return false;
      }
      continue;
    }
    networkErrors = 0;
    JsonDocument tok;
    if (deserializeJson(tok, p.body)) continue;
    const String access = tok["access_token"] | "";
    if (access.length()) {
      const String refresh = tok["refresh_token"] | "";
      if (!refresh.length()) {
        err = {FailureKind::Auth, "Google sign-in failed",
               "Google did not return a refresh token.\n\nTry syncing again and make sure you approve access on the "
               "phone."};
        return false;
      }
      storage::saveRefreshToken(refresh.c_str());
      s.accessToken = access;
      return true;
    }
    const String error = tok["error"] | "";
    if (error == "authorization_pending") continue;
    if (error == "slow_down") {
      intervalMs += 5000;
      continue;
    }
    if (error == "access_denied") {
      err = {FailureKind::Auth, "Sign-in declined",
             "Sign-in was declined on the phone.\n\nRun sync again when you're ready to connect Google Drive."};
    } else if (error == "expired_token") {
      err = {FailureKind::Auth, "Sign-in code expired", "The sign-in code expired.\n\nRun sync again for a new one."};
    } else {
      err = describe(s, p);
    }
    return false;
  }
  err = {FailureKind::Auth, "Sign-in code expired", "The sign-in code expired.\n\nRun sync again for a new one."};
  return false;
}

enum class RefreshOutcome { Ok, NeedSignIn, Error };

RefreshOutcome refreshAccess(Session& s, ErrorInfo& err) {
  const std::string refresh = storage::loadRefreshToken();
  if (refresh.empty()) return RefreshOutcome::NeedSignIn;
  const String body = "client_id=" + enc(s.cfg.clientId) + "&client_secret=" + enc(s.cfg.clientSecret) +
                      "&refresh_token=" + enc(refresh.c_str()) + "&grant_type=refresh_token";
  const net::Response r = net::request("POST", kTokenUrl, "", kForm, body);
  JsonDocument doc;
  const bool parsed = !deserializeJson(doc, r.body);
  if (r.ok() && parsed) {
    s.accessToken = doc["access_token"] | "";
    if (s.accessToken.length()) return RefreshOutcome::Ok;
  }
  // invalid_grant: the token was revoked or has expired; sign in again.
  if (parsed && String(doc["error"] | "") == "invalid_grant") {
    storage::saveRefreshToken("");
    return RefreshOutcome::NeedSignIn;
  }
  err = describe(s, r);
  return RefreshOutcome::Error;
}

bool authorize(Session& s, ErrorInfo& err) {
  switch (refreshAccess(s, err)) {
    case RefreshOutcome::Ok:
      return true;
    case RefreshOutcome::Error:
      return false;
    case RefreshOutcome::NeedSignIn:
      break;
  }
  return deviceSignIn(s, err);
}

// --- Drive API -------------------------------------------------------------------

// API call that renews the access token once if Google rejects it.
net::Response api(Session& s, const char* method, const String& url, const char* contentType, const String& body) {
  net::Response r = net::request(method, url, s.accessToken, contentType, body);
  if (r.status == 401) {
    ErrorInfo ignored;
    if (refreshAccess(s, ignored) == RefreshOutcome::Ok) r = net::request(method, url, s.accessToken, contentType, body);
  }
  return r;
}

net::Response apiUpload(Session& s, const String& url, FsFile& file, size_t size) {
  net::Response r = net::upload("PATCH", url, s.accessToken, kNoteMime, file, size);
  if (r.status == 401) {
    ErrorInfo ignored;
    if (refreshAccess(s, ignored) == RefreshOutcome::Ok && file.seekSet(0)) {
      r = net::upload("PATCH", url, s.accessToken, kNoteMime, file, size);
    }
  }
  return r;
}

// Quotes a value for a Drive search query (q=) string literal.
String queryLiteral(const String& v) {
  String out = "'";
  for (size_t i = 0; i < v.length(); ++i) {
    const char c = v[i];
    if (c == '\'' || c == '\\') out += '\\';
    out += c;
  }
  out += "'";
  return out;
}

// Finds a file id by search query; "" if none. `ok` is false on an API error.
String findOne(Session& s, const String& query, bool& ok, ErrorInfo& err) {
  const String url = String(kFilesUrl) + "?spaces=drive&pageSize=1&fields=files(id)&q=" + enc(query);
  const net::Response r = api(s, "GET", url, nullptr, "");
  ok = r.ok();
  if (!ok) {
    err = describe(s, r);
    return "";
  }
  JsonDocument doc;
  if (deserializeJson(doc, r.body)) return "";
  return doc["files"][0]["id"] | "";
}

String createFile(Session& s, const String& name, const char* mime, const String& parent, ErrorInfo& err) {
  JsonDocument meta;
  meta["name"] = name;
  meta["mimeType"] = mime;
  if (parent.length()) meta["parents"][0] = parent;
  String body;
  serializeJson(meta, body);
  const net::Response r = api(s, "POST", String(kFilesUrl) + "?fields=id", kJson, body);
  if (!r.ok()) {
    err = describe(s, r);
    return "";
  }
  JsonDocument doc;
  if (deserializeJson(doc, r.body)) {
    err = unexpectedReply();
    return "";
  }
  const String id = doc["id"] | "";
  if (!id.length()) err = unexpectedReply();
  return id;
}

// Returns the id of a usable "XType" folder: the remembered one if it still
// exists, else one found by name, else a new one.
String ensureFolder(Session& s, const String& remembered, ErrorInfo& err) {
  if (remembered.length()) {
    const net::Response r = api(s, "GET", String(kFilesUrl) + "/" + enc(remembered) + "?fields=id,trashed", nullptr, "");
    if (r.ok()) {
      JsonDocument doc;
      if (!deserializeJson(doc, r.body) && !(doc["trashed"] | false)) return remembered;
    } else if (r.status != 404) {
      err = describe(s, r);
      return "";
    }
  }
  bool ok = false;
  const String query = "name = " + queryLiteral(kFolderName) + " and mimeType = " + queryLiteral(kFolderMime) +
                       " and trashed = false";
  const String found = findOne(s, query, ok, err);
  if (!ok) return "";
  if (found.length()) return found;
  return createFile(s, kFolderName, kFolderMime, "", err);
}

// Checksum, length and word count of a note file, in one pass.
bool fileChecksum(const std::string& path, uint32_t& crc, uint32_t& size, uint32_t& words) {
  FsFile f = SdMan.open(path.c_str(), O_RDONLY);
  if (!f) return false;
  char chunk[512];
  crc = 0;
  size = 0;
  for (;;) {
    const int n = f.read(chunk, sizeof(chunk));
    if (n < 0) {
      f.close();
      return false;
    }
    if (n == 0) break;
    crc = xcore::crc32Update(crc, chunk, static_cast<size_t>(n));
    size += static_cast<uint32_t>(n);
  }
  f.close();
  words = storage::countWordsInFile(path);
  return true;
}

bool saveManifest(JsonDocument& manifest) {
  const std::string tmp = std::string(storage::kSyncPath) + ".tmp";
  FsFile f = SdMan.open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC);
  if (!f) return false;
  bool ok = serializeJson(manifest, f) > 0;
  ok = ok && f.sync();
  ok = f.close() && ok;
  if (!ok) {
    SdMan.remove(tmp.c_str());
    return false;
  }
  return SdMan.replaceFile(tmp.c_str(), storage::kSyncPath);
}

void loadManifest(JsonDocument& manifest) {
  SdMan.recoverWrittenFile(storage::kSyncPath);
  FsFile f = SdMan.open(storage::kSyncPath, O_RDONLY);
  if (f) {
    if (deserializeJson(manifest, f)) manifest.clear();
    f.close();
  }
  if (!manifest["files"].is<JsonObject>()) manifest["files"].to<JsonObject>();
}

// Uploads one note. Returns true on success and records it in the manifest.
bool uploadNote(Session& s, JsonDocument& manifest, const String& folderId, const std::string& name, uint32_t crc,
                uint32_t size, ErrorInfo& err) {
  const String driveName = String(name.c_str()) + ".rtf";
  JsonObject files = manifest["files"].as<JsonObject>();
  String id = files[name.c_str()]["id"] | "";

  // The note was renamed on the device since it was last uploaded: give the
  // Drive file its new name, so the rename does not leave a second copy behind.
  if (id.length() && (files[name.c_str()]["rename"] | false)) {
    JsonDocument meta;
    meta["name"] = driveName;
    String body;
    serializeJson(meta, body);
    const net::Response r = api(s, "PATCH", String(kFilesUrl) + "/" + enc(id) + "?fields=id", kJson, body);
    if (r.status == 404) {
      id = "";  // gone from Drive: upload as a new file under the new name
    } else if (!r.ok()) {
      err = describe(s, r);
      return false;
    }
  }

  for (int attempt = 0; attempt < 2; ++attempt) {
    if (!id.length()) {
      // No record of this note: adopt a same-named file already in the folder
      // (e.g. after the SD card's sync record was lost) before creating one.
      bool ok = false;
      const String query = "name = " + queryLiteral(driveName) + " and " + queryLiteral(folderId) +
                           " in parents and trashed = false";
      id = findOne(s, query, ok, err);
      if (!ok) return false;
      if (!id.length()) id = createFile(s, driveName, kNoteMime, folderId, err);
      if (!id.length()) return false;
    }
    FsFile f = SdMan.open(storage::notePath(name).c_str(), O_RDONLY);
    if (!f) {
      err = {FailureKind::Storage, "Could not read note",
             "Could not read \"" + name + "\" from the SD card.\n\nCheck that the card is seated properly."};
      return false;
    }
    const String url = String(kUploadUrl) + "/" + enc(id) + "?uploadType=media&fields=id";
    const net::Response r = apiUpload(s, url, f, size);
    f.close();
    if (r.ok()) {
      JsonObject entry = files[name.c_str()].to<JsonObject>();  // also clears a pending rename
      entry["id"] = id;
      entry["crc"] = crc;
      entry["size"] = size;
      return true;
    }
    if (r.status == 404 && attempt == 0) {
      id = "";  // deleted on Drive: make a new file
      continue;
    }
    err = describe(s, r);
    return false;
  }
  return false;
}

}  // namespace

void noteRenamed(const std::string& from, const std::string& to) {
  JsonDocument manifest;
  loadManifest(manifest);
  JsonObject files = manifest["files"].as<JsonObject>();
  JsonObject old = files[from.c_str()].as<JsonObject>();
  if (old.isNull()) return;  // never uploaded: nothing on Drive to rename
  files[to.c_str()].set(old);
  files[to.c_str()]["rename"] = true;
  files.remove(from.c_str());
  saveManifest(manifest);
}

void noteDeleted(const std::string& name) {
  JsonDocument manifest;
  loadManifest(manifest);
  JsonObject files = manifest["files"].as<JsonObject>();
  if (files[name.c_str()].isNull()) return;
  files.remove(name.c_str());
  saveManifest(manifest);
}

bool configured() {
  Config cfg;
  return loadConfig(cfg);
}

bool signedIn() { return !storage::loadRefreshToken().empty(); }

void signOut() {
  storage::saveRefreshToken("");
  // The folder and file ids on record belong to the account being left. Without
  // them the next sync finds or makes the folder in whichever account signs in,
  // and uploads every note to it. Files already in the old account's Drive stay
  // where they are.
  JsonDocument manifest;
  loadManifest(manifest);
  manifest["files"].to<JsonObject>();
  manifest["folderId"] = "";
  manifest["lastSyncAt"] = 0;
  saveManifest(manifest);
}

uint32_t lastSyncedAt() {
  JsonDocument manifest;
  loadManifest(manifest);
  uint32_t at = manifest["lastSyncAt"] | 0u;
  if (at != 0) return at;
  // Backward-compatible fallback for sync.json written before lastSyncAt existed.
  JsonObject files = manifest["files"].as<JsonObject>();
  for (JsonPair kv : files) {
    const uint32_t fileAt = kv.value()["at"] | 0u;
    if (fileAt > at) at = fileAt;
  }
  return at;
}

Result sync(Ui& ui, const char* wifiSsid) {
  Result res;
  Session s;
  s.ui = &ui;
  if (wifiSsid) s.wifiSsid = wifiSsid;
  if (!loadConfig(s.cfg)) {
    res.failureKind = FailureKind::Config;
    res.title = "Google Drive not set up";
    res.message = "Google sign-in is not set up yet. Add your client ID and secret to /XType/config.json on the SD "
                  "card (see the setup guide).";
    return res;
  }

  ErrorInfo err;
  if (!authorize(s, err)) {
    res.failureKind = err.kind;
    res.title = err.title;
    res.message = err.body;
    return res;
  }
  if (ui.cancelled()) {
    res.failureKind = FailureKind::Cancelled;
    res.title = "Sync cancelled";
    res.message = "Sync cancelled.";
    return res;
  }

  ui.status("Checking the Drive folder...");
  JsonDocument manifest;
  loadManifest(manifest);
  const String folderId = ensureFolder(s, manifest["folderId"] | "", err);
  if (!folderId.length()) {
    if (err.body.empty()) {
      res.failureKind = FailureKind::Network;
      res.title = "Could not open Drive folder";
      res.message = "Could not find or create the XType folder in Google Drive.\n\nTry syncing again.";
    } else {
      res.failureKind = err.kind;
      res.title = err.title;
      res.message = err.body;
    }
    return res;
  }
  if (String(manifest["format"] | "") != kNoteFormat) {
    // The records are of the Markdown files of earlier versions. Those stay in
    // Drive as they are; the notes go up again as new Rich Text files.
    manifest["files"].to<JsonObject>();
    manifest["format"] = kNoteFormat;
  }
  if (String(manifest["folderId"] | "") != folderId) {
    // A different folder means the recorded file ids belong to the old one.
    manifest["files"].to<JsonObject>();
    manifest["folderId"] = folderId;
  }

  const std::vector<std::string> notes = storage::listNotes();

  // Drop records of notes that no longer exist on the card.
  {
    JsonObject files = manifest["files"].as<JsonObject>();
    std::vector<std::string> stale;
    for (JsonPair kv : files) {
      const std::string key = kv.key().c_str();
      bool present = false;
      for (const auto& n : notes) present = present || n == key;
      if (!present) stale.push_back(key);
    }
    for (const auto& key : stale) files.remove(key.c_str());
  }

  // Work out what needs uploading first, so progress can say "3 of 7".
  struct Pending {
    std::string name;
    uint32_t crc;
    uint32_t size;
    uint32_t words;
  };
  std::vector<Pending> pending;
  // What to show in the menus afterwards: when each note's Drive copy was last
  // known to match the card, and how many words it had.
  std::vector<storage::SyncRecord> synced;
  for (const auto& name : notes) {
    uint32_t crc = 0;
    uint32_t size = 0;
    uint32_t words = 0;
    if (!fileChecksum(storage::notePath(name), crc, size, words)) {
      ++res.failed;
      if (err.body.empty()) {
        err = {FailureKind::Storage, "Could not read note",
               "Could not read \"" + name + "\" from the SD card.\n\nCheck that the card is seated properly."};
      }
      continue;
    }
    JsonObject entry = manifest["files"][name.c_str()].as<JsonObject>();
    const bool same = !entry.isNull() && String(entry["id"] | "").length() > 0 && (entry["crc"] | 0u) == crc &&
                      (entry["size"] | 0u) == size && !(entry["rename"] | false);
    if (same) {
      ++res.unchanged;
      // Uploaded by a build that did not record the time: the copies match now.
      if (entry["at"].isNull()) entry["at"] = storage::now();
      synced.push_back({name, words, entry["at"] | 0u});
    } else {
      pending.push_back({name, crc, size, words});
    }
  }

  bool cancelled = false;
  for (size_t i = 0; i < pending.size(); ++i) {
    if (ui.cancelled()) {
      cancelled = true;
      break;
    }
    char line[160];
    snprintf(line, sizeof(line), "Uploading %u of %u: %s", static_cast<unsigned>(i + 1),
             static_cast<unsigned>(pending.size()), pending[i].name.c_str());
    ui.status(line);
    if (uploadNote(s, manifest, folderId, pending[i].name, pending[i].crc, pending[i].size, err)) {
      ++res.uploaded;
      const uint32_t at = storage::now();
      manifest["files"][pending[i].name.c_str()]["at"] = at;
      synced.push_back({pending[i].name, pending[i].words, at});
      // Record progress after every file so an interrupted sync resumes where it stopped.
      saveManifest(manifest);
    } else {
      ++res.failed;
      if (err.kind == FailureKind::Network || err.kind == FailureKind::Wifi || err.kind == FailureKind::Auth ||
          err.kind == FailureKind::Server || err.kind == FailureKind::Storage) {
        break;
      }
    }
  }
  const bool ok = !cancelled && res.failed == 0;
  if (ok) {
    const uint32_t syncedNow = storage::now();
    if (syncedNow != 0) manifest["lastSyncAt"] = syncedNow;
  }
  saveManifest(manifest);
  storage::recordSynced(synced);

  if (cancelled) {
    res.failureKind = FailureKind::Cancelled;
    res.title = "Sync cancelled";
    res.message = "Sync cancelled. " + std::to_string(res.uploaded) +
                  (res.uploaded == 1 ? " note uploaded before stopping." : " notes uploaded before stopping.");
  } else if (res.failed > 0) {
    res.failureKind = err.kind == FailureKind::None ? FailureKind::Network : err.kind;
    res.title = err.title.empty() ? "Google Drive" : err.title;
    if (res.uploaded > 0) {
      res.message = "Uploaded " + std::to_string(res.uploaded) +
                    (res.uploaded == 1 ? " note" : " notes") + " before stopping.\n\n" + err.body;
    } else {
      res.message = err.body;
    }
  } else if (res.uploaded == 0) {
    res.message = "Everything is already backed up (" + std::to_string(res.unchanged) +
                  (res.unchanged == 1 ? " note)." : " notes).");
  } else {
    res.message = std::to_string(res.uploaded) + " uploaded, " + std::to_string(res.unchanged) + " already up to date.";
  }
  res.ok = ok;
  return res;
}

}  // namespace drive
