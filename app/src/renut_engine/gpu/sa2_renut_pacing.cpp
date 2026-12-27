// sa2-nx (2026-10-20): the game's frame pacing with Renut's renderer (sa2_renderer = "renut").
//
// On the console SA2's frames are paced by the vertical blank: after each Swap the GPU waits for the flip (a flag the
// game's vblank interrupt callback clears), and the game thread blocks on its fences once it is a frame or two ahead.
// SA2's game speed follows its frame rate, so that wait is what keeps the game at its speed. Renut's renderer has no
// GPU ring and no vblank interrupt: without this the game ran as fast as the host could go (300-1,900 frames a second
// on the PC test with the window minimized).
//
// Here each Swap is released at the presentation interval the game asked for (D3DPRESENT_PARAMETERS::
// PresentationInterval, which SA2's Direct3D keeps in the device: InitializePresentationParameters copies the parameters
// to +13948, so the interval is at +14000; SynchronizeToPresentationInterval reads it there): ONE (or DEFAULT) one
// refresh of 60 Hz, TWO two, THREE three, IMMEDIATE none. A frame that is late:
//   - sa2_vsync_relaxed on (the player's default): goes at once, and the next one is due an interval after it (the
//     native renderer's relaxed vsync: 50-59 fps instead of a fall to 30);
//   - off: waits for the next refresh of the 60 Hz grid, as fixed vsync does.
#include "renut_engine/gpu/sa2_renut_pacing.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#endif

#include <rex/cvar.h>
#include <rex/thread.h>
#include <rex/logging.h>

#if defined(__ANDROID__)
#include <plume_render_interface.h>  // mk9-lauta (2026-12-25): SetVulkanSwapChainOutput
#endif

#include "cpu/sa2_enhancements.h"
#include "mk9_background.h"
#include "renut_engine/gpu/backend/queued.h"
#include "renut_engine/gpu/phone_quality.h"
#include "renut_engine/gpu/render/surfaces.h"
#include "renut_engine/display_sync.h"  // sa2-nx (2026-10-20): banjo_display_sync
#include "renut_engine/gpu/guest/guest_memory.h"

REXCVAR_DEFINE_BOOL(sa2_renut_vblank_pacing, true, "SA2",
                    "Renut's renderer (sa2_renderer = renut): each Swap is released at the game's presentation interval "
                    "(60 Hz refreshes), as the console's vertical blank paces the game; SA2's game speed follows its "
                    "frame rate. Off: the game runs as fast as the host renders (tests only)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_BOOL(mk9_dynamic_resolution, false, "MK9/Renderer",
                    "The internal resolution goes down a step (1080p to 720p to 480p) while the GPU takes too long "
                    "for a frame (over 15 ms: an X-Ray, many effects) and up again when there is room, never above "
                    "renut_resolution (movies do not count); drawing every other frame (mk9_draw_mode auto) only once "
                    "at 480p");
// mk9-lauta (2026-12-25)
#if defined(__ANDROID__)
#define MK9_PHONE_QUALITY true
#else
#define MK9_PHONE_QUALITY false
#endif
REXCVAR_DEFINE_BOOL(mk9_phone_quality, MK9_PHONE_QUALITY, "MK9/Renderer",
                    "mk9_dynamic_resolution and mk9_draw_mode auto as a phone needs them (phone_quality.h): by the "
                    "frames that come late, not by the GPU's time alone; a PC's way: off");
REXCVAR_DEFINE_STRING(mk9_quality_learned, "", "MK9/Renderer",
                      "Written by the game on a phone: the resolution chosen, the one its fights ended up at, which "
                      "frames were drawn (all; half, for the GPU; processor, half for its sake) and the rule that "
                      "chose (\"720p 540p all 2\"): where the next start begins from");
#if defined(__ANDROID__)
REXCVAR_DEFINE_INT32(mk9_output_lines, -1, "MK9/Renderer",
                     "The lines of the images a phone's screen is given, which the display makes its own size: -1 by the "
                     "resolution the fights are drawn at (720 up to 540p, 1080 at 720p, the screen's own above), 0 always "
                     "the screen's own")
    .range(-1, 4320);
REXCVAR_DEFINE_BOOL(mk9_output_turned, true, "MK9/Renderer",
                    "The image for a phone's screen is made in the direction its panel has, which spares Android turning "
                    "each one with the GPU. Off: as wide as the window, and Android turns it");
#endif
REXCVAR_DEFINE_STRING(mk9_draw_mode, "all", "MK9/Renderer",
                      "Which frames are drawn: all; half (every other frame: the game keeps its 60 frames a second, "
                      "the GPU draws 30, for a PC whose graphics cannot keep up); auto (all while the PC keeps up, "
                      "every other one while it does not)")
    .allowed({"all", "half", "auto"});

