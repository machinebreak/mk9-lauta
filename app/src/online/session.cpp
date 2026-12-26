// MK9 online: a room's session started anew (session.h).

#include "online/session.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
// after windows.h
#include <shellapi.h>
#else
// mk9-lauta (2026-11-13): Linux (mk9_platform.h)
#include <unistd.h>

#include "mk9_background.h"
#include "mk9_platform.h"
#include "mk9_start_guard.h"
#endif

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <mutex>
#include <sstream>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>

#include "online/lobby.h"

REXCVAR_DECLARE(std::string, mk9_online_name);

namespace mk9::session {
namespace {

#if defined(_WIN32)
// A command line's argument: UTF-16 on Windows (CreateProcessW), UTF-8 bytes on Linux (execve).
using Arg = std::wstring;
#define MK9_ARG(text) L##text
std::wstring PathArg(const std::filesystem::path& p) { return p.wstring(); }

std::filesystem::path ExeDir() {
  wchar_t path[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, path, MAX_PATH);
  return std::filesystem::path(path).parent_path();
}

std::wstring Wide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  std::wstring w(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
  return w;
}

// An argument as CommandLineToArgvW reads it back.
std::wstring Quote(const std::wstring& arg) {
  if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos) return arg;
  std::wstring out = L"\"";
  size_t slashes = 0;
  for (wchar_t c : arg) {
    if (c == L'\\') {
      ++slashes;
      continue;
    }
    if (c == L'"') out.append(slashes * 2 + 1, L'\\');
    else out.append(slashes, L'\\');
    slashes = 0;
    out.push_back(c);
  }
  out.append(slashes * 2, L'\\');
  out.push_back(L'"');
  return out;
}
#else
using Arg = std::string;
#define MK9_ARG(text) text
std::string PathArg(const std::filesystem::path& p) { return p.string(); }
std::filesystem::path ExeDir() { return platform::ExeDir(); }
std::string Wide(const std::string& s) { return s; }  // UTF-8 as it is
#endif

// This game's own options, without a session's (nor a test's way into one: mk9_online_test, nor the files a test's
// run writes: the game started again would write over them), nor those in dropping, which the caller gives again: the
// command line's parser (CLI11) refuses an option given twice, and then takes none of them (a spectator started this
// way with two user_data_root came up offline, on the default lobby).
// This process's arguments after the executable's.
std::vector<Arg> ProcessArgs() {
#if defined(_WIN32)
  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  std::vector<std::wstring> out;
  for (int i = 1; argv && i < argc; ++i) out.push_back(argv[i]);
  if (argv) LocalFree(argv);
  return out;
#else
  return platform::OwnArguments();
#endif
}

std::vector<Arg> OwnOptions(std::initializer_list<const Arg::value_type*> dropping = {}) {
  static const Arg::value_type* const kTestOutputs[] = {
      MK9_ARG("--mk9_check_log"),  MK9_ARG("--mk9_rand_log"),   MK9_ARG("--mk9_native_log"),
      MK9_ARG("--mk9_script_log"), MK9_ARG("--mk9_state_hash"), MK9_ARG("--mk9_input_record"),
      MK9_ARG("--mk9_snapshot_s")};
  std::vector<Arg> out;
  for (const Arg& a : ProcessArgs()) {
    if (a.rfind(MK9_ARG("--mk9_net_room"), 0) == 0 || a.rfind(MK9_ARG("--mk9_net_role"), 0) == 0 ||
        a.rfind(MK9_ARG("--mk9_online_name"), 0) == 0 || a.rfind(MK9_ARG("--mk9_online_show"), 0) == 0 ||
        a.rfind(MK9_ARG("--mk9_online_test="), 0) == 0 || a.find(MK9_ARG("online_session")) != Arg::npos ||
        a.rfind(MK9_ARG("--mk9_net_replay"), 0) == 0 || a.rfind(MK9_ARG("--mk9_lobby_by_address"), 0) == 0 ||
        a.rfind(MK9_ARG("--mk9_net_local_players"), 0) == 0 || a.rfind(MK9_ARG("--mk9_net_peers"), 0) == 0 ||
        a.rfind(MK9_ARG("--mk9_net_id"), 0) == 0 || a.rfind(MK9_ARG("--mk9_net_koth"), 0) == 0 ||
        a.rfind(MK9_ARG("--mk9_net_afk"), 0) == 0 ||
        a.rfind(MK9_ARG("--mk9_skip_logos"), 0) == 0 ||
        std::any_of(std::begin(kTestOutputs), std::end(kTestOutputs),
                    [&](const Arg::value_type* o) { return a.rfind(o, 0) == 0; }) ||
        std::any_of(dropping.begin(), dropping.end(), [&](const Arg::value_type* o) { return a.rfind(o, 0) == 0; })) {
      continue;
    }
    out.push_back(a);
  }
  // mk9-lauta (2026-11-13): this connection's DNS does not know the lobby's name: the next game goes to its address
  // from the start (lobby.h ByAddress), its /ice included (a session that asked by name ran with no TURN)
  if (lobby::ByAddress()) out.push_back(MK9_ARG("--mk9_lobby_by_address=true"));
  return out;
}

#if defined(_WIN32)
[[noreturn]] void Start(const std::vector<std::wstring>& options, const char* what, const std::string& = {}) {
  const std::filesystem::path dir = ExeDir();
  wchar_t exe[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  std::wstring line = Quote(exe);
  for (const std::wstring& o : options) line += L" " + Quote(o);
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  std::vector<wchar_t> buffer(line.begin(), line.end());
  buffer.push_back(L'\0');
  if (CreateProcessW(exe, buffer.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &startup, &process)) {
    // mk9-lauta (2026-11-23): the new game may come to the front (this one is there now): its window raises itself
    AllowSetForegroundWindow(process.dwProcessId);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    REXLOG_INFO("[session] {}: the game starts again", what);
  } else {
    REXLOG_ERROR("[session] {}: the game could not start again (error {})", what, GetLastError());
  }
  rex::FlushLogging();
  TerminateProcess(GetCurrentProcess(), 0);
  for (;;) Sleep(1000);
}
#else
[[noreturn]] void Start(const std::vector<std::string>& options, const char* what,
                        [[maybe_unused]] const std::string& room = {}) {
  // the program the player started (an AppImage's own file, not its mount, which goes away with this game)
  if (platform::StartDetached(platform::LaunchPath(), options, ExeDir())) {
    REXLOG_INFO("[session] {}: the game starts again", what);
#if defined(__ANDROID__)
    // mk9-lauta (2026-12-15): Android's start again ends this process itself, once the game is in front
    // (GameActivity.restartWith); a game in the background waits here for the player to come back
    rex::FlushLogging();
    background::StartsAgain(room);
#endif
  } else {
    REXLOG_ERROR("[session] {}: the game could not start again", what);
  }
  rex::FlushLogging();
  start_guard::EndedWell();
  _exit(0);
}
#endif

}  // namespace

void Launch(const std::string& room, bool host, const std::string& name, const std::string& title, bool listed,
            int players, const std::vector<std::string>& machines, const std::string& id, bool koth) {
  // a profile made anew: every game starts from the same save (the role's own, so games on one PC do not share it;
  // mk9-lauta 2026-11-17: a guest of a room of more than two, its place's)
  std::string folder = host ? "online_session_host" : "online_session_guest";
  if (!host && machines.size() > 2) {
    const auto place = std::find(machines.begin(), machines.end(), id);
    if (place != machines.end() && place - machines.begin() > 1) {
      folder += std::to_string(place - machines.begin());
    }
  }
  const std::filesystem::path profile = ExeDir() / folder;
  std::error_code ec;
  std::filesystem::remove_all(profile, ec);
  std::filesystem::create_directories(profile, ec);
  std::vector<Arg> options = OwnOptions({MK9_ARG("--user_data_root")});
  options.push_back(MK9_ARG("--mk9_net_room=") + Wide(room));
  options.push_back(Arg(MK9_ARG("--mk9_net_role=")) + (host ? MK9_ARG("host") : MK9_ARG("guest")));
  options.push_back(MK9_ARG("--mk9_online_name=") + Wide(name));
  if (players == 2) options.push_back(MK9_ARG("--mk9_net_local_players=2"));  // two at this PC (netplay.h)
  if (machines.size() > 2) {
    // mk9-lauta (2026-11-17): every machine's lobby id in the room's order, and this one's (netplay.cpp)
    std::string list;
    for (size_t i = 0; i < machines.size(); ++i) list += (i ? "," : "") + machines[i];
    options.push_back(MK9_ARG("--mk9_net_peers=") + Wide(list));
    if (!host) options.push_back(MK9_ARG("--mk9_net_id=") + Wide(id));
    if (koth) options.push_back(MK9_ARG("--mk9_net_koth=true"));  // King of the Hill (netplay.cpp)
    // mk9-lauta (2026-11-24): ... with this PC's player AFK from the start (the room's checkbox; F1 changes it there)
    if (koth && rex::cvar::GetFlagByName("mk9_net_afk") == "true") options.push_back(MK9_ARG("--mk9_net_afk=true"));
  }
  if (host && listed) {
    options.push_back(MK9_ARG("--mk9_net_room_listed=true"));
    if (!title.empty()) options.push_back(MK9_ARG("--mk9_net_room_title=") + Wide(title));
  }
  options.push_back(MK9_ARG("--user_data_root=") + PathArg(profile));
  Start(options, "the room's fight", room);
}

void Watch(const std::string& room, const std::string& name) {
  const std::filesystem::path profile = ExeDir() / "online_session_watch";
  std::error_code ec;
  std::filesystem::remove_all(profile, ec);
  std::filesystem::create_directories(profile, ec);
  std::vector<Arg> options = OwnOptions({MK9_ARG("--user_data_root")});
  options.push_back(MK9_ARG("--mk9_net_room=") + Wide(room));
  options.push_back(MK9_ARG("--mk9_net_role=watch"));
  options.push_back(MK9_ARG("--mk9_online_name=") + Wide(name));
  options.push_back(MK9_ARG("--user_data_root=") + PathArg(profile));
  Start(options, "watching a room's session");
}

void Replay(const std::string& path) {
  const std::filesystem::path profile = ExeDir() / "online_session_watch";
  std::error_code ec;
  std::filesystem::remove_all(profile, ec);
  std::filesystem::create_directories(profile, ec);
  std::vector<Arg> options = OwnOptions({MK9_ARG("--user_data_root")});
  options.push_back(MK9_ARG("--mk9_net_replay=") + Wide(path));
  options.push_back(MK9_ARG("--user_data_root=") + PathArg(profile));
  Start(options, "a replay");
}

void Back() {
  std::vector<Arg> options = OwnOptions();
  options.push_back(MK9_ARG("--mk9_online_show=true"));  // the lobby's screens open again
  options.push_back(MK9_ARG("--mk9_skip_logos=true"));   // (issue #10) straight to the menus: no boot logos
  const std::string name = REXCVAR_GET(mk9_online_name);
  if (!name.empty()) options.push_back(MK9_ARG("--mk9_online_name=") + Wide(name));  // the same name (two tests on one PC)
  Start(options, "back from the room");
}

std::string LoadName() {
  const std::string given = REXCVAR_GET(mk9_online_name);
  if (!given.empty()) return given;
  std::ifstream in(ExeDir() / "online_name.txt", std::ios::binary);
  std::string name;
  std::getline(in, name);
  while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) name.pop_back();
  return name;
}

