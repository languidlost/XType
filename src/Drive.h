// Google Drive backup: OAuth device flow (approve on a phone) and one-way upload
// of new and changed notes into a Drive folder named "XType".
#pragma once
#include <cstdint>
#include <string>

namespace drive {

// Callbacks from the sync run into the UI.
struct Ui {
  virtual ~Ui() = default;
  // One-line progress ("Uploading 3 of 12: Chapter one").
  virtual void status(const char* line) = 0;
  // Show the sign-in screen: a QR code for `url` and the code to type there.
  virtual void showSignIn(const char* url, const char* userCode) = 0;
  // Polled during waits; true aborts the sync.
  virtual bool cancelled() = 0;
};

enum class FailureKind { None, Cancelled, Network, Wifi, Auth, Config, Storage, Server };

struct Result {
  bool ok = false;
  int uploaded = 0;
  int unchanged = 0;
  int failed = 0;
  FailureKind failureKind = FailureKind::None;
  std::string title;    // short screen title on failure (empty uses default)
  std::string message;  // what to tell the user (always set)
};

// True if /XType/config.json holds a client id and secret.
bool configured();

// Runs a full sync. Wi-Fi must be connected and the clock set.
Result sync(Ui& ui, const char* wifiSsid = nullptr);

// Call after a note is renamed on the card: keeps its Drive file associated, and
// has the next sync rename that file instead of uploading a second copy.
void noteRenamed(const std::string& from, const std::string& to);

// Call after a note is deleted on the card: drops its local sync manifest entry
// (leaving any file in Google Drive untouched) so a future note with the same
// name will not overwrite that Drive file.
void noteDeleted(const std::string& name);

// Disconnects from Google Drive: forgets the sign-in and which Drive folder and
// files the notes went to. The next sync shows the QR code again, and whichever
// Google account signs in then gets a copy of every note. Files already in the
// old account's Drive are left alone.
void signOut();
bool signedIn();
uint32_t lastSyncedAt();

}  // namespace drive