// The native renderer's relaxed vsync key (src/me/me_native_system.cpp), the player's setting.
extern ::sa2::enh::Enhancement g_vsync_relaxed;

namespace sa2::renut {

namespace {

using Clock = std::chrono::steady_clock;
constexpr uint32_t kDeviceOffsetPresentationInterval = 13872;  // mk9-nx: sub_82BF6928 reads it [SA2 14000];  // the device's copy of D3DPRESENT_PARAMETERS + 52
constexpr Clock::duration kRefresh = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / 60.0));

// Refreshes per frame for D3DPRESENT_INTERVAL_*: as SA2's SynchronizeToPresentationInterval (sub_825589D8) maps them.
uint32_t RefreshesPerFrame(uint32_t interval) {
  switch (interval) {
    case 0:  // DEFAULT
    case 1:  // ONE
      return 1;
    case 2:  // TWO
      return 2;
    case 4:  // THREE
      return 3;
    default:  // IMMEDIATE (0x80000000) and anything else
      return 0;
  }
}

Clock::time_point g_grid;  // the first Swap
std::atomic<uint64_t> g_last_release_us{0};  // LastReleaseUs (mk9-lauta, C1)
std::atomic<double> g_free_ms{0.0};          // FreeTimeMs
Clock::time_point g_due;   // when the next Swap may go (on the 60 Hz grid while the game keeps up)
bool g_started = false;

// The 10 s report (2026-10-20, for the console test): the game thread's time from one Swap's release to the next
// Swap (its frame: the game's work, its Direct3D calls, the renderer's hooks, and any wait on the render thread), and
// the pacing's sleeps. Game thread only.
struct Stats {
  Clock::time_point since{};
  Clock::time_point released{};  // the last Swap's release
  uint64_t frames = 0, late = 0;
  double work_ms = 0.0, work_max_ms = 0.0, sleep_ms = 0.0;
};
Stats g_stats;

double Ms(Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); }

// At a Swap's release ('now' the Swap's arrival).
void NoteRelease(Clock::time_point arrived, Clock::time_point released, bool late) {
  g_last_release_us.store(uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(released.time_since_epoch()).count()),
                          std::memory_order_relaxed);
  g_free_ms.store(g_free_ms.load(std::memory_order_relaxed) * 0.95 + Ms(released - arrived) * 0.05,
                  std::memory_order_relaxed);
  Stats &s = g_stats;
  if (s.released != Clock::time_point{}) {
    const double work = Ms(arrived - s.released);
    s.work_ms += work;
    s.work_max_ms = std::max(s.work_max_ms, work);
    s.sleep_ms += Ms(released - arrived);
    ++s.frames;
    s.late += late ? 1 : 0;
  }
  s.released = released;
  if (s.since == Clock::time_point{}) s.since = released;
  if (released - s.since < std::chrono::seconds(10)) return;
  if (s.frames)
    REXLOG_INFO("[renut] game thread, {:.1f} s: {} frames, {:.2f} ms a frame from Swap to Swap (most {:.2f} ms), "
                "{:.2f} ms a frame paced; {} frames late (sa2_renut_vblank_pacing)",
                Ms(released - s.since) / 1000.0, s.frames, s.work_ms / double(s.frames), s.work_max_ms,
                s.sleep_ms / double(s.frames), s.late);
  // The game thread's other measure: what its draws keep of the device (backend/queued.cpp).
  if (const std::string deltas = ::renut::gpu::SnapshotDeltaReport(); !deltas.empty())
    REXLOG_INFO("[renut] {}", deltas);
  s = Stats{};
  s.since = s.released = released;
}

// Until 't': a high-resolution waitable timer on Windows (a plain sleep there overshoots by up to a couple of
// milliseconds, and yielding under load gives the time slice away for a whole quantum), the kernel's sleep elsewhere
// (the Switch's is precise); the last 200 us spinning.
void SleepUntil(Clock::time_point t) {
  constexpr auto kSpin = std::chrono::microseconds(200);
#if defined(_WIN32)
  static HANDLE timer = [] {
    HANDLE h = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    return h ? h : CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
  }();
#endif
  for (;;) {
    const auto now = Clock::now();
    if (now >= t) return;
    const auto left = t - now;
    if (left <= kSpin) continue;
    const auto wait = left - kSpin;
#if defined(_WIN32)
    LARGE_INTEGER due;
    due.QuadPart = -LONGLONG(std::chrono::duration_cast<std::chrono::nanoseconds>(wait).count() / 100);
    if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
      WaitForSingleObject(timer, INFINITE);
      continue;
    }
#endif
#if defined(__APPLE__)
    // mk9-lauta (2026-12-21): the SDK's sleep (a kqueue timer exempt from timer coalescing): macOS fires a plain sleep
    // late by a share of its length (25% for these threads; 50% on the efficiency cores), so a sleep to the next
    // refresh missed it.
    rex::thread::Sleep(std::chrono::duration_cast<std::chrono::microseconds>(wait));
#else
    std::this_thread::sleep_for(wait);
#endif
  }
}

}  // namespace

