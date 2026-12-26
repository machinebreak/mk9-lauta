// Counts the frames the game presents and logs the rate every 5 s ("[fps] ..."), so test runs measure speed.
//
// sub_82BF6D58 is the game's Direct3D swap: the only caller of the kernel's VdSwap (import thunk 0x83376194 in
// generated/default/mk9_init.cpp; found 2026-10-20), so it runs once per presented frame. Its callers: sub_82BF73E0,
// sub_826B57F8, sub_82BF1D18, sub_82C0A640.
//
// From usf4-nx's usf4_frame_counter.cpp, without its "[hitch]" breakdown (that needs USF4's GPU/job/limiter wait
// hooks, which MK9 does not have yet): a frame longer than mk9_hitch_log_ms is only reported with its length.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>

#include <string>
#include <thread>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include "mk9_background.h"
#include "mk9_frame_hint.h"
#include "mk9_platform.h"
#include "sa2_capture.h"
#include "renut_engine/gpu/render/pipeline.h"
#include "renut_engine/gpu/sa2_renut_pacing.h"
#include "renut_engine/gpu/sa2_renut_yield.h"

REXCVAR_DEFINE_BOOL(mk9_fps_log, true, "MK9", "Log the game's presented frames per second every 5 s");
REXCVAR_DEFINE_INT32(mk9_hitch_log_ms, 0, "MK9", "Frames longer than this (ms) get a \"[hitch]\" line. 0 = off");

std::atomic<uint64_t> g_mk9_game_frames{0};
// mk9-lauta (2026-12-23): how many times the game was out of the screen (mk9_background.h): the counts below leave that
// time out and start again after it, or it would read as one very long frame.
std::atomic<uint32_t> g_mk9_times_away{0};

extern "C" void RexSwitchPerfHitch(uint64_t start, uint64_t end);  // sdk switch_perf.cpp (PC: me_pc_stubs.cpp)

#if defined(MK9_PGO_MAKE)
#include <unistd.h>
extern "C" void __llvm_profile_set_filename(const char*);
extern "C" int __llvm_profile_write_file(void);
#endif

namespace {

// mk9-lauta (2026-11-10): the window's shown frames by length, 0.1 ms buckets up to 100 ms (longer ones in the last),
// for the line's percentiles: what a test's gate reads (docs/online/baseline-0.3.0.md).
constexpr size_t kBuckets = 1000;
uint32_t g_lengths[kBuckets] = {};

double Percentile(uint64_t frames, double fraction) {
  if (!frames) return 0.0;
  const uint64_t wanted = uint64_t(double(frames - 1) * fraction) + 1;
  uint64_t seen = 0;
  for (size_t i = 0; i < kBuckets; ++i) {
    seen += g_lengths[i];
    if (seen >= wanted) return (double(i) + 0.5) / 10.0;
  }
  return double(kBuckets) / 10.0;
}

void Report() {
  using clock = std::chrono::steady_clock;
  static clock::time_point window_start = clock::now();
  static uint64_t window_frames = 0, window_hidden = 0, window_late = 0;
  static uint64_t worst_us = 0;
  static clock::time_point last = clock::now();
  if (mk9::background::Away()) return;
  if (static uint32_t times = 0; times != g_mk9_times_away.load(std::memory_order_relaxed)) {
    times = g_mk9_times_away.load(std::memory_order_relaxed);
    window_start = last = clock::now();
    window_frames = window_hidden = window_late = worst_us = 0;
    std::fill(std::begin(g_lengths), std::end(g_lengths), 0u);
    return;
  }
  // mk9-nx online (2026-11-08): a frame a rollback runs again is not shown (sa2_renut_pacing.h): it is counted apart,
  // and its time goes into the next shown frame's, which is what the player sees
  if (sa2::renut::FrameHidden() || !sa2::renut::LastSwapShown()) {  // mk9-lauta: or left undrawn (mk9_draw_mode)
    ++window_hidden;
    return;
  }
  const auto now = clock::now();
  const uint64_t dt = uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(now - last).count());
  last = now;
  if (dt > worst_us) worst_us = dt;
  if (dt > 20000) ++window_late;  // shown a display refresh late or more
  static const uint64_t hitch_us = uint64_t(REXCVAR_GET(mk9_hitch_log_ms)) * 1000;
  // usf4-nx (0.7.4): game frames over 30 ms are stack-sampling windows too (profiling builds).
  if (dt > 30000) {
#if defined(__SWITCH__)  // mk9-lauta (2026-12-15): not Android: user code may not read CNTPCT_EL0 there (SIGILL)
    uint64_t end = 0;
    asm volatile("mrs %0, cntpct_el0" : "=r"(end));  // libnx's armGetSystemTick, 19.2 MHz
    const uint64_t length = dt * 192 / 10;
    RexSwitchPerfHitch(end > length ? end - length : 0, end);
#endif
  }
  if (hitch_us && dt >= hitch_us) {
    REXLOG_INFO("[hitch] frame {} took {:.1f} ms", g_mk9_game_frames.load(std::memory_order_relaxed), dt / 1000.0);
  }
  ++window_frames;
  ++g_lengths[std::min<uint64_t>(dt / 100, kBuckets - 1)];
  const double elapsed = std::chrono::duration<double>(now - window_start).count();
  if (elapsed >= 5.0) {
    const ::renut::gpu::DrawsPipelines draws = ::renut::gpu::TakeDrawsPipelines();  // (2026-12-26)
    REXLOG_INFO("[fps] {:.1f} fps over {:.1f} s ({} frames{}), longest frame {:.1f} ms, {} over 20 ms, total {}; "
                "p50 {:.1f} ms, p90 {:.1f}, p99 {:.1f}{}",
                window_frames / elapsed, elapsed, window_frames,
                window_hidden ? fmt::format(" shown, {} not shown: run again or left undrawn", window_hidden) : std::string(),
                worst_us / 1000.0, window_late, g_mk9_game_frames.load(std::memory_order_relaxed),
                Percentile(window_frames, 0.50), Percentile(window_frames, 0.90), Percentile(window_frames, 0.99),
                draws.made ? fmt::format("; its draws made {} pipelines, {:.0f} ms ({} not listed, {} from the driver's cache)",
                                         draws.made, draws.ms, draws.unlisted, draws.again)
                           : std::string());
    window_start = now;
    window_frames = 0;
    window_hidden = 0;
    window_late = 0;
    worst_us = 0;
    std::fill(std::begin(g_lengths), std::end(g_lengths), 0u);
  }
}

}  // namespace

