// mk9-lauta (2026-11-13): what the game asks its operating system for, the same on Windows and on Linux: where the
// game is (everything it writes lives beside it, as in the Windows release's folder), files by path, this process's
// own arguments, and starting another process (a session's game, the update, the way back).
#pragma once

#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

// The PC builds, Windows' and Linux's (not the Switch's): what the two share (the installer, this PC's defaults, the
// overlay's controller and close, the updater...).
#if defined(_WIN32) || ((defined(__linux__) || defined(__APPLE__)) && !defined(__SWITCH__))
#define MK9_PC 1
#else
#define MK9_PC 0
#endif

namespace mk9::platform {

// The running executable, and its folder (the game's: cache, logs, saves, its settings).
std::filesystem::path ExePath();
std::filesystem::path ExeDir();

// fopen by path (UTF-16 on Windows, as the paths are; bytes on Linux).
std::FILE* OpenFile(const std::filesystem::path& path, const char* mode);

// Replaces `to` with `from` in one step (on the same volume): a download or a file written aside, put in place.
bool ReplaceFile(const std::filesystem::path& from, const std::filesystem::path& to);

// This process's arguments after the executable's own, as UTF-8.
std::vector<std::string> OwnArguments();

// Starts `exe` with `args` (UTF-8; quoted as each system needs) in `dir`, on its own: it outlives this process.
bool StartDetached(const std::filesystem::path& exe, const std::vector<std::string>& args,
                   const std::filesystem::path& dir);

// The local time of `t` (localtime_s on Windows, localtime_r on Linux).
inline std::tm LocalTime(std::time_t t) {
  std::tm out{};
#if defined(_WIN32)
  localtime_s(&out, &t);
#else
  localtime_r(&t, &out);
#endif
  return out;
}

// The program a player starts (Linux: the AppImage's file when the game runs from one, not its mounted inside).
std::filesystem::path LaunchPath();

#if defined(__ANDROID__)
// mk9-lauta (2026-12-15): Android's own windows. InstallPackage: the system's installer on a downloaded APK (the
// player confirms; the first time Android asks to allow installs from MK9). ShareLogs: the "MK9 logs" menu (the newest
// logs and dumps, to any app). OpenUrl: a page in the browser.
bool InstallPackage(const std::filesystem::path& apk);
bool ShareLogs();
// mk9-lauta (2026-12-16): Android's thermal status, its headroom and the battery's temperature, as a log line's text
// ("thermal 1 (light), headroom 0.62, battery 41.3 C"); empty elsewhere. A few milliseconds (a call into Java):
// not for the game thread.
std::string ThermalState();
// mk9-lauta (2026-12-16): Android's network now ("wifi", "mobile", "ethernet", "vpn", "other", "none"); empty
// elsewhere. A call into Java: not for the game thread.
std::string NetworkType();
// mk9-lauta (2026-12-22): how the game's processes ended since the last start that asked, for mk9_last_exit.h: a line
// each, the newest first. A call into Java that reads files: not for the game thread.
std::string LastExits();
// mk9-lauta (2026-12-25), for mk9_start_guard.h: the kind of the last end Android knows of ("ok", "memory", "freeze",
// "crash"; empty: it does not say); and the game started again as StartDetached does it, but after a failure of its own
// (what the guard left is for the next start to read).
std::string LastExitKind();
bool StartAgain(const std::vector<std::string>& args);
// The disc's image the player chose while Android ended the game behind its picker, once ("": none).
std::string PickedBefore();
bool OpenUrl(const std::string& url);
// mk9-lauta (2026-12-23): the game out of the screen (mk9_background.h; any thread). KeepRunning: a notification says
// what goes on, and Android lets the process run for it, `minutes` at most (called again, the words change).
// StopRunning: nothing goes on any more. Notify: news, in a notification with a sound (the player back in the game takes
// it away). channel: what Android calls them in its settings. AskToNotify: the first time, Android asks the player
// whether the game may show notifications (13 or newer). RestartWaits: StartDetached was called with the game out of
// the screen, and Android starts it again when the player comes back.
bool KeepRunning(const std::string& channel, const std::string& title, const std::string& text, int minutes);
bool StopRunning();
bool Notify(const std::string& channel, const std::string& title, const std::string& text);
bool AskToNotify();
bool RestartWaits();
// mk9-lauta (2026-12-23): what the phone's camera takes of the screen, in the window's pixels (none on most phones held
// upright; at a side when they are turned). Asked again once a second: the phone may be turned over. The UI thread.
struct ScreenRect {
  int left, top, right, bottom;
  bool operator==(const ScreenRect&) const = default;
};
const std::vector<ScreenRect>& Cutouts();
// mk9-lauta (2026-12-26): whether a keyboard is plugged or paired: without one the options leave out what is about its
// keys. Asked again once a second. The UI thread.
bool HasKeyboard();
// mk9-lauta (2026-12-26): GameActivity keeps the logo over the screen until there is a picture in it (true), and again
// when a window before the game's closes (false). Any thread; it does nothing when it is so already.
void PictureShown(bool shown);
// mk9-lauta (2026-12-23): a file the APK carries (its assets, tools/android/build_apk.ps1); empty: none of that name.
std::vector<char> PackagedFile(const char* name);
#endif

// A path in an environment variable (UTF-16 on Windows: a folder with accents comes whole); empty: not set.
std::filesystem::path EnvPath(const char* name);

// mk9-lauta (2026-12-24, issue #26): RecompLauncher started the game (RECOMPLAUNCHER=1, app/recomplauncher.json). It
// installs the new versions itself, so the game's own updater stays out of the way.
bool ByLauncher();

// mk9-lauta (2026-11-17, issue #12): portable mode. With a portable.txt next to the executable (and no --user_data_root
// given), the player's data (the profile's saves, the achievements, the shader cache) goes to a user_data folder
// beside it instead of Documents\mk9 (Linux: ~/.local/share/mk9). The first time, what the usual folder holds is
// copied there (not the cache). user_data_root / cache_root: the SDK's choice, changed in place. What it did, for the
// log once logging is up: PortableNote().
// mk9-lauta (2026-12-24, issue #26): the same with the folder RecompLauncher gives for what a game makes
// (RECOMPLAUNCHER_DATA: recompdata, in the game's folder), whose saves it backs up. From then on it is that folder
// however the game is started.
void ApplyPortable(std::filesystem::path& user_data_root, std::filesystem::path& cache_root, bool cache_given);
const std::string& PortableNote();

}  // namespace mk9::platform
