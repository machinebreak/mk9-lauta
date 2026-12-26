// mk9-lauta (2026-12-23): Android's performance hints (Android 13 or newer, its NDK's performance_hint.h).
//
// Android picks a core's speed by how busy it has been lately. A frame goes through three threads, one after the other,
// and each of them sleeps most of the frame: to Android they are three half idle cores, and it slows them down until
// each one's work fills its time, when it is the three together that have to fit. The hints say which threads make a
// frame, how long each may take and how long the slowest did, and Android raises the speed when they need it.
//
// What a thread worked is its own processor time since the frame before (its clock, not the wall's: the waits for the
// others do not count, and neither does the time another program took the core).
//
// mk9-lauta (2026-12-25): the GPU's time goes with it, and a frame that comes late is said to be late whatever it waited
// for. Another game's port measured what a MediaTek phone does without: with the GPU's work said to be nothing, a fight
// stayed at 20 frames a second for a minute and a half, the GPU at its lowest clock; with its time, at 50 from the start.

#include "mk9_frame_hint.h"

#if defined(__ANDROID__)

#include <dlfcn.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <type_traits>
#include <vector>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "mk9_movie.h"
#include "online/netplay.h"

REXCVAR_DEFINE_DOUBLE(mk9_frame_hint_ms, 11.0, "MK9",
                      "Android 13 or newer: how long, in milliseconds, each of the three threads a frame goes through "
                      "may work for it: Android raises the processor's speed when they need it (its performance "
                      "hints). Three quarters of it in an online session, where a frame may have to run others again. "
                      "0 = off: Android decides by itself")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mk9::frame_hint {
namespace {

constexpr size_t kStages = 3;
std::atomic<pid_t> g_threads[kStages] = {};

// The library's functions, from Android 13 on (the app runs from Android 10).
struct Manager;
struct Session;
struct Work;
struct Api {
  Manager* (*manager)() = nullptr;
  Session* (*create)(Manager*, const int32_t*, size_t, int64_t) = nullptr;
  int (*target)(Session*, int64_t) = nullptr;
  int (*report)(Session*, int64_t) = nullptr;
  void (*close)(Session*) = nullptr;
  // Android 15's: a frame's processor and GPU times apart
  Work* (*work)() = nullptr;
  void (*start)(Work*, int64_t) = nullptr;
  void (*total)(Work*, int64_t) = nullptr;
  void (*processor)(Work*, int64_t) = nullptr;
  void (*gpu)(Work*, int64_t) = nullptr;
  int (*report_work)(Session*, Work*) = nullptr;

  bool Load() {
    void* lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib) return false;
    const auto get = [lib](auto& f, const char* name) {
      f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(dlsym(lib, name));
      return f != nullptr;
    };
    if (!(get(work, "AWorkDuration_create") && get(start, "AWorkDuration_setWorkPeriodStartTimestampNanos") &&
          get(total, "AWorkDuration_setActualTotalDurationNanos") &&
          get(processor, "AWorkDuration_setActualCpuDurationNanos") &&
          get(gpu, "AWorkDuration_setActualGpuDurationNanos") &&
          get(report_work, "APerformanceHint_reportActualWorkDuration2"))) {
      report_work = nullptr;
    }
    return get(manager, "APerformanceHint_getManager") && get(create, "APerformanceHint_createSession") &&
           get(target, "APerformanceHint_updateTargetWorkDuration") &&
           get(report, "APerformanceHint_reportActualWorkDuration") && get(close, "APerformanceHint_closeSession");
  }
};

// The Direct3D thread's only.
struct State {
  Api api;
  Session* session = nullptr;
  Work* work = nullptr;  // Android 15's report, filled again for each frame
  int64_t target = 0;
  int64_t frame_at = 0;    // the wall's clock at the frame before
  int64_t late = 0;        // how long the last frames took, on average
  pid_t threads[kStages] = {};
  int64_t last[kStages] = {};  // each one's clock at the frame before
  // since the last summary
  uint64_t frames = 0;
  int64_t sum[kStages] = {}, most[kStages] = {};
  int64_t gpu_sum = 0, gpu_most = 0;
  uint64_t gpu_frames = 0;
  uint32_t seen[kStages] = {}, fast[kStages] = {};  // where it was found running
  std::vector<bool> fast_core;                      // empty: not known
  uint64_t count = 0;
  bool started = false;
};
State g;
std::atomic<int64_t> g_gpu{0};  // the last frame's time on the GPU, not reported yet

int64_t Now() {
  timespec t{};
  clock_gettime(CLOCK_MONOTONIC, &t);
  return int64_t(t.tv_sec) * 1'000'000'000 + t.tv_nsec;
}

// The processor time a thread of this process has had, in ns (its clock as pthread_getcpuclockid makes it).
int64_t ProcessorTime(pid_t tid) {
  timespec t{};
  if (clock_gettime((~clockid_t(tid) << 3) | 6, &t) != 0) return -1;
  return int64_t(t.tv_sec) * 1'000'000'000 + t.tv_nsec;
}

long ReadNumber(const std::string& path) {
  std::FILE* f = std::fopen(path.c_str(), "r");
  if (!f) return 0;
  long value = 0;
  if (std::fscanf(f, "%ld", &value) != 1) value = 0;
  std::fclose(f);
  return value;
}

// The phone's fast cores: those that can do over half of what the best one does.
std::vector<bool> FastCores() {
  const long cores = std::clamp(sysconf(_SC_NPROCESSORS_CONF), 0L, 64L);
  for (const char* file : {"cpu_capacity", "cpufreq/cpuinfo_max_freq"}) {
    std::vector<long> power;
    for (long i = 0; i < cores; ++i)
      power.push_back(ReadNumber(fmt::format("/sys/devices/system/cpu/cpu{}/{}", i, file)));
    const long best = power.empty() ? 0 : *std::max_element(power.begin(), power.end());
    if (!best) continue;
    // clocks say less than capacities: a slow core's may be close to a fast one's
    const double share = file[3] == '_' ? 0.55 : 0.95;
    std::vector<bool> fast;
    for (const long p : power) fast.push_back(double(p) > double(best) * share);
    return fast;
  }
  return {};
}

// The core a thread ran on last (/proc/self/task/<tid>/stat, field 39), -1 unknown.
int CoreOf(pid_t tid) {
  char path[64], text[512];
  std::snprintf(path, sizeof(path), "/proc/self/task/%d/stat", int(tid));
  std::FILE* f = std::fopen(path, "r");
  if (!f) return -1;
  const size_t n = std::fread(text, 1, sizeof(text) - 1, f);
  std::fclose(f);
  text[n] = 0;
  const char* p = std::strrchr(text, ')');  // the name may have spaces
  for (int field = 2; p && field < 39; ++field) p = std::strchr(p + 1, ' ');
  return p ? std::atoi(p + 1) : -1;
}

int64_t Target() {
  const double ms = REXCVAR_GET(mk9_frame_hint_ms) * (mk9::netplay::Active() ? 0.75 : 1.0);
  return int64_t(std::clamp(ms, 1.0, 100.0) * 1e6);
}

void Open() {
  if (g.session) {
    g.api.close(g.session);
    g.session = nullptr;
  }
  if (REXCVAR_GET(mk9_frame_hint_ms) <= 0.0) return;
  static const bool loaded = g.api.Load();
  Manager* manager = loaded ? g.api.manager() : nullptr;
  if (manager) {
    int32_t ids[kStages];
    std::copy(std::begin(g.threads), std::end(g.threads), ids);
    g.target = Target();
    errno = 0;
    g.session = g.api.create(manager, ids, kStages, g.target);
  }
  // the game makes its Direct3D thread again a few times while it starts: the same news once
  static int said = -1;
  if (said == int(g.session != nullptr)) return;
  said = int(g.session != nullptr);
  if (g.session) {
    REXLOG_INFO("[perf] Android's performance hints on: {:.1f} ms for each of the frame's threads{}",
                double(g.target) / 1e6, g.api.report_work ? ", the GPU's time apart" : "");
  } else {
    REXLOG_INFO("[perf] no performance hints: {}", !loaded    ? "Android 13 or newer has them"
                                                   : !manager ? "Android gives no manager"
                                                              : "this phone does not take them");
  }
}

}  // namespace

