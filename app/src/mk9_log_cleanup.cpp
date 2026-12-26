// mk9-lauta (2026-12-23, issue #33): the logs folder kept small (mk9_log_cleanup.h).

#include "mk9_log_cleanup.h"

#include "mk9_platform.h"

#if MK9_PC

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DECLARE(std::string, log_file);
REXCVAR_DEFINE_INT32(mk9_logs_keep, 20, "MK9",
                     "How many of the last starts keep their log (logs/mk9_NNN.log) and the online ones their session "
                     "files: the older ones are deleted at each start. 0 = every one is kept")
    .range(0, 9999);

namespace mk9::log_cleanup {
namespace {

namespace fs = std::filesystem;

// Large files, each worth looking at only while the player remembers what happened.
constexpr int kDumps = 5;

bool Digits(std::string_view s) {
  return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

struct Old {
  uint64_t order = 0;  // the newest first: a log's number, the others' time
  fs::path path;
};

// A start's log: "mk9_012.log", and "mk9_012.3.log" when it was long. Its number, 0 for any other name.
uint64_t RunOf(std::string_view name) {
  constexpr std::string_view kStart = "mk9_", kEnd = ".log";
  if (!name.starts_with(kStart) || !name.ends_with(kEnd) || name.size() > 40) return 0;
  std::string_view middle = name.substr(kStart.size(), name.size() - kStart.size() - kEnd.size());
  if (const size_t dot = middle.find('.'); dot != std::string_view::npos) {
    if (!Digits(middle.substr(dot + 1))) return 0;
    middle = middle.substr(0, dot);
  }
  if (!Digits(middle) || middle.size() > 9) return 0;
  uint64_t n = 0;
  for (const char c : middle) n = n * 10 + uint64_t(c - '0');
  return n;
}

// The other files the game leaves by itself: which kind (-1: not one of them, left alone).
int KindOf(std::string_view name) {
  auto is = [&](std::string_view start, std::string_view end) {
    return name.starts_with(start) && name.ends_with(end) && name.size() > start.size() + end.size() &&
           name[start.size()] >= '0' && name[start.size()] <= '9';
  };
  if (is("crash_", ".dmp")) return 0;
  if (is("hang_", ".dmp")) return 1;
  if (is("crash_", ".pb")) return 0;  // mk9-lauta (2026-12-25): a phone's: Android's own report (LastExit.java)
  if (is("hang_", ".txt")) return 1;
  if (is("crash_", ".txt")) return 2;
  if (is("pilas_", ".txt")) return 3;
  if (is("session_", ".mk9net")) return 4;
  return -1;
}

void Clean(int keep) {
  const fs::path folder = platform::ExeDir() / "logs";
  std::vector<Old> runs, kinds[5];
  std::vector<uint64_t> numbers;
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator(folder, ec)) {
    std::error_code one;
    if (!entry.is_regular_file(one) || entry.is_symlink(one)) continue;
#if defined(_WIN32)
    const std::u8string utf8 = entry.path().filename().u8string();
    const std::string name(utf8.begin(), utf8.end());
#else
    const std::string name = entry.path().filename().string();
#endif
    if (const uint64_t run = RunOf(name)) {
      runs.push_back({run, entry.path()});
      numbers.push_back(run);
    } else if (const int kind = KindOf(name); kind >= 0) {
      const auto when = entry.last_write_time(one);
      if (!one) kinds[kind].push_back({uint64_t(when.time_since_epoch().count()), entry.path()});
    }
  }
  int files = 0;
  uint64_t bytes = 0;
  auto remove = [&](const fs::path& path) {
    std::error_code one;
    const uint64_t size = fs::file_size(path, one);
    if (fs::remove(path, one) && !one) {
      ++files;
      bytes += size != uint64_t(-1) ? size : 0;
    }
  };
  // the starts' logs, by their number: this one is the last
  std::sort(numbers.begin(), numbers.end(), std::greater<>());
  numbers.erase(std::unique(numbers.begin(), numbers.end()), numbers.end());
  if (numbers.size() > size_t(keep)) {
    const uint64_t first = numbers[size_t(keep) - 1];
    for (const Old& old : runs) {
      if (old.order < first) remove(old.path);
    }
  }
  for (int kind = 0; kind < 5; ++kind) {
    std::sort(kinds[kind].begin(), kinds[kind].end(), [](const Old& a, const Old& b) { return a.order > b.order; });
    for (size_t i = size_t(kind < 2 ? std::min(kDumps, keep) : keep); i < kinds[kind].size(); ++i) {
      remove(kinds[kind][i].path);
    }
  }
  if (files) {
    REXLOG_INFO("[logs] {} old files deleted from the logs folder ({:.1f} MB): the last {} starts' are kept "
                "(mk9_logs_keep)",
                files, double(bytes) / 1048576.0, keep);
  }
}

}  // namespace

void Start() {
  const int keep = REXCVAR_GET(mk9_logs_keep);
  if (keep <= 0 || !REXCVAR_GET(log_file).empty()) return;
  std::thread([keep] {
    std::this_thread::sleep_for(std::chrono::seconds(20));  // the start's own work first
    Clean(keep);
  }).detach();
}

}  // namespace mk9::log_cleanup

#else

namespace mk9::log_cleanup {
void Start() {}
}  // namespace mk9::log_cleanup

#endif