// sa2-nx (2026-10-20, banjo_display_sync): the last release taken from the display's refresh (steady_clock ns).
uint64_t g_display_previous_ns = 0;

namespace {
std::atomic<bool> g_frame_hidden{false};
std::atomic<bool> g_unpaced{false};
std::atomic<bool> g_pace_hidden{false};
std::atomic<int64_t> g_shift_ns{0};        // ShiftGrid's, for the next paced Swap

// mk9-lauta (2026-12-26): MakeUpLate
constexpr int kMakeUpFrames = 8;             // a longer stop: the others waited too, at their guesses' limit
constexpr int kUndrawnInARow = 2;
std::atomic<int64_t> g_make_up_at_ns{0};     // the last live frame of a fight online that asked for it
std::atomic<int64_t> g_ahead_ns{0};
std::atomic<int64_t> g_lost_ns{0}, g_made_up_ns{0};
std::atomic<int64_t> g_forward_ns{0};        // ShiftGrid's moves forward no frame was left undrawn for yet
std::atomic<uint64_t> g_undrawn_total{0};
Clock::duration g_behind{};                  // the last paced frame's time still to be made up (the Swaps' thread)
int g_undrawn = 0;                           // frames in a row left undrawn for it (the Swaps' thread)

int64_t Ns(Clock::duration d) { return std::chrono::duration_cast<std::chrono::nanoseconds>(d).count(); }

// How much of a late frame's time the frames after it make up: none out of a fight online, as always.
Clock::duration MadeUp(Clock::time_point now, Clock::duration late) {
  const int64_t asked = g_make_up_at_ns.load(std::memory_order_acquire);
  if (!asked || Ns(now.time_since_epoch()) - asked > 500'000'000) return {};
  const Clock::duration ahead = std::chrono::nanoseconds(std::max<int64_t>(0, g_ahead_ns.load(std::memory_order_relaxed)));
  const Clock::duration made = std::clamp<Clock::duration>(late - ahead, Clock::duration{}, kRefresh * kMakeUpFrames);
  g_lost_ns.fetch_add(Ns(late - made), std::memory_order_relaxed);
  return made;
}
}  // namespace

void MakeUpLate(double ahead_ms) {
  g_ahead_ns.store(int64_t(ahead_ms * 1e6), std::memory_order_relaxed);
  g_make_up_at_ns.store(Ns(Clock::now().time_since_epoch()), std::memory_order_release);
}
double TakeTimeLost() { return double(g_lost_ns.exchange(0, std::memory_order_relaxed)) / 1e6; }
double FreeTimeMs() { return g_free_ms.load(std::memory_order_relaxed); }
std::pair<double, uint64_t> TimeMadeUp() {
  return {double(g_made_up_ns.load(std::memory_order_relaxed)) / 1e6, g_undrawn_total.load(std::memory_order_relaxed)};
}

void ShiftGrid(double ms) {
  const double clamped = std::clamp(ms, -4.0, 4.0);
  g_shift_ns.fetch_add(int64_t(clamped * 1e6), std::memory_order_relaxed);
  if (clamped < 0) g_forward_ns.fetch_add(int64_t(-clamped * 1e6), std::memory_order_relaxed);
}

uint64_t LastReleaseUs() { return g_last_release_us.load(std::memory_order_relaxed); }

void SetFrameHidden(bool hidden) { g_frame_hidden.store(hidden, std::memory_order_release); }
bool FrameHidden() { return g_frame_hidden.load(std::memory_order_acquire); }
void SetUnpaced(bool unpaced) { g_unpaced.store(unpaced, std::memory_order_release); }
void SetPaceHidden(bool paced) { g_pace_hidden.store(paced, std::memory_order_release); }