void ThisThread(Stage stage) {
  std::atomic<pid_t>& slot = g_threads[size_t(stage)];
  const pid_t tid = gettid();
  if (slot.load(std::memory_order_relaxed) == tid) return;
  slot.store(tid, std::memory_order_relaxed);
  // mk9-lauta (2026-12-26): ahead of the loading, of the pipelines made ahead and of the phone's other programs, as
  // Android puts the thread that draws an app's window (its THREAD_PRIORITY_URGENT_DISPLAY)
  if (setpriority(PRIO_PROCESS, id_t(tid), -8) != 0) {
    static std::atomic<bool> said{false};
    if (!said.exchange(true)) REXLOG_INFO("[perf] Android keeps the frame's threads at the priority of the others");
  }
}

void Gpu(double ms) { g_gpu.store(int64_t(ms * 1e6), std::memory_order_relaxed); }

void Frame() {
  ThisThread(Stage::kDirect3D);
  const int64_t clock = Now();
  const int64_t wall = g.frame_at ? clock - g.frame_at : 0;
  g.frame_at = clock;
  g.late += (std::min<int64_t>(wall, 100'000'000) - g.late) / 8;
  const int64_t gpu = g_gpu.exchange(0, std::memory_order_relaxed);
  if (gpu > 0) {
    g.gpu_sum += gpu;
    g.gpu_most = std::max(g.gpu_most, gpu);
    ++g.gpu_frames;
  }
  bool changed = false;
  int64_t most = 0;
  for (size_t i = 0; i < kStages; ++i) {
    const pid_t tid = g_threads[i].load(std::memory_order_relaxed);
    if (!tid) return;  // not all of them have started
    const int64_t now = ProcessorTime(tid);
    if (tid != g.threads[i]) {
      g.threads[i] = tid;
      changed = true;
    } else if (now >= 0 && g.last[i] >= 0) {
      const int64_t work = now - g.last[i];
      g.sum[i] += work;
      g.most[i] = std::max(g.most[i], work);
      most = std::max(most, work);
    }
    g.last[i] = now;
  }
  ++g.frames;
  if (!g.started) {
    g.started = true;
    g.fast_core = FastCores();
  }
  if (changed) {
    Open();
    return;
  }
  if (++g.count % 20 == 0) {  // each thread once a second
    const size_t i = size_t(g.count / 20 % kStages);
    const int core = CoreOf(g.threads[i]);
    if (core >= 0 && size_t(core) < g.fast_core.size()) {
      ++g.seen[i];
      g.fast[i] += g.fast_core[size_t(core)] ? 1 : 0;
    }
  }
  if (!g.session || most <= 0) return;
  if (const int64_t target = Target(); target != g.target && g.api.target(g.session, target) == 0) g.target = target;
  // the target is a thread's; the GPU may take most of the frame, so its time counts by its own share (14.5 ms of 16.7).
  // Late: 60 frames a second are not being kept, whichever of them it is (a movie's frames are 30 a second by nature)
  int64_t total = std::max(most, int64_t(double(gpu) * double(g.target) / 14.5e6));
  if (g.late > 17'400'000 && !mk9::movie::Playing()) total = std::max(total, std::min<int64_t>(g.late, 50'000'000));
  if (g.api.report_work && !g.work) g.work = g.api.work();
  if (g.work) {
    g.api.start(g.work, clock - total);
    g.api.total(g.work, total);
    g.api.processor(g.work, most);
    g.api.gpu(g.work, gpu);
    if (g.api.report_work(g.session, g.work) == 0) return;
    g.api.report_work = nullptr;  // this phone does not take it so
    g.work = nullptr;
  }
  g.api.report(g.session, total);
}

