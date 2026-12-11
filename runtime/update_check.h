#pragma once
#include <cstdint>
#include <string>

// Update check: reads the latest public release of the project on GitHub (one HTTPS request,
// nothing about the player is sent) and compares its tag with this build's version.
// At start when [Updates] check_at_startup is on (the default); "Check now" in F1 > System.
// Installing (update_install.cpp) happens only when the player asks for it.

enum class UpdateState { Idle, Checking, UpToDate, Available, Failed };

struct UpdateInfo
{
    UpdateState state = UpdateState::Idle;
    std::string latest;   // tag of the latest release, e.g. "v1.2.0"
    std::string message;  // what to show for the state (error text, "development build", ...)
};

// False where the program cannot ask GitHub: Android (no HTTPS code there yet). Menus can hide
// "Check now" and the startup check setting. True elsewhere (Linux too, where the check fails).
bool Update_CanCheck();
// Starts a check on a background thread (does nothing while one runs). At start-up it is
// skipped when the setting is off, for scripted test runs, and for builds without a release
// version. Android (!Update_CanCheck): the startup check only writes one log line, and
// Update_CheckNow sets the state Failed with a message at once.
void Update_CheckAtStartup();
void Update_CheckNow();
UpdateInfo Update_Get();
// A newer release that the player did not skip or dismiss in this session.
bool Update_ShouldNotify();
void Update_Dismiss();          // "Later": hide it until the next start
void Update_SkipThisVersion();  // never mention this release again (saved in config.ini)
void Update_OpenPage();         // the release's page on GitHub in the web browser
// Once per run, for the in-game notice: true with the text when a newer release was found.
bool Update_TakeNotice(std::string& title, std::string& detail);
// "owner/repository" on GitHub that the check reads.
const char* Update_RepoName();
// True if a is a newer release version than b: "v1.2.0" and "v1.1.3". False if one of them is not
// a release version.
bool Update_IsNewer(const std::string& a, const std::string& b);
// This build's version (BKR_UPDATE_VERSION overrides it in tests).
std::string Update_CurrentVersion();

// ---- Installing (update_install.cpp) ----
// "Download and install": the release's zip and its .sha256 from the release's GitHub page,
// checked, unpacked into update/ next to the exe, then installed by a restart: the program
// files are swapped (the old ones kept until the next start), and game/, config.ini, saves,
// the built game and the player's shader cache stay.
enum class InstallState { Idle, Downloading, Verifying, Extracting, Ready, Failed };

struct InstallInfo
{
    InstallState state = InstallState::Idle;
    std::string version;   // the release being installed
    std::string message;   // what to show (progress text, error, "ready")
    uint64_t done = 0, total = 0;   // download bytes (total 0 while unknown)
};

// True where the program can download and install a release itself: Windows. False on Linux (no
// download and no install code there yet) and on Android (a new APK replaces the app). The menus
// then offer only the download page.
bool Update_CanInstall();
void Update_Download();          // the release Update_Get() found; does nothing while one runs, or if !Update_CanInstall()
void Update_CancelDownload();
InstallInfo Update_InstallGet();
// Installs the downloaded release and restarts the game. Returns only if this fails. In that case
// it restores the old version, and err contains the reason.
bool Update_RestartToInstall(std::string& err);
// Early in main(): installs an update that was downloaded but not yet installed and restarts
// (does not return then); afterwards removes the old version's files in the background.
void Update_InstallPendingAtStart();