namespace {

// mk9-lauta (2026-11-09): the performance mode (mk9_draw_mode). The thread of the Direct3D calls only.
bool g_skip_this = false;           // the frame being made is not drawn
std::atomic<bool> g_last_shown{true};
// "auto": the median of the frames' work (from one Swap's release to the next Swap: the game's work and any wait on
// the GPU) over windows of 60 frames. Over 15 ms (no room for 60 a second) it draws every other frame for a while;
// then, when the frames it draws take under 8.5 ms (all of them would fit), it tries all again. A try that fails
// within 6 s doubles the wait before the next one (4 s up to 2 minutes).
struct Auto {
  bool skipping = false;
  double work[60] = {};
  uint32_t count = 0;
  Clock::time_point hold_until{}, tried_at{};
  Clock::duration hold = std::chrono::seconds(4);
};
Auto g_auto;

// mk9_draw_mode as a number (0 all, 1 half, 2 auto), kept by a change callback: the options window changes it from the
// window's thread while the Direct3D calls' thread reads it.
std::atomic<int> g_draw_mode{-1};
int DrawMode() {
  static std::once_flag once;
  std::call_once(once, [] {
    static auto parse = [](std::string_view v) { return v == "half" ? 1 : v == "auto" ? 2 : 0; };
    g_draw_mode.store(parse(REXCVAR_GET(mk9_draw_mode)), std::memory_order_relaxed);
    rex::cvar::RegisterChangeCallback("mk9_draw_mode", [](std::string_view, std::string_view value) {
      g_draw_mode.store(parse(value), std::memory_order_relaxed);
    });
  });
  return g_draw_mode.load(std::memory_order_relaxed);
}

double Median(double* values, uint32_t count) {
  std::nth_element(values, values + count / 2, values + count);
  return values[count / 2];
}

// mk9-lauta (2026-11-10): the GPU's time of the presented frames since the last window (NoteGpuFrame, the render
// thread; read by the Direct3D calls' thread at a window's end).
std::mutex g_gpu_mutex;
double g_gpu_ms[256] = {};
uint32_t g_gpu_count = 0;
double g_commands_ms[256] = {};  // the render thread's work for each frame since the last window (NoteCommandsFrame)
uint32_t g_commands_count = 0;

// The median GPU time of the frames presented since the last call (0: fewer than 'least' measured, nothing to go by).
double TakeGpuMedian(uint32_t least = 20) {
  double v[256];
  uint32_t n;
  {
    std::lock_guard lock(g_gpu_mutex);
    n = std::min<uint32_t>(g_gpu_count, 256);
    std::copy(g_gpu_ms, g_gpu_ms + n, v);
    g_gpu_count = 0;
  }
  return n >= least ? Median(v, n) : 0.0;
}

// The render thread's work for a frame that was drawn, on average: the 'drawn' longest since the last call are those.
double TakeCommands(uint32_t drawn) {
  double v[256];
  uint32_t n;
  {
    std::lock_guard lock(g_gpu_mutex);
    n = std::min<uint32_t>(g_commands_count, 256);
    std::copy(g_commands_ms, g_commands_ms + n, v);
    g_commands_count = 0;
  }
  const uint32_t most = std::min(n, drawn);
  if (!most) return 0.0;
  std::partial_sort(v, v + most, v + n, std::greater<>());
  double sum = 0.0;
  for (uint32_t i = 0; i < most; ++i) sum += v[i];
  return sum / most;
}

// The GPU's time of the next level up over this one's: their pixels (480p 853x480, 720p, 1080p, 1440p, 4K).
double StepCost(int level) {
  const double* pixels = ::renut::gpu::ResolutionLevelPixels();
  level = std::clamp(level, 0, ::renut::gpu::ResolutionLevels() - 2);
  return pixels[level + 1] / pixels[level];
}

}  // namespace
}  // namespace sa2::renut

// mk9-lauta (2026-11-10): a cutscene's movie playing (mk9_movie.cpp): its frames come at the movie's own 30 a second.
namespace mk9::movie {
bool Playing();
}
namespace mk9::netplay {  // (online/netplay.h)
int GameState();
bool SessionGame();
double WaitedMs();
bool FightOpening();
}
namespace mk9::options_ui {  // (options_ui.h)
bool SaveToConfig(const std::vector<std::pair<std::string, std::string>>& values);
}