std::string TakeSummary() {
  if (!g.frames) return {};
  const auto ms = [](int64_t ns) { return double(ns) / 1e6; };
  const double frames = double(g.frames);
  std::string out = fmt::format(
      "processor a frame: game {:.1f} ms (most {:.0f}), Direct3D {:.1f} ({:.0f}), render {:.1f} ({:.0f})",
      ms(g.sum[0]) / frames, ms(g.most[0]), ms(g.sum[1]) / frames, ms(g.most[1]), ms(g.sum[2]) / frames,
      ms(g.most[2]));
  if (g.seen[0] && g.seen[1] && g.seen[2]) {
    out += fmt::format(", on fast cores {}, {} and {} % of the time", g.fast[0] * 100 / g.seen[0],
                       g.fast[1] * 100 / g.seen[1], g.fast[2] * 100 / g.seen[2]);
  }
  if (g.gpu_frames)
    out += fmt::format(", GPU {:.1f} ms a frame drawn ({:.0f})", ms(g.gpu_sum) / double(g.gpu_frames), ms(g.gpu_most));
  g.gpu_sum = g.gpu_most = 0;
  g.gpu_frames = 0;
  g.frames = 0;
  for (size_t i = 0; i < kStages; ++i) {
    g.sum[i] = g.most[i] = 0;
    g.seen[i] = g.fast[i] = 0;
  }
  return out;
}

}  // namespace mk9::frame_hint

#endif  // __ANDROID__