// mk9-lauta (2026-11-09): the frames a second for the options' FPS counter (mk9_show_fps): game frames and shown ones
// over the last second.
std::atomic<uint32_t> g_mk9_fps_game{0}, g_mk9_fps_shown{0};
namespace {
void CountForDisplay() {
  using clock = std::chrono::steady_clock;
  static clock::time_point since = clock::now();
  static uint32_t game = 0, shown = 0;
  if (mk9::background::Away()) return;
  if (static uint32_t times = 0; times != g_mk9_times_away.load(std::memory_order_relaxed)) {
    times = g_mk9_times_away.load(std::memory_order_relaxed);
    since = clock::now();
    game = shown = 0;
#if defined(__ANDROID__)
    mk9::frame_hint::TakeSummary();  // the frames out of the screen, with nothing drawn, say nothing of the others
#endif
  }
  if (sa2::renut::FrameHidden()) return;  // frames a rollback runs again: no time of their own
  ++game;
  if (sa2::renut::LastSwapShown()) ++shown;
  const auto now = clock::now();
  if (now - since >= std::chrono::seconds(1)) {
    const double seconds = std::chrono::duration<double>(now - since).count();
    g_mk9_fps_game.store(uint32_t(game / seconds + 0.5), std::memory_order_relaxed);
    g_mk9_fps_shown.store(uint32_t(shown / seconds + 0.5), std::memory_order_relaxed);
#if defined(__ANDROID__)
    // mk9-lauta (2026-12-16): once a minute, the game's rate and the picture's with the phone's heat ("[perf]"): a
    // tester's 20 minutes on a stage read as twenty lines (docs/android/probadores.md)
    {
      static uint32_t minute = 0, game_sum = 0, shown_sum = 0, counted = 0;
      static double game_min = 1e9, shown_min = 1e9, elapsed = 0;
      const double game_rate = game / seconds, shown_rate = shown / seconds;
      game_sum += game;
      shown_sum += shown;
      elapsed += seconds;
      game_min = std::min(game_min, game_rate);
      shown_min = std::min(shown_min, shown_rate);
      if (++counted >= 60) {
        const std::string work = mk9::frame_hint::TakeSummary();
        const std::string line = fmt::format(
            "[perf] minute {}: game {:.1f} fps (slowest second {:.0f}), picture {:.1f} fps (slowest {:.0f}), {:.0f} % "
            "of the frames drawn{}{}",
            ++minute, game_sum / elapsed, game_min, shown_sum / elapsed, shown_min,
            game_sum ? 100.0 * shown_sum / game_sum : 0.0, work.empty() ? "" : "; ", work);
        // the heat from Java takes a few milliseconds: not on this thread
        std::thread([line] {
          const std::string heat = mk9::platform::ThermalState();
          REXLOG_INFO("{}{}{}", line, heat.empty() ? "" : "; ", heat);
#if defined(MK9_PGO_MAKE)
          // mk9-lauta (2026-12-26): the build that counts how the code is run (tools/android/pgo.py): its counts so far
          const std::string counts = (mk9::platform::ExeDir() / fmt::format("mk9_{}.profraw", getpid())).string();
          __llvm_profile_set_filename(counts.c_str());
          REXLOG_INFO("[pgo] {}: {}", counts, __llvm_profile_write_file() == 0 ? "written" : "not written");
#endif
        }).detach();
        game_sum = shown_sum = counted = 0;
        game_min = shown_min = 1e9;
        elapsed = 0;
      }
    }
#endif
    since = now;
    game = shown = 0;
  }
}
}  // namespace

extern "C" REX_FUNC(__imp__sub_82BF6D58);
REX_HOOK_RAW(sub_82BF6D58) {
#if SA2_RENUT_RENDERER
  // sa2_renderer = "renut": Renut's Swap (the frame goes to its render thread; its own lockstep captures). It counts
  // g_sa2_game_frames itself.
  if (::banjo::renut_gpu::Active()) {
    renut_native_sub_82BF6D58(ctx, base);
  } else
#endif
  {
    sa2::capture::BeforeFlip();  // sa2_video_lockstep: the recorder takes every frame (sa2-nx's recorder)
    __imp__sub_82BF6D58(ctx, base);
    g_sa2_game_frames.fetch_add(1, std::memory_order_relaxed);
  }
  g_mk9_game_frames.fetch_add(1, std::memory_order_relaxed);
  if (!sa2::renut::FrameHidden()) mk9::frame_hint::Frame();
  CountForDisplay();
  if (REXCVAR_GET(mk9_fps_log)) Report();
}
