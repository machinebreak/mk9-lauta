// Phones of every kind against what keeps the game at 60 frames a second on them (app/src/renut_engine/gpu/phone_quality.h):
// a GPU with a clock of its own that goes up and down with the work, frames that overlap, a processor, scenes heavier
// than others, menus between the fights, the heat, and the hitches of a pipeline made or a file read. What a phone's
// owner would see comes out: how long the game ran slower than it should (the hitches apart), how many times the picture
// changed, and what it was drawn at. Against somebody online each fight opens with two seconds of heavier frames (the
// rollback learns its memory), some frames bring two more to run again, and now and then the other player's inputs are
// late.
//
//   clang-cl /O2 /EHsc /std:c++20 /I app/src tools/android/quality_sim/quality_sim.cpp && quality_sim [-v] [-smooth]
//   -counted: the fights' openings count as any other frame, and the waits for the other player as the phone's own work
//   (as it was until 1.5.1-android.5)
//   -half: every other frame from the start, as a game before this one left it (for the processor's sake)
//   -render: instead of those phones, one whose thread that makes the GPU's commands takes 10 to 20 ms a drawn frame
//   -game: the same, with the game's own work taking 8 to 18 ms a frame, drawn or not
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "renut_engine/gpu/phone_quality.h"

using sa2::renut::PhoneQuality;