namespace sa2::renut {
namespace {

// mk9-lauta (2026-11-09): the dynamic resolution (mk9_dynamic_resolution), on the same windows of 60 frames. 2026-11-10:
// by the GPU's own time of a frame (its timestamps: what the resolution changes): over 15 ms a step down (over 22 ms
// two; 2 s at least before another change); three windows in a row in which the next level up would still take
// under 12.5 ms (this one's time by their pixels) a step up (towards renut_resolution; near-empty frames, under 1.5
// ms, do not count); a step up undone within 6 s doubles the wait before the next one (3 s up to 2 minutes). A movie's
// windows decide nothing. 0.2.0 went by the frame's length (the game's work and any wait): a movie's 30 frames a second
// took every cutscene to 480p with the GPU almost idle, and a fast CPU's 2-3 ms of work never said there was room to go
// back up (a player's whole evening at 480p but for the presets they kept choosing again). Without GPU times (no
// timestamps) the frame's length decides, as before.
struct Dynamic {
  int cap = 99;         // the level drawn at most (0 480p ... 4 4K)
  bool latched = false;
  double work[60] = {};
  uint32_t count = 0, roomy = 0;
  Clock::time_point hold_until{}, raised_at{};
  Clock::duration wait = std::chrono::seconds(3);
};
Dynamic g_dynamic;

const char* LevelName(int level) { return ::renut::gpu::ResolutionLevelName(level); }

// True while the dynamic resolution can still go down (the draw mode's auto waits for it).
bool DynamicResolutionAbove480p() {
  return REXCVAR_GET(mk9_dynamic_resolution) && g_dynamic.cap > 0 &&
         std::min(g_dynamic.cap, ::renut::gpu::ResolutionLevel()) > 0;
}

void NoteWorkForResolution(double work_ms) {
  Dynamic& d = g_dynamic;
  const int chosen = ::renut::gpu::ResolutionLevel();
  if (!REXCVAR_GET(mk9_dynamic_resolution)) {
    if (d.latched) {  // turned off: the player's resolution again
      d = Dynamic{};
      ::renut::gpu::SetResolutionCap(99);
    }
    return;
  }
  if (!d.latched) {
    d.latched = true;
    d.cap = chosen;
  }
  if (d.cap > chosen) d.cap = chosen;  // the player lowered it
  d.work[d.count++] = std::min(work_ms, 100.0);
  if (d.count < 60) return;
  const double median = Median(d.work, d.count);
  d.count = 0;
  const double gpu = TakeGpuMedian();
  const auto now = Clock::now();
  if (now < d.hold_until) return;
  if (mk9::movie::Playing()) {  // its frames' pace is the movie's
    d.roomy = 0;
    return;
  }
  const bool by_gpu = gpu > 0.0;
  const double load = by_gpu ? gpu : median;
  if (load > (by_gpu ? 15.0 : 15.5) && d.cap > 0) {
    if (d.raised_at != Clock::time_point{} && now - d.raised_at < std::chrono::seconds(6)) {
      d.wait = std::min<Clock::duration>(d.wait * 2, std::chrono::minutes(2));
    }
    d.cap = std::max(0, d.cap - (load > (by_gpu ? 22.0 : 25.0) ? 2 : 1));  // far over: two steps at once
    d.roomy = 0;
    d.hold_until = now + std::chrono::seconds(2);
    ::renut::gpu::SetResolutionCap(d.cap);
    REXLOG_INFO("[renut] dynamic resolution: frames take {:.1f} ms ({:.1f} ms of GPU): {}", median, gpu,
                LevelName(d.cap));
  } else if (d.cap < chosen && (by_gpu ? gpu >= 1.5 && gpu * StepCost(d.cap) < 12.5
                                       : median >= 3.0 && median < 10.0)) {  // near-empty frames say nothing
    if (++d.roomy >= 3) {
      ++d.cap;
      d.roomy = 0;
      d.raised_at = now;
      d.hold_until = now + d.wait;
      ::renut::gpu::SetResolutionCap(d.cap);
      REXLOG_INFO("[renut] dynamic resolution: frames take {:.1f} ms ({:.1f} ms of GPU): {}", median, gpu,
                  LevelName(d.cap));
    }
  } else {
    d.roomy = 0;
  }
}

#if defined(__ANDROID__)
// mk9-lauta (2026-12-25): the final pass goes over every pixel of the screen, 2.6 million on a phone of 1080 lines where a
// fight at 360p has 0.23: a GPU that draws at 540p or less gives 720 lines, one at 720p 1080, and the display's hardware
// makes them its size.
uint32_t OutputLines(int level) {
  if (const int asked = REXCVAR_GET(mk9_output_lines); asked >= 0) return uint32_t(asked);
  const int drawn = std::atoi(LevelName(level));
  return drawn <= 540 ? 720 : drawn <= 720 ? 1080 : 0;
}

std::atomic<int> g_output_level{-1};  // the level the output was last chosen for
bool g_output_turned = false;         // (set before the first frame)

void ChooseOutputFor(int level) {
  g_output_level = level;
  const uint32_t lines = OutputLines(level);
  static uint32_t said = ~0u;
  if (said != lines) {
    said = lines;
    REXLOG_INFO("[renut] the screen is given {}{}", lines ? std::to_string(lines) + " lines at most" : "its own lines",
                g_output_turned ? ", turned here for its panel" : "");
  }
  plume::SetVulkanSwapChainOutput(lines, g_output_turned);
}
#endif

// mk9-lauta (2026-12-25): a phone's (phone_quality.h).
PhoneQuality g_phone;

const char* Learned() { return !g_phone.skipping() ? "all" : g_phone.processor() ? "processor" : "half"; }

// mk9_quality_learned, when it was learnt for the resolution chosen now. (2026-12-26: not what 1.5.1-android.5 and
// before learnt, with no rule at its end: an online fight left it at the least.)
struct LearnedQuality {
  bool there = false;
  int level = 0;
  bool half = false, processor = false;
};
LearnedQuality QualityLearned() {
  LearnedQuality q;
  char chosen[8] = {}, level[8] = {}, frames[16] = {}, rule[8] = {};
  const int now = ::renut::gpu::ResolutionLevel();
  if (std::sscanf(REXCVAR_GET(mk9_quality_learned).c_str(), "%7s %7s %15s %7s", chosen, level, frames, rule) == 4 &&
      !std::strcmp(rule, "2") && ::renut::gpu::ResolutionLevelOf(chosen) == now) {
    q.there = true;
    q.level = std::min(::renut::gpu::ResolutionLevelOf(level), now);
    q.processor = !std::strcmp(frames, "processor");
    q.half = q.processor || !std::strcmp(frames, "half");
  }
  return q;
}

// mk9-lauta (2026-12-26): a menu takes a third of what a fight does: a phone whose fights are drawn every other frame
// draws its menus whole, until they come late as well (then a minute as the fights, and again).
class WholeMenus {
 public:
  // One Swap of a menu. False: this one goes as the fights.
  bool Frame(double now, double wait) {
    if (now < again_) return false;
    late_ += wait > PhoneQuality::kFrame + 0.4;
    if (++swaps_ < 60) return true;
    const bool holds = late_ * 5 <= swaps_;
    swaps_ = late_ = 0;
    if (!holds) again_ = now + 60.0;
    return holds;
  }
  void Reset() { swaps_ = late_ = 0; }

