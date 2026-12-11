// In-game updates for the Windows build.
//
// The game checks GitHub for a newer release, offers it, downloads it with progress and a cancel,
// verifies it against the sha256 GitHub publishes for the asset, stages it, and then swaps itself
// through a helper pass of its own exe (--apply-update) because a running exe cannot overwrite itself.
//
// Nothing in here may block the game starting: the check and the download run on their own thread and
// the menu only reads flags. A failure is a quiet line, never a dialog.
#pragma once
#include <string>

namespace upd {

struct Info {
  std::string version;      // "3.19.53"
  std::string build;        // "b1"
  std::string title;
  std::string url;          // the asset the game would download
  std::string asset;        // its name
  std::string sha;          // sha256 as GitHub publishes it, lowercase hex
  long long size = 0;       // bytes
  bool exeOnly = false;     // the small asset is enough for this install
  bool fullAlso = false;    // a full package exists for this release
  std::string fullUrl, fullAsset, fullSha;
  long long fullSize = 0;
};

enum Phase {
  PH_IDLE = 0, PH_CHECKING, PH_OFFER, PH_DOWNLOADING, PH_READY, PH_FAILED, PH_UPTODATE
};

struct State {
  int phase = PH_IDLE;
  long long done = 0, total = 0;
  float kbps = 0.0f;
  std::string msg;          // one plain line for the panel
  std::string version, build, title;   // what is on offer
  long long size = 0;
  bool exeOnly = false;
};

void init(const std::string& gameDir);      // once, after the exe's folder is known
// test only: pretend this build is another version, so the check can be exercised against the real
// releases without waiting for a newer one to exist
void debugSetCurrent(const std::string& version, const std::string& build);
// capture only: put the panel into a given phase so a screenshot can show it without a real release
void debugFakeOffer(int phase, const char* version, const char* build, long long size, bool exeOnly, const char* title);
const char* version();                      // "3.19.53"
const char* build();                        // "b1"
const char* marker();                       // "MAZEBOUND-BUILD:v3.19.53-b1", embedded in the exe

void startCheck(bool force);                // spawns the worker; no-op if one is running
void startDownload();                       // download the offered asset
void cancelDownload();
bool installNow(std::string& why);          // stage + spawn the helper; true if the game should exit
void discardStaged();                       // forget a staged package (after a failed apply)
State state();                              // copy, safe to call every frame
bool available();                           // cheap: is there something to install
void tick();                                // called once a frame: prunes the backups after a good start
int runApply(const std::string& gameDir, int pid);   // the helper pass; never returns to the game

}  // namespace upd