namespace {

const char *const kNames[] = {"360p", "480p", "540p", "720p", "1080p", "1440p"};
const double kPixels[] = {0.2304, 0.4096, 0.5184, 0.9216, 2.0736, 3.6864};

struct Phone {
  const char *name;
  int chosen;         // the preset's resolution
  double gpu;         // ms of a fight's frame at 720p with the GPU at its highest clock
  double cpu;         // ms of processor a drawn frame takes the thread that has the most, and of one that is not drawn
  double cpu_hidden;
  double hot = 1.0;   // the GPU's highest clock after ten minutes
  bool times = true;  // it tells how long its frames took
  double slower = 1.0;  // % of the game's time it may lose
  double render = 0.0;  // ms a drawn frame takes the thread that makes the GPU's commands, beside the one above
  bool governed = false;  // the processor's clock goes by the work: these times are at its highest
};

const Phone kPhones[] = {
    {"Snapdragon 8 Gen 2 (Adreno 740)", 3, 5.0, 3.0, 2.0, 0.8, true},
    {"Snapdragon 865 (Adreno 650)", 3, 11.0, 5.0, 3.0, 0.75, true},
    {"Dimensity 8300 (Mali-G615 MC6)", 3, 9.0, 3.5, 2.5, 0.7, true},
    {"Exynos 1380 (Mali-G68 MP5)", 2, 21.0, 6.0, 4.0, 0.9, true},
    {"Snapdragon 695 (Adreno 619)", 1, 28.0, 7.0, 4.5, 0.9, true},
    {"Helio G99 (Mali-G57 MC2)", 1, 38.0, 8.0, 5.0, 0.95, true},
    {"Unisoc T606 (Mali-G57 MP1)", 1, 62.0, 14.0, 9.0, 1.0, true, 5.0},
    {"Helio G85 (Mali-G52 MC2)", 1, 55.0, 13.5, 9.0, 1.0, true, 3.0},
    {"the same, without the GPU's times", 1, 55.0, 13.5, 9.0, 1.0, false, 3.0},
    {"Snapdragon 680 (Adreno 610)", 1, 50.0, 13.0, 8.5, 1.0, true},
    {"a processor with little to spare", 3, 9.0, 13.0, 7.0, 1.0, true},
    {"a processor too slow to draw them all", 1, 12.0, 19.0, 10.0, 1.0, true},
    {"a processor too slow for anything", 1, 40.0, 30.0, 20.0, 1.0, true, 100.0},
};

constexpr double kOpening = 2.0;     // s: a fight's opening online
constexpr double kOpeningMs = 14.0;  // more processor in each of its frames
constexpr double kRollbacks = 4.0;   // a second
constexpr double kStalls = 0.15;     // the other player's inputs late, a second: 20 to 90 ms each

// How busy Linux's scheduler takes a thread for: what it ran, at the highest clock, halved every 32 ms; the most of the last
// times it went to sleep.
struct Load {
  double now = 0.5, kept = 0.5;
  void Add(double ran, double slept, double clock) {
    now *= std::exp2(-slept / 32.0);
    now = clock + (now - clock) * std::exp2(-ran / 32.0);
    kept = std::max(now, kept + (now - kept) / 4.0);
  }
};

struct Result {
  double slow = 0, seconds = 0;  // s of the game's time lost, and played
  int changes = 0;
  double at[2][6] = {};
  double worst = 0;  // the longest it ran slow in a row
};

Result Play(const Phone &phone, double minutes, bool online, bool verbose, bool hitches, bool counted, bool half,
            unsigned seed) {
  std::mt19937 rng(seed), hitch_rng(seed + 1), online_rng(seed + 2), render_rng(seed + 3);
  std::normal_distribution<double> noise(1.0, 0.04);
  std::uniform_real_distribution<double> unit(0.0, 1.0);
  PhoneQuality quality;
  if (half)
    quality.Start(phone.chosen, true, true);
  Result r;
  double now = 0.0, clock = 0.4;        // of the GPU, 1 its highest
  double gpu_free = 0.0, gpu_busy = 0;  // when it ends what it has; of the governor's window
  double governor = 0.0, slow_run = 0.0, due = 0.0, behind = 0.0;
  double render_free = 0.0, drift = 0.0;  // when that thread ends what it has; its work's changes with what the scene shows
  std::vector<double> commands;           // its work for each frame since it was last asked
  double cpu_clock = 1.0;                 // of the processor, 1 its highest
  Load load_a, load_b;                    // the two threads'
  std::vector<double> times;
  bool skip_this = false;
  double released = 0.0;
  for (uint64_t frame = 0; now < minutes * 60000.0; ++frame) {
    // two minutes of fights, half a minute of menus; an X-Ray's eight seconds every fifty
    const double s = now / 1000.0, in = std::fmod(s, 150.0);
    const bool fight = in > 30.0;
    const double scene = !fight ? 0.35 : std::fmod(in, 50.0) < 8.0 ? 1.35 : 1.0;
    const double highest = s > 600.0 ? phone.hot : s > 300.0 ? 1.0 - (1.0 - phone.hot) * (s - 300.0) / 300.0 : 1.0;
    clock = std::min(clock, highest);
    const bool drawn = !skip_this;
    const double jitter = std::max(0.7, noise(rng));
    // the processor's work, then the frame waits its turn when the GPU has two already
    const double mine = (drawn ? phone.cpu : phone.cpu_hidden) * jitter * (fight ? 1.0 : 0.7);
    double at = released + mine / cpu_clock;
    // a hitch of 30 to 110 ms: one a second as a fight begins, then one every six
    const double hitch = hitches && fight && unit(hitch_rng) < PhoneQuality::kFrame / (in < 45.0 ? 1000.0 : 6000.0)
                             ? 30.0 + 80.0 * unit(hitch_rng)
                             : 0.0;
    at += hitch;
    if (phone.render > 0.0) {
      // (a scene's work goes up and down by a tenth in a couple of seconds, a frame's by an eighth: a fight's own numbers)
      std::normal_distribution<double> unit_normal(0.0, 1.0);
      drift = drift * 0.992 + 0.10 * std::sqrt(1.0 - 0.992 * 0.992) * unit_normal(render_rng);
      at = std::max(at, render_free);  // one frame ahead of it, no more
      const double work = (drawn ? phone.render : 1.0) * (fight ? 1.0 : 0.3) *
                          std::max(0.6, 1.0 + drift + 0.12 * unit_normal(render_rng));
      render_free = at + work / cpu_clock;
      commands.push_back(work / cpu_clock);
      if (phone.governed) {
        // Android's: the clock at which the busier thread would work four fifths of the time
        const double length = std::max(at - released, PhoneQuality::kFrame);
        const double a = std::min(mine / cpu_clock, length), b = std::min(work / cpu_clock, length);
        load_a.Add(a, length - a, cpu_clock);
        load_b.Add(b, length - b, cpu_clock);
        cpu_clock = std::clamp(1.25 * std::max(load_a.kept, load_b.kept), 0.35, 1.0);
      }
    }
    const bool opening = online && fight && in < 30.0 + kOpening;
    double others = 0.0;
    if (opening) {
      at += kOpeningMs;
    } else if (online && fight) {
      if (unit(online_rng) < kRollbacks * PhoneQuality::kFrame / 1000.0)
        at += 2.0 + 2.0 * phone.cpu_hidden;
      if (unit(online_rng) < kStalls * PhoneQuality::kFrame / 1000.0)
        at += others = 20.0 + 70.0 * unit(online_rng);
    }
    if (drawn) {
      const double pixels = kPixels[quality.level()] / kPixels[3];
      const double work = phone.gpu * scene * (0.3 + 0.7 * pixels) * jitter / clock;
      const double start = std::max(at, gpu_free);
      // (two frames of it: the one before must be over by the time this one is recorded)
      if (gpu_free - at > work)
        at = gpu_free - work;
      gpu_free = start + work;
      gpu_busy += work;
      times.push_back(std::min(work * (start > at + 1.0 ? 1.5 : 1.0), work + 12.0));  // (they overlap)
    }
    // Android's governor, every 40 ms: up at 85 % of its time in use, down under 60 %
    if (at - governor > 40.0) {
      const double load = std::min(1.0, gpu_busy / (at - governor));
      clock = load > 0.85 ? std::min(highest, clock * 1.35) : load < 0.6 ? std::max(0.3, clock * 0.85) : clock;
      governor = at;
      gpu_busy = 0.0;
    }
    PhoneQuality::Limits limits;
    limits.chosen = phone.chosen;
    limits.pixels = kPixels;
    limits.fight = fight;
    limits.steady = online && fight;
    const double wait = at - released;
    const auto gpu = [&](uint32_t drawn_frames) {
      double median = 0.0;
      if (phone.times && times.size() >= 8) {
        std::nth_element(times.begin(), times.begin() + times.size() / 2, times.end());
        median = times[times.size() / 2];
      }
      times.clear();
      std::sort(commands.begin(), commands.end(), std::greater<>());
      double sum = 0.0;
      const size_t most = std::min<size_t>(commands.size(), drawn_frames);
      for (size_t i = 0; i < most; ++i)
        sum += commands[i];
      commands.clear();
      return PhoneQuality::Measured{median, most ? sum / double(most) : 0.0};
    };
    bool changed = false;
    if (opening && !counted)
      quality.Pause(at / 1000.0);
    else
      changed = quality.Frame(at / 1000.0, wait, counted ? 0.0 : others, drawn, limits, gpu);
    if (changed) {
      ++r.changes;
      if (verbose)
        std::printf("    %6.1f s  %s%s: %s (clock %.2f, %s)\n", at / 1000.0, kNames[quality.level()],
                    quality.skipping() ? ", every other frame" : "", quality.why(), clock, fight ? "a fight" : "a menu");
    }
    r.at[quality.skipping()][quality.level()] += 1;
    // the pace: 60 a second, a late one at once
    due = std::max(due + PhoneQuality::kFrame, at - PhoneQuality::kFrame * 0.5);
    const double next = std::max(at, due);
    // (a late frame and the short one after it are two in time)
    behind = std::max(-PhoneQuality::kFrame * 0.5,
                      behind + next - released - hitch - others - (opening ? kOpeningMs : 0.0) - PhoneQuality::kFrame);
    if (behind > 0.5) {
      r.slow += behind / 1000.0;
      behind = 0.0;
      slow_run += next - released;
    } else {
      slow_run = std::max(0.0, slow_run - 0.5 * PhoneQuality::kFrame);
    }
    r.worst = std::max(r.worst, slow_run / 1000.0);
    released = next;
    now = next;
    skip_this = quality.skipping() && !skip_this;
  }
  r.seconds = now / 1000.0;
  return r;
}

} // namespace