 private:
  uint32_t swaps_ = 0, late_ = 0;
  double again_ = 0.0;
};

void NoteWorkOnPhone(double work_ms, bool drawn) {
  static bool started = false;
  static double changed_at = 0.0;
  if (mk9::movie::Playing()) return;  // its frames' pace is the movie's
  const double now = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
  // mk9-lauta (2026-12-26): what the game waited for other players comes off this frame's time, or off the next one's
  // (its thread goes up to a frame ahead of the Swaps')
  static double waited_before = 0.0, owed = 0.0;
  const double waited = mk9::netplay::WaitedMs();
  owed = std::min(owed + waited - std::exchange(waited_before, waited), 200.0);
  const double others = std::clamp(work_ms - PhoneQuality::kFrame, 0.0, owed);
  owed = (owed - others) * 0.5;
  if (started && mk9::netplay::FightOpening()) {
    g_phone.Pause(now);
    TakeGpuMedian();
    TakeCommands(0);
    return;
  }
  const int mode = DrawMode();
  PhoneQuality::Limits limits;
  limits.chosen = ::renut::gpu::ResolutionLevel();
  limits.pixels = ::renut::gpu::ResolutionLevelPixels();
  limits.resolution = REXCVAR_GET(mk9_dynamic_resolution);
  limits.skip = mode == 2;
  limits.half = mode == 1;
  const int state = mk9::netplay::GameState();
  limits.fight = state == 8 || state == 11;  // (fight_state.h: kStatePlay, kStateFinish)
  limits.steady = mk9::netplay::SessionGame();
  bool changed = false;
  if (!started) {
    started = true;
    changed_at = now;
    // where the last game's fights ended up, with the same settings
    if (const LearnedQuality q = QualityLearned(); q.there) {
      g_phone.Start(limits.resolution ? q.level : limits.chosen, limits.skip && q.half, q.processor);
      changed = true;
    }
  }
  static WholeMenus menus;
  const bool menu = (state == 2 || state == 3 || state == 7) && !limits.steady;  // (attract, the main menu, the select)
  const bool whole = menu && !changed && g_phone.skipping() && !limits.half && menus.Frame(now, work_ms - others);
  if (!menu) menus.Reset();
  if (whole) TakeCommands(0);  // (not a fight's)
  if (!whole && g_auto.skipping != g_phone.skipping()) g_auto.skipping = g_phone.skipping();
  if (whole && g_auto.skipping) {
    g_auto.skipping = false;
    REXLOG_INFO("[renut] what this phone draws: every frame of its menus");
  }
  double gpu = 0.0;
  const bool moved = !whole && g_phone.Frame(now, work_ms, others, drawn, limits, [&](uint32_t frames) {
    return PhoneQuality::Measured{gpu = TakeGpuMedian(8), TakeCommands(frames)};
  });
  if (moved || changed) {
    ::renut::gpu::SetResolutionCap(g_phone.level());
    g_auto.skipping = g_phone.skipping();
    changed_at = now;
    REXLOG_INFO("[renut] what this phone draws: {}, {}: {} (the GPU: {:.1f} ms a frame, the processor: {:.1f}; the game at "
                "{:.1f} a second)",
                LevelName(g_phone.level()), g_phone.skipping() ? "every other frame" : "every frame",
                moved ? g_phone.why() : "as its last game ended", gpu, g_phone.own(), 1000.0 / g_phone.mean());
  }
#if defined(__ANDROID__)
  // the output follows what the fights settled at, or the player's choice; not in a fight: it is made again, and that shows
  static int output_level = -1;
  static int output_chosen = -1;
  if (output_chosen != limits.chosen) {
    if (output_chosen >= 0) output_level = g_phone.level();
    output_chosen = limits.chosen;
  }
  if (limits.fight && now - changed_at > 45.0) output_level = g_phone.level();
  if (!limits.fight && output_level >= 0 && output_level != g_output_level) ChooseOutputFor(output_level);
#endif
  // kept for the next start, once it has held for a while in a fight
  static std::string saved = REXCVAR_GET(mk9_quality_learned);
  if (limits.fight && now - changed_at > 45.0) {
    changed_at = now;
    const std::string learned =
        std::string(LevelName(limits.chosen)) + " " + LevelName(g_phone.level()) + " " + Learned() + " 2";
    if (learned != saved) {
      saved = learned;
      rex::cvar::SetFlagByName("mk9_quality_learned", learned);
      std::thread([learned] { mk9::options_ui::SaveToConfig({{"mk9_quality_learned", learned}}); }).detach();
    }
  }
}

void NoteWork(double work_ms, bool drawn) {
  if (REXCVAR_GET(mk9_phone_quality)) {
    NoteWorkOnPhone(work_ms, drawn);
    return;
  }
  NoteWorkForResolution(work_ms);
  if (DrawMode() != 2) return;
  if (!g_auto.skipping && DynamicResolutionAbove480p()) return;  // the resolution goes down first
  Auto& a = g_auto;
  if (a.skipping && !drawn) return;  // undrawn frames say nothing about drawing
  a.work[a.count++] = std::min(work_ms, 100.0);  // a load's long frames count as late, no more
  if (a.count < 60) return;
  const double median = Median(a.work, a.count);
  a.count = 0;
  if (mk9::movie::Playing()) return;  // mk9-lauta (2026-11-10): a movie's 30 frames a second are its own pace
  const auto now = Clock::now();
  if (!a.skipping && median > 15.0) {
    a.skipping = true;
    if (a.tried_at != Clock::time_point{} && now - a.tried_at < std::chrono::seconds(6)) {
      a.hold = std::min<Clock::duration>(a.hold * 2, std::chrono::minutes(2));
    }
    a.hold_until = now + a.hold;
    REXLOG_INFO("[renut] mk9_draw_mode auto: frames take {:.1f} ms: every other frame drawn for at least {} s", median,
                std::chrono::duration_cast<std::chrono::seconds>(a.hold).count());
  } else if (a.skipping && now >= a.hold_until && median < 8.5) {
    a.skipping = false;
    a.tried_at = now;
    REXLOG_INFO("[renut] mk9_draw_mode auto: a drawn frame takes {:.1f} ms: every frame drawn again", median);
  }
}

}  // namespace

#if defined(__ANDROID__)
void ChooseOutput(bool turned) {
  g_output_turned = turned && REXCVAR_GET(mk9_output_turned);
  int level = g_output_level;
  if (level < 0) {  // the first window; one after it (back from another app) as the last
    level = ::renut::gpu::ResolutionLevel();
    if (const LearnedQuality q = QualityLearned(); q.there && REXCVAR_GET(mk9_dynamic_resolution)) level = q.level;
  }
  ChooseOutputFor(level);
}
#endif

bool FrameSkipped() { return g_skip_this; }
bool LastSwapShown() { return g_last_shown.load(std::memory_order_relaxed); }

void NoteGpuFrame(double ms) {
  std::lock_guard lock(g_gpu_mutex);
  g_gpu_ms[g_gpu_count % 256] = ms;
  ++g_gpu_count;
}

void NoteCommandsFrame(double ms) {
  std::lock_guard lock(g_gpu_mutex);
  g_commands_ms[g_commands_count % 256] = ms;
  ++g_commands_count;
}

void AfterSwap(bool rollback_hidden) {
  g_last_shown.store(!rollback_hidden && !g_skip_this, std::memory_order_relaxed);
  if (rollback_hidden) return;  // the alternation goes on with the live frames
  // mk9-lauta (2026-12-23): an online fight goes on out of a phone's screen (mk9_background.h) and nobody sees it: one
  // frame a second is drawn, so that what a new scene brings is not all left for when the player is back.
  if (mk9::background::Away()) {
    static uint32_t n = 0;
    g_skip_this = ++n % 60 != 0;
    return;
  }
  // mk9-lauta (2026-12-26): the frames that make up a late one's time are drawn once a refresh at most (MakeUpLate)
  if (g_behind >= kRefresh * 3 / 4 && g_undrawn < kUndrawnInARow) {
    ++g_undrawn;
    g_undrawn_total.fetch_add(1, std::memory_order_relaxed);
    g_skip_this = true;
    return;
  }
  g_undrawn = 0;
  const int mode = DrawMode();
  const bool skipping = mode == 1 || (mode == 2 && g_auto.skipping);
  if (g_forward_ns.load(std::memory_order_relaxed) >= Ns(kRefresh)) {  // the grid moved a refresh forward (ShiftGrid)
    g_forward_ns.fetch_sub(Ns(kRefresh), std::memory_order_relaxed);
    if (!skipping && !g_skip_this) {
      g_undrawn_total.fetch_add(1, std::memory_order_relaxed);
      g_skip_this = true;
      return;
    }
  }
  g_skip_this = skipping && !g_skip_this;  // drawn, not drawn, drawn...
}

void PaceSwap(uint32_t device_va) {
  static const bool on = REXCVAR_GET(sa2_renut_vblank_pacing);
  if (!on || !device_va) return;
  // a frame run again by a rollback: no wait, and the grid stays as it was (SetPaceHidden, tests: paced all the same)
  if (FrameHidden() && !g_pace_hidden.load(std::memory_order_acquire)) return;
  const Clock::duration behind = std::exchange(g_behind, Clock::duration{});
  if (g_unpaced.load(std::memory_order_acquire)) {
    g_started = false;  // drawn at once (SetUnpaced); the grid starts again after
    return;
  }
  if (g_stats.released != Clock::time_point{} && !mk9::background::Away()) {  // (undrawn, they say nothing)
    NoteWork(Ms(Clock::now() - g_stats.released), !g_skip_this);
  }
  const auto *interval_word = ::renut::gpu::GuestPtr<const be_u32>(device_va + kDeviceOffsetPresentationInterval);
  const uint32_t refreshes = RefreshesPerFrame(interval_word ? uint32_t(*interval_word) : 1);
  const auto now = Clock::now();
  // sa2-nx (2026-10-20, banjo_display_sync, Banjo's latency set): on the Switch the release follows the display's own
  // refresh (its vsync event) plus a measured phase, as late as the frame's image still makes the refresh, instead of
  // this clock's 60 Hz grid, which drifts against the display's. A late frame goes at once (as relaxed vsync); fixed
  // vsync (sa2_vsync_relaxed off) and an unknown refresh (the PC, the first frames) keep the grid below.
  ::banjo::display_sync::Start();
  if (g_started && refreshes && g_vsync_relaxed.active) {
    const auto period = kRefresh * refreshes;
    const uint64_t now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count());
    const uint64_t period_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(period).count());
    bool anchored = false;
    const uint64_t release = ::banjo::display_sync::NextRelease(now_ns, g_display_previous_ns, period_ns, &anchored);
    if (release) {
      const auto at = Clock::time_point(std::chrono::duration_cast<Clock::duration>(std::chrono::nanoseconds(release)));
      if (release > now_ns) SleepUntil(at);
      g_display_previous_ns = release;
      g_due = at + period;  // the grid follows, for when the refresh is not known for a while
      ::banjo::display_sync::NoteRelease(release, anchored);
      NoteRelease(now, Clock::now(), !anchored);
      return;
    }
  }
  if (!g_started || !refreshes) {
    g_started = true;
    g_grid = now;
    g_due = now + kRefresh * (refreshes ? refreshes : 1);
    NoteRelease(now, now, false);
    return;
  }
  const auto period = kRefresh * refreshes;
  // the online's phase alignment (ShiftGrid): the grid moved, from this Swap on
  if (const int64_t shift = g_shift_ns.exchange(0, std::memory_order_relaxed)) g_due += std::chrono::nanoseconds(shift);
  if (now <= g_due) {
    // On time: released at the due refresh; the next is due a period after it (a fixed grid, so the sleep's own
    // lateness does not add up).
    if (behind.count()) g_made_up_ns.fetch_add(Ns(behind), std::memory_order_relaxed);
    SleepUntil(g_due);
    g_due += period;
    NoteRelease(now, Clock::now(), false);
    return;
  }
  if (g_vsync_relaxed.active) {
    // Late: at once. A little late (under half a refresh: the host's scheduling), the grid is kept; more, the next
    // frame is due a period after this one, or in a fight online sooner (MakeUpLate).
    const auto late = now - g_due;
    if (late < kRefresh / 2) {
      g_due += period;
    } else {
      g_behind = MadeUp(now, late);
      g_due = now - g_behind + period;
    }
    if (behind > g_behind) g_made_up_ns.fetch_add(Ns(behind - g_behind), std::memory_order_relaxed);
    NoteRelease(now, now, true);
    return;
  }
  // Late, fixed vsync: the next refresh of the grid (g_due lies on it).
  const auto refreshes_late = (now - g_due + kRefresh - Clock::duration(1)) / kRefresh;
  const auto release = g_due + kRefresh * refreshes_late;
  SleepUntil(release);
  g_due = release + period;
  NoteRelease(now, Clock::now(), true);
}

}  // namespace sa2::renut