void SaveName(const std::string& name) {
  std::ofstream out(ExeDir() / "online_name.txt", std::ios::binary | std::ios::trunc);
  out << name << "\n";
}

namespace {

std::mutex g_blocked_mutex;
std::vector<std::string> g_blocked;
bool g_blocked_loaded = false;

std::string Folded(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
  }
  return s;
}

// The mutex held.
void LoadBlockedLocked() {
  if (g_blocked_loaded) return;
  g_blocked_loaded = true;
  std::ifstream in(ExeDir() / "online_blocked.txt", std::ios::binary);
  std::string line;
  while (std::getline(in, line)) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    if (!line.empty()) g_blocked.push_back(line);
  }
}

}  // namespace

bool IsBlocked(const std::string& name) {
  if (name.empty()) return false;
  std::lock_guard<std::mutex> lock(g_blocked_mutex);
  LoadBlockedLocked();
  const std::string folded = Folded(name);
  return std::any_of(g_blocked.begin(), g_blocked.end(), [&](const std::string& b) { return Folded(b) == folded; });
}

void SetBlocked(const std::string& name, bool blocked) {
  if (name.empty()) return;
  std::lock_guard<std::mutex> lock(g_blocked_mutex);
  LoadBlockedLocked();
  const std::string folded = Folded(name);
  g_blocked.erase(std::remove_if(g_blocked.begin(), g_blocked.end(),
                                 [&](const std::string& b) { return Folded(b) == folded; }),
                  g_blocked.end());
  if (blocked) g_blocked.push_back(name);
  std::ofstream out(ExeDir() / "online_blocked.txt", std::ios::binary | std::ios::trunc);
  for (const std::string& b : g_blocked) out << b << "\n";
  REXLOG_INFO("[session] {} {}", name, blocked ? "silenced" : "no longer silenced");
}

std::vector<std::string> Blocked() {
  std::lock_guard<std::mutex> lock(g_blocked_mutex);
  LoadBlockedLocked();
  return g_blocked;
}

}  // namespace mk9::session