int main(int argc, char **argv) {
  bool verbose = false, hitches = true, counted = false, half = false, sweep = false, game = false;
  double minutes = 20.0;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "-v"))
      verbose = true;
    else if (!std::strcmp(argv[i], "-smooth"))
      hitches = false;
    else if (!std::strcmp(argv[i], "-counted"))
      counted = true;
    else if (!std::strcmp(argv[i], "-half"))
      half = true;
    else if (!std::strcmp(argv[i], "-render"))
      sweep = true;
    else if (!std::strcmp(argv[i], "-game"))
      sweep = game = true;
    else
      minutes = std::atof(argv[i]);
  }
  if (sweep) {
    // a phone whose GPU has room, by what each drawn frame takes its commands' thread, or each frame the game's
    for (int kind = 0; kind < 4; ++kind) {
      const bool online = kind % 2, governed = kind >= 2;
      std::printf("%s, %.0f minutes%s\n", online ? "against somebody online" : "alone", minutes,
                  governed ? ", the processor's clock by its work" : "");
      for (double ms = game ? 8.0 : 10.0; ms <= (game ? 18.0 : 20.0); ms += 1.0) {
        const double own = game ? ms : governed ? 5.0 : 8.0;
        const Phone phone{"", 1, 12.0, own, own * 0.95, 1.0, true, 1.0, game ? 5.0 : ms, governed};
        double every = 0, frames = 0, slow = 0, seconds = 0;
        int changes = 0;
        for (unsigned seed = 1; seed <= 5; ++seed) {
          const Result r = Play(phone, minutes, online, verbose && seed == 1, hitches, counted, half, seed);
          for (int l = 0; l < 6; ++l) {
            every += r.at[0][l];
            frames += r.at[0][l] + r.at[1][l];
          }
          slow += r.slow;
          seconds += r.seconds;
          changes += r.changes;
        }
        std::printf("  %4.1f ms: every frame %3.0f %% of the time, slower by %5.2f %%, %.1f changes in ten minutes\n", ms,
                    100.0 * every / frames, 100.0 * slow / seconds, changes / (seconds / 600.0));
      }
    }
    return 0;
  }
  int bad = 0;
  for (bool online : {false, true}) {
    std::printf("%s, %.0f minutes\n", online ? "against somebody online" : "alone", minutes);
    for (const Phone &phone : kPhones) {
      if (verbose)
        std::printf("  %s\n", phone.name);
      const Result r = Play(phone, minutes, online, verbose, hitches, counted, half, 7);
      double frames = 0;
      for (int s = 0; s < 2; ++s)
        for (int l = 0; l < 6; ++l)
          frames += r.at[s][l];
      std::string shares;
      for (int s = 0; s < 2; ++s)
        for (int l = 5; l >= 0; --l)
          if (r.at[s][l] > 0.005 * frames) {
            char text[48];
            std::snprintf(text, sizeof(text), " %s%s %.0f%%", kNames[l], s ? "/2" : "", 100.0 * r.at[s][l] / frames);
            shares += text;
          }
      const double slower = 100.0 * r.slow / r.seconds;
      const bool wrong = slower > phone.slower + (online ? 3.5 : 0.0);  // (a slow one's rollbacks do not fit in a frame)
      bad += wrong;
      std::printf("%s %-40s slower by %5.2f %% (at worst %4.1f s in a row), %2d changes: %s\n", wrong ? "!" : " ", phone.name,
                  slower, r.worst, r.changes, shares.c_str());
    }
  }
  return bad;
}
