// Scripted gamepad (see mk9_script_input.h).
//
// A script is a list of events, one per line in mk9_input_script_file or separated by ';' in mk9_input_script:
//
//     <seconds after start> <BUTTON[+BUTTON...]> [hold seconds, default 0.15]
//
//   20 START          press Start at 20 s for 0.15 s
//   25.5 DOWN         d-pad down
//   30 A+B 0.5        A and B together for half a second
//   40 LS_RIGHT 2     left stick fully right for 2 s
//
// Buttons: A B X Y START BACK LB RB LT RT UP DOWN LEFT RIGHT LS RS (stick clicks), LS_UP LS_DOWN LS_LEFT LS_RIGHT,
// RS_UP RS_DOWN RS_LEFT RS_RIGHT. mk9-lauta (2026-11-13): "P2:" before them (P2:A, P3:LEFT, P4:X+Y) is the second,
// third or fourth scripted pad, a device each, on players 2-4 the way pads are (mk9_controls.cpp); none is the
// first, on player 1. mk9-lauta (2026-12-22): "UI:" (UI:A, UI:BACK+Y) is a pad only the overlay's windows see (F1 and
// F2: mk9_overlay_input.cpp), as a real one's buttons reach them. '#' starts a comment. Times count from the creation of the input system, which is
// within a second of the process start (the snapshot times of mk9_snapshot_s count from about the same point).
// Every press and release is logged ("[script] ..."), so the log lines up with snapshots.
//
// mk9-lauta (2026-11-21): "@<anchor> <seconds> <BUTTONS> [hold]" counts from an anchor instead of the start: "@fight"
// the first frame the fight is in play (fight_state kStatePlay), "@<package>" the first time the game asks for that
// package (online/loading.cpp: "@FatalityArt" the Finish Him). Whatever the loads before took, the inputs land at the
// same moment of the fight. "!<anchor>" after the buttons: the event does not start once that anchor came (a fight's
// attacks "!FatalityArt": none in the Finish Him).

#include "mk9_script_input.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#if defined(__ANDROID__)
#include <SDL3/SDL_hints.h>
#endif

#include <rex/cvar.h>
#include <rex/input/input_driver.h>
#include <rex/input/input_system.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <fmt/format.h>

#include "mk9_controls.h"
#include "mk9_touch.h"
#include "online/fight_state.h"
#include "online/netplay.h"
#include "online/snapshot.h"

extern std::atomic<uint64_t> g_mk9_game_frames;  // src/mk9_frame_counter.cpp

REXCVAR_DEFINE_STRING(mk9_input_script, "", "MK9",
                      "Scripted gamepad events for tests, ';'-separated: \"<seconds> <BUTTON[+BUTTON]> [hold]\" "
                      "(e.g. \"20 START;25 A\"); empty = off");
REXCVAR_DEFINE_BOOL(mk9_input_script_frames, false, "MK9",
                    "Scripted gamepad times count game frames / 60 (presented frames, src/mk9_frame_counter.cpp) "
                    "instead of wall-clock seconds: with vblank_per_swap two runs press at the same frames");
REXCVAR_DEFINE_STRING(mk9_input_script_file, "", "MK9",
                      "File with scripted gamepad events, one per line (same format as mk9_input_script)");
#if defined(__ANDROID__)
REXCVAR_DEFINE_BOOL(mk9_test_no_controllers, false, "MK9",
                    "Tests: no controller is taken, as on most phones (the emulator lists its keyboard as one)");
#endif
REXCVAR_DEFINE_INT32(mk9_test_chaos, 0, "MK9",
                     "Tests: a seed: player 1's pad plays by itself once the first fight is in play (fights, the Finish "
                     "Him, the select screen, rematches; MK9_TEST_CHAOS too); 0 = off");
REXCVAR_DEFINE_STRING(mk9_test_finisher, "", "MK9",
                      "Tests, with mk9_test_chaos: what the pad does at the Finish Him, over and over with block held: "
                      "F forward, B back, U, D and last its button (\"FFDUA\": Reptile's first fatality)");

namespace mk9::script_input {
namespace {

using namespace rex;  // X_STATUS, X_RESULT and their values

using rex::input::DeviceId;
using rex::input::DeviceInfo;

constexpr DeviceId kScriptDevice = static_cast<DeviceId>(0x55534634);  // "MK9": pad 1; pad N is this + N - 1
constexpr int kScriptPads = 4;
constexpr int kOverlayPad = kScriptPads;  // mk9-lauta (2026-12-22): "UI:", no device of the game's

// The scripted pad a device is (0-3), or -1 when it is not one.
int PadOf(DeviceId id) {
  const uint32_t n = uint32_t(id) - uint32_t(kScriptDevice);
  return n < uint32_t(kScriptPads) ? int(n) : -1;
}

struct Event {
  std::string anchor;  // lower case: its time counts from that anchor's ("": from the start)
  std::string until;   // lower case: it does not start once that anchor came ("": always)
  int pad = 0;  // 0-3: P1 (none), P2:, P3:, P4:; kOverlayPad: UI:
  double start_s = 0;
  double hold_s = 0.15;
  uint16_t buttons = 0;
  uint8_t left_trigger = 0, right_trigger = 0;
  int16_t lx = 0, ly = 0, rx = 0, ry = 0;
  std::string text;
};

bool ApplyName(const std::string& name, Event& e) {
  struct Button {
    const char* name;
    uint16_t bit;
  };
  static const Button kButtons[] = {
      {"UP", rex::input::X_INPUT_GAMEPAD_DPAD_UP},       {"DOWN", rex::input::X_INPUT_GAMEPAD_DPAD_DOWN},
      {"LEFT", rex::input::X_INPUT_GAMEPAD_DPAD_LEFT},   {"RIGHT", rex::input::X_INPUT_GAMEPAD_DPAD_RIGHT},
      {"START", rex::input::X_INPUT_GAMEPAD_START},      {"BACK", rex::input::X_INPUT_GAMEPAD_BACK},
      {"LS", rex::input::X_INPUT_GAMEPAD_LEFT_THUMB},    {"RS", rex::input::X_INPUT_GAMEPAD_RIGHT_THUMB},
      {"LB", rex::input::X_INPUT_GAMEPAD_LEFT_SHOULDER}, {"RB", rex::input::X_INPUT_GAMEPAD_RIGHT_SHOULDER},
      {"A", rex::input::X_INPUT_GAMEPAD_A},              {"B", rex::input::X_INPUT_GAMEPAD_B},
      {"X", rex::input::X_INPUT_GAMEPAD_X},              {"Y", rex::input::X_INPUT_GAMEPAD_Y},
  };
  for (const auto& b : kButtons) {
    if (name == b.name) {
      e.buttons |= b.bit;
      return true;
    }
  }
  constexpr int16_t kFull = 32767, kFullNeg = -32768;
  if (name == "LT") e.left_trigger = 255;
  else if (name == "RT") e.right_trigger = 255;
  else if (name == "LS_UP") e.ly = kFull;
  else if (name == "LS_DOWN") e.ly = kFullNeg;
  else if (name == "LS_LEFT") e.lx = kFullNeg;
  else if (name == "LS_RIGHT") e.lx = kFull;
  else if (name == "RS_UP") e.ry = kFull;
  else if (name == "RS_DOWN") e.ry = kFullNeg;
  else if (name == "RS_LEFT") e.rx = kFullNeg;
  else if (name == "RS_RIGHT") e.rx = kFull;
  else return false;
  return true;
}

// The anchors the script names (lower case) and when each came (the script's clock; < 0: not yet).
std::mutex g_anchor_mutex;
std::vector<std::pair<std::string, double>> g_anchors;
std::atomic<bool> g_has_anchors{false};
std::chrono::steady_clock::time_point g_start = std::chrono::steady_clock::now();

// The script's clock: game frames / 60 with mk9_input_script_frames (the SyncTest's frame in its runs), else seconds
// since the input system was made.
double Now() {
  const int64_t synctest_frame = mk9::snapshot::SyncTestScriptFrame();
  return synctest_frame >= 0 && REXCVAR_GET(mk9_input_script_frames) ? double(synctest_frame) / 60.0
         : REXCVAR_GET(mk9_input_script_frames)
             ? double(g_mk9_game_frames.load(std::memory_order_relaxed)) / 60.0
             : std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count();
}

std::string Lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return s;
}

void Want(const std::string& anchor) {
  std::lock_guard lock(g_anchor_mutex);
  for (const auto& [name, at] : g_anchors) {
    if (name == anchor) return;
  }
  g_anchors.emplace_back(anchor, -1.0);
  g_has_anchors = true;
}

// An anchor's time (< 0: not yet).
double AnchorTime(const std::string& anchor) {
  std::lock_guard lock(g_anchor_mutex);
  for (const auto& [name, at] : g_anchors) {
    if (name == anchor) return at;
  }
  return -1.0;
}

void Reach(const std::string& anchor) {
  if (!g_has_anchors.load(std::memory_order_relaxed)) return;
  const std::string key = Lower(anchor);
  std::lock_guard lock(g_anchor_mutex);
  for (auto& [name, at] : g_anchors) {
    if (name == key && at < 0) {
      at = Now();
      REXLOG_INFO("[script] anchor '{}' at {:.2f} s", anchor, at);
    }
  }
}

void ParseLine(std::string line, std::vector<Event>& out) {
  if (auto hash = line.find('#'); hash != std::string::npos) line.resize(hash);
  std::istringstream in(line);
  Event e;
  std::string names;
  if (const size_t first = line.find_first_not_of(" \t"); first != std::string::npos && line[first] == '@') {
    in >> e.anchor;
    e.anchor = Lower(e.anchor.substr(1));
    if (e.anchor.empty()) return;
    Want(e.anchor);
  }
  if (!(in >> e.start_s >> names)) return;
  for (std::string word; in >> word;) {  // the hold, "!<anchor>"
    if (word[0] == '!' && word.size() > 1) {
      e.until = Lower(word.substr(1));
      Want(e.until);
    } else {
      try {
        e.hold_s = std::stod(word);
      } catch (...) {
      }
    }
  }
  if (names.size() > 3 && (names[0] == 'P' || names[0] == 'p') && names[1] >= '1' && names[1] <= '4' &&
      names[2] == ':') {
    e.pad = names[1] - '1';
    names = names.substr(3);
  } else if (names.compare(0, 3, "UI:") == 0) {
    e.pad = kOverlayPad;
    names = names.substr(3);
  }
  std::istringstream parts(names);
  for (std::string name; std::getline(parts, name, '+');) {
    std::transform(name.begin(), name.end(), name.begin(), ::toupper);
    if (!ApplyName(name, e)) {
      REXLOG_WARN("[script] unknown button '{}' in \"{}\"", name, line);
      return;
    }
  }
  e.text = names;
  out.push_back(e);
}

// MK9_TEST_STICK_NOISE's trembling (above GetDeviceState): each pad's own pseudo-random steps and resting points.
void Tremble(int pad, int n, int16_t& lx, int16_t& ly, int16_t& rx, int16_t& ry, uint8_t& lt, uint8_t& rt) {
  static uint32_t state[kScriptPads];
  static int rest[kScriptPads][4];
  uint32_t& s = state[pad];
  if (!s) {
    s = 0x9E3779B9u * uint32_t(pad + 1);
    const int start[4] = {n * 3, -n * 2, n, -n};  // off centre, well inside any dead zone
    for (int i = 0; i < 4; ++i) rest[pad][i] = start[i];
  }
  auto next = [&s] {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
  };
  int16_t* axes[4] = {&lx, &ly, &rx, &ry};
  for (int i = 0; i < 4; ++i) {
    int16_t& a = *axes[i];
    if (a == 0) {
      if (next() % 4 == 0) {  // a resting stick moves now and then, a little
        rest[pad][i] += int(next() % uint32_t(n / 4 + 1)) - n / 8;
        rest[pad][i] = std::clamp(rest[pad][i], -n * 4, n * 4);
      }
      a = int16_t(rest[pad][i]);
    } else {
      a = int16_t((a > 0 ? 26000 : -26000) + int(next() % uint32_t(2 * n + 1)) - n);
    }
  }
  for (uint8_t* t : {&lt, &rt}) {
    if (*t) *t = uint8_t(200 + next() % 56);
  }
}

// mk9-lauta (2026-12-11, tests): MK9_TEST_CHAOS=<seed>: player 1's scripted pad plays by itself once the first fight
// is in play (the script drives the menus up to it). In a fight, a busy random player (walks, attacks, strings,
// specials and enhanced ones, blocks, jumps, throws, dashes, X-Rays); in the Finish Him random motions (a fatality now
// and then); at the select screen the cursor moved and fighters, costumes and stages picked; at the end of a match a
// rematch or the select screen. Long online soak tests (crashes, hangs, desyncs) that never go off a script's path.
namespace chaos {

uint32_t Seed() {
  static const uint32_t seed = [] {
    const char* v = std::getenv("MK9_TEST_CHAOS");
    return v ? uint32_t(std::strtoul(v, nullptr, 10)) : uint32_t(std::max(0, REXCVAR_GET(mk9_test_chaos)));
  }();
  return seed;
}

std::atomic<uint8_t*> g_base{nullptr};  // the guest memory (OnFrame)

struct Pad {
  uint16_t buttons = 0;
  uint8_t lt = 0, rt = 0;
};

constexpr uint16_t kUp = rex::input::X_INPUT_GAMEPAD_DPAD_UP, kDown = rex::input::X_INPUT_GAMEPAD_DPAD_DOWN,
                   kLeft = rex::input::X_INPUT_GAMEPAD_DPAD_LEFT, kRight = rex::input::X_INPUT_GAMEPAD_DPAD_RIGHT,
                   kA = rex::input::X_INPUT_GAMEPAD_A, kB = rex::input::X_INPUT_GAMEPAD_B,
                   kX = rex::input::X_INPUT_GAMEPAD_X, kY = rex::input::X_INPUT_GAMEPAD_Y,
                   kStart = rex::input::X_INPUT_GAMEPAD_START, kRB = rex::input::X_INPUT_GAMEPAD_RIGHT_SHOULDER;

class Player {
 public:
  explicit Player(uint32_t seed) : s_(seed * 2654435761u + 0x9E3779B9u) {}

  // The pad for the presented frame `frame` (stepped once a frame, whoever reads it).
  Pad Step(uint64_t frame) {
    if (frame == last_frame_) return now_;
    last_frame_ = frame;
    uint8_t* base = g_base.load(std::memory_order_relaxed);
    const int state = base ? mk9::fight_state::State(base) : -1;
    if (state == mk9::fight_state::kStatePlay && !started_) {
      started_ = true;
      REXLOG_INFO("[chaos] the first fight is in play: the pad plays by itself from here (seed {})", Seed());
    }
    if (!started_) return now_ = {};
    if (state != state_) {  // a new screen: what was planned for the last one goes
      state_ = state;
      state_frames_ = 0;
      plan_.clear();
      at_ = 0;
      left_ = 0;
      if (state == mk9::fight_state::kStatePlay) axis_known_ = false;
    }
    ++state_frames_;
    if (state == mk9::fight_state::kStatePlay && base) Face(base);
    while (left_ <= 0) {
      if (at_ >= plan_.size()) {
        plan_.clear();
        at_ = 0;
        Plan(state);
      }
      left_ = plan_[at_].first;
      now_ = plan_[at_].second;
      ++at_;
    }
    --left_;
    return now_;
  }

 private:
  uint32_t Next() {
    s_ ^= s_ << 13;
    s_ ^= s_ >> 17;
    s_ ^= s_ << 5;
    return s_;
  }
  int Range(int lo, int hi) { return lo + int(Next() % uint32_t(hi - lo + 1)); }
  bool Chance(int percent) { return int(Next() % 100) < percent; }
  uint16_t Button() {
    static const uint16_t kButtons[] = {kX, kY, kA, kB};
    return kButtons[Next() % 4];
  }
  void Add(int frames, uint16_t buttons, uint8_t lt = 0, uint8_t rt = 0) { plan_.push_back({frames, {buttons, lt, rt}}); }
  void Idle(int lo, int hi) { Add(Range(lo, hi), 0); }

  // Forward and back on the screen for this machine's fighter: towards the other one along the fight's axis (actor
  // +0xE0), its sign on the screen taken at the fight's start (player 1 begins on the left).
  void Face(uint8_t* base) {
    float me[3], them[3];
    const int player = mk9::netplay::Active() ? mk9::netplay::LocalPlayer() : 0;
    if (!mk9::fight_state::Position(base, player, me) || !mk9::fight_state::Position(base, 1 - player, them)) return;
    if (!axis_known_) {
      const float left = player == 0 ? me[1] : them[1], right = player == 0 ? them[1] : me[1];
      right_is_plus_ = right > left;
      axis_known_ = true;
    }
    const bool them_plus = them[1] > me[1];
    forward_ = them_plus == right_is_plus_ ? kRight : kLeft;
    back_ = forward_ == kRight ? kLeft : kRight;
  }

  // A motion (a special's): its directions, 3 frames each.
  void Motion() {
    const uint16_t f = forward_, b = back_;
    const std::vector<std::vector<uint16_t>> kMotions = {
        {b, f}, {f, b}, {kDown, f}, {kDown, b}, {f, f}, {b, b}, {kDown, kUp}, {kDown, kDown},
        {f, kDown, b}, {b, kDown, f}, {kDown, uint16_t(kDown | f), f}, {kDown, uint16_t(kDown | b), b}};
    for (uint16_t d : kMotions[Next() % kMotions.size()]) Add(3, d);
  }

  void Plan(int state) {
    switch (state) {
      case mk9::fight_state::kStatePlay: {
        const int r = Range(0, 99);
        if (r < 22) {  // walk (in, mostly: the fights end by KO, not by time)
          Add(Range(8, 30), Chance(82) ? forward_ : back_);
        } else if (r < 46) {  // an attack, a direction with it now and then
          const int d = Range(0, 99);
          const uint16_t dir = d < 50 ? 0 : d < 70 ? kDown : d < 85 ? forward_ : back_;
          Add(Range(3, 6), uint16_t(dir | Button()));
          Idle(4, 14);
        } else if (r < 60) {  // a special
          Motion();
          Add(4, Button());
          Idle(6, 20);
        } else if (r < 64) {  // block (low now and then)
          Add(Range(10, 30), Chance(30) ? kDown : 0, 0, 255);
        } else if (r < 70) {  // a jump, an attack in the air
          const int d = Range(0, 2);
          Add(6, uint16_t(kUp | (d == 1 ? forward_ : d == 2 ? back_ : 0)));
          Idle(6, 14);
          Add(4, Button());
          Idle(10, 25);
        } else if (r < 74) {  // a throw
          Add(4, uint16_t(kRB | (Chance(50) ? forward_ : 0)));
          Idle(8, 20);
        } else if (r < 78) {  // an X-Ray (with a full bar)
          Add(6, 0, 255, 255);
          Idle(10, 30);
        } else if (r < 82) {  // an enhanced special
          Motion();
          Add(4, Button(), 0, 255);
          Idle(6, 20);
        } else if (r < 86) {  // a dash
          const uint16_t d = Chance(70) ? forward_ : back_;
          Add(3, d);
          Add(3, 0);
          Add(3, d);
          Idle(4, 12);
        } else if (r < 92) {  // a string
          for (int i = Range(2, 4); i > 0; --i) {
            Add(4, Button());
            Add(Range(5, 9), 0);
          }
        } else {
          Idle(5, 25);
        }
        break;
      }
      case mk9::fight_state::kStateFinish:  // FINISH HIM: motions and a button (a fatality now and then)
        if (const std::string moves = REXCVAR_GET(mk9_test_finisher); moves.size() > 1 && state_frames_ <= 480) {
          if (state_frames_ > 60) Add(14, back_);  // from close to far: one of the tries has its distance
          Add(4, 0, 0, 255);
          for (size_t i = 0; i + 1 < moves.size(); ++i) {
            const char c = moves[i];
            Add(3, c == 'F' ? forward_ : c == 'B' ? back_ : c == 'U' ? kUp : kDown, 0, 255);
            Add(3, 0, 0, 255);
          }
          const char c = moves.back();
          Add(4, c == 'X' ? kX : c == 'Y' ? kY : c == 'B' ? kB : kA);
          Idle(20, 40);
          break;
        }
        if (state_frames_ > 480) {  // the winner's pose and CONTINUE?: a rematch, or a new fighter
          Idle(20, 60);
          if (Chance(40)) {
            Add(3, kDown);
            Idle(8, 14);
          }
          Add(3, kA);
          Idle(40, 80);
        } else if (Chance(65)) {
          static const uint16_t kDirs[] = {kUp, kDown, kLeft, kRight};
          for (int i = Range(3, 5); i > 0; --i) {
            Add(4, kDirs[Next() % 4]);
            Add(2, 0);
          }
          Add(4, Chance(15) ? kRB : Button());
          Idle(10, 30);
        } else {
          Add(Range(5, 25), Chance(50) ? forward_ : back_);
        }
        break;
      case mk9::fight_state::kStateSelect: {  // the cursor moved, a fighter (a costume, a stage) picked
        Idle(10, 30);
        const int r = Range(0, 99);
        static const uint16_t kDirs[] = {kUp, kDown, kLeft, kRight};
        if (r < 55) {
          Add(3, kDirs[Next() % 4]);
        } else if (r < 90) {
          Add(3, kA);
        } else if (r < 95) {
          Add(3, kStart);  // the costume menu
        } else {
          Add(3, kY);  // the stage
        }
        break;
      }
      case 9:  // CONTINUE?: a rematch, or the select screen
        Idle(30, 90);
        if (Chance(35)) {
          Add(3, kDown);
          Idle(8, 14);
        }
        Add(3, kA);
        Idle(30, 60);
        break;
      default:  // loads, the VS screen and the rest: A now and then
        Idle(40, 90);
        Add(3, kA);
        break;
    }
  }

  uint32_t s_;
  std::vector<std::pair<int, Pad>> plan_;
  size_t at_ = 0;
  int left_ = 0;
  uint64_t last_frame_ = ~0ull;
  Pad now_;
  bool started_ = false;
  int state_ = -1, state_frames_ = 0;
  bool axis_known_ = false, right_is_plus_ = true;
  uint16_t forward_ = kRight, back_ = kLeft;
};

}  // namespace chaos

class ScriptInputDriver final : public rex::input::InputDriver {
 public:
  explicit ScriptInputDriver(std::vector<Event> events)
      : InputDriver(nullptr, 0), events_(std::move(events)), logged_(events_.size(), 0) {
    g_start = std::chrono::steady_clock::now();
    used_[0] = true;  // pad 1 always (the tests' player 1)
    for (const Event& e : events_) used_[e.pad] = true;
    if (used_[kOverlayPad]) g_overlay_driver.store(this, std::memory_order_relaxed);
  }

  // mk9-lauta (2026-12-22): the script's "UI:" pad now (the overlay's: mk9_overlay_input.cpp OnFrame).
  static bool OverlayPad(rex::input::X_INPUT_STATE* out) {
    ScriptInputDriver* driver = g_overlay_driver.load(std::memory_order_relaxed);
    return driver && driver->Read(kOverlayPad, out) == X_ERROR_SUCCESS;
  }

  X_STATUS Setup() override { return X_STATUS_SUCCESS; }

  // A device for each pad the script uses: "Script" (pad 1), "Script 2"... (mk9_controls.cpp seats them).
  void EnumerateDevices(std::vector<DeviceInfo>& out) override {
    for (int pad = 0; pad < kScriptPads; ++pad) {
      if (!used_[pad]) continue;
      DeviceInfo info;
      info.id = static_cast<DeviceId>(uint32_t(kScriptDevice) + uint32_t(pad));
      info.name = pad ? "Script " + std::to_string(pad + 1) : std::string("Script");
      info.synthetic = true;
      out.push_back(info);
    }
  }

  X_RESULT GetDeviceState(DeviceId id, rex::input::X_INPUT_STATE* out_state) override {
    const int pad = PadOf(id);
    if (pad < 0 || !used_[pad]) return X_ERROR_DEVICE_NOT_CONNECTED;
    if (!out_state) return X_ERROR_SUCCESS;
    return Read(pad, out_state);
  }

  X_RESULT Read(int pad, rex::input::X_INPUT_STATE* out_state) {
    const double now = Now();
    uint16_t buttons = 0;
    uint8_t lt = 0, rt = 0;
    int16_t lx = 0, ly = 0, rx = 0, ry = 0;
    std::lock_guard lock(mutex_);
    for (size_t i = 0; i < events_.size(); ++i) {
      const auto& e = events_[i];
      if (e.pad != pad) continue;
      double start = e.start_s;
      if (!e.anchor.empty()) {  // from its anchor, once it came
        const double at = AnchorTime(e.anchor);
        if (at < 0) continue;
        start += at;
      }
      if (!e.until.empty() && logged_[i] == 0) {  // not started yet, and its "until" anchor came before its start
        const double until = AnchorTime(e.until);
        if (until >= 0 && start >= until) continue;
      }
      const bool active = now >= start && now < start + e.hold_s;
      if (active) {
        buttons |= e.buttons;
        lt = std::max(lt, e.left_trigger);
        rt = std::max(rt, e.right_trigger);
        if (e.lx) lx = e.lx;
        if (e.ly) ly = e.ly;
        if (e.rx) rx = e.rx;
        if (e.ry) ry = e.ry;
      }
      // 0 = not yet, 1 = pressed, 2 = released: log each transition once.
      if (active && logged_[i] == 0) {
        logged_[i] = 1;
        REXLOG_INFO("[script] {:.2f} s: press {}{} (for {:.2f} s)", now, PadName(e.pad), e.text, e.hold_s);
      } else if (!active && now >= start + e.hold_s && logged_[i] < 2) {
        logged_[i] = 2;
        REXLOG_INFO("[script] {:.2f} s: release {}{}", now, PadName(e.pad), e.text);
      }
    }
    // mk9-lauta (2026-12-11, tests): MK9_TEST_CHAOS: player 1's pad plays by itself once the first fight came
    if (pad == 0 && chaos::Seed()) {
      const chaos::Pad c = chaos_.Step(g_mk9_game_frames.load(std::memory_order_relaxed));
      buttons |= c.buttons;
      lt = std::max(lt, c.lt);
      rt = std::max(rt, c.rt);
    }
    // mk9-lauta (2026-11-22, tests): MK9_TEST_STICK_NOISE=<n>: the scripted sticks and triggers tremble like a real
    // pad's: a stick at rest a little off centre and moving now and then, a tilted one short of the edge and moving by
    // up to n every read, a pressed trigger anywhere from 200 to 255. What a session makes of a real pad (the scripted
    // ones never trembled, online_buttons.h ToGameAnalog).
    static const int noise = [] {
      const char* v = std::getenv("MK9_TEST_STICK_NOISE");
      return v ? std::max(0, std::atoi(v)) : 0;
    }();
    if (noise > 0 && pad < kScriptPads) Tremble(pad, noise, lx, ly, rx, ry, lt, rt);
    const uint64_t key = uint64_t(buttons) | uint64_t(lt) << 16 | uint64_t(rt) << 24 |
                         uint64_t(uint16_t(lx)) << 32 | uint64_t(uint16_t(ly)) << 48;
    PadState& last = last_[pad];
    if (key != last.key || rx != last.rx || ry != last.ry) {
      ++last.packet;
      last.key = key;
      last.rx = rx;
      last.ry = ry;
    }
    std::memset(out_state, 0, sizeof(*out_state));
    out_state->packet_number = last.packet;
    out_state->gamepad.buttons = buttons;
    out_state->gamepad.left_trigger = lt;
    out_state->gamepad.right_trigger = rt;
    out_state->gamepad.thumb_lx = lx;
    out_state->gamepad.thumb_ly = ly;
    out_state->gamepad.thumb_rx = rx;
    out_state->gamepad.thumb_ry = ry;
    return X_ERROR_SUCCESS;
  }

  X_RESULT GetDeviceCapabilities(DeviceId id, uint32_t, rex::input::X_INPUT_CAPABILITIES* out_caps) override {
    if (PadOf(id) < 0 || !used_[PadOf(id)]) return X_ERROR_DEVICE_NOT_CONNECTED;
    if (out_caps) {
      std::memset(out_caps, 0, sizeof(*out_caps));
      out_caps->type = 0x01;      // XINPUT_DEVTYPE_GAMEPAD
      out_caps->sub_type = 0x01;  // XINPUT_DEVSUBTYPE_GAMEPAD
      out_caps->gamepad.buttons = 0xFFFF;
      out_caps->gamepad.left_trigger = 0xFF;
      out_caps->gamepad.right_trigger = 0xFF;
      out_caps->gamepad.thumb_lx = static_cast<int16_t>(0x7FFF);
      out_caps->gamepad.thumb_ly = static_cast<int16_t>(0x7FFF);
      out_caps->gamepad.thumb_rx = static_cast<int16_t>(0x7FFF);
      out_caps->gamepad.thumb_ry = static_cast<int16_t>(0x7FFF);
    }
    return X_ERROR_SUCCESS;
  }

  X_RESULT SetDeviceVibration(DeviceId id, rex::input::X_INPUT_VIBRATION*) override {
    return PadOf(id) >= 0 && used_[PadOf(id)] ? X_ERROR_SUCCESS : X_ERROR_DEVICE_NOT_CONNECTED;
  }

  X_RESULT GetDeviceKeystroke(DeviceId id, uint32_t, rex::input::X_INPUT_KEYSTROKE*) override {
    return PadOf(id) >= 0 && used_[PadOf(id)] ? X_ERROR_EMPTY : X_ERROR_DEVICE_NOT_CONNECTED;
  }

 private:
  std::vector<Event> events_;
  std::mutex mutex_;
  std::vector<uint8_t> logged_;
  struct PadState {
    uint32_t packet = 1;
    uint64_t key = 0;
    int16_t rx = 0, ry = 0;
  };
  static std::string PadName(int pad) {
    return pad == kOverlayPad ? std::string("UI:") : pad ? fmt::format("P{}:", pad + 1) : std::string();
  }

  static inline std::atomic<ScriptInputDriver*> g_overlay_driver{nullptr};
  PadState last_[kScriptPads + 1];
  bool used_[kScriptPads + 1] = {};
  chaos::Player chaos_{chaos::Seed()};
};

std::vector<Event> LoadScript() {
  std::vector<Event> events;
  std::istringstream inline_script{std::string(REXCVAR_GET(mk9_input_script))};
  for (std::string line; std::getline(inline_script, line, ';');) ParseLine(line, events);
  const std::string path = REXCVAR_GET(mk9_input_script_file);
  if (!path.empty()) {
    std::ifstream file(path);
    if (!file) REXLOG_WARN("[script] cannot open {}", path);
    for (std::string line; std::getline(file, line);) ParseLine(line, events);
  }
  return events;
}

}  // namespace

void NotePackage(const std::string& name) { Reach(name); }

void NewFrame() {
  auto* runtime = rex::Runtime::instance();
  auto* input = runtime ? static_cast<rex::input::InputSystem*>(runtime->input_system()) : nullptr;
  if (input) input->NewFrame();
}

bool OverlayPad(rex::input::X_INPUT_STATE* out) { return ScriptInputDriver::OverlayPad(out); }

void OnFrame(uint8_t* base) {
  if (chaos::Seed()) chaos::g_base.store(base, std::memory_order_relaxed);
  if (!g_has_anchors.load(std::memory_order_relaxed)) return;
  if (mk9::fight_state::State(base) == mk9::fight_state::kStatePlay) Reach("fight");
}

std::unique_ptr<rex::system::IInputSystem> CreateInputSystem(bool tool_mode) {
  mk9::controls::FindMappingsFile();  // before SDL starts and reads it
#if defined(__ANDROID__)
  if (REXCVAR_GET(mk9_test_no_controllers)) SDL_SetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0x0001/0x0001");
#endif
  auto input = rex::input::CreateDefaultInputSystem(tool_mode);
  // mk9-nx (2026-11-08): the keyboard on the player the options say (mk9_controls.h)
  input->SetDeviceAssignment(mk9::controls::CreateAssignment());
  if (!tool_mode) {
    // mk9-lauta (2026-12-15): the on-screen touch controls' pad, "Touch", on player 1 (mk9_touch.h)
    if (auto touch = mk9::touch::CreateDriver()) input->AddDriver(std::move(touch));
    auto events = LoadScript();
    if (!events.empty() || chaos::Seed()) {
      int pads = 1;
      for (const Event& e : events) pads = std::max(pads, e.pad == kOverlayPad ? 1 : e.pad + 1);
      REXLOG_INFO("[script] scripted gamepad on player 1{}: {} events, last at {:.1f} s",
                  pads > 1 ? fmt::format(" (and pads 2-{} on the next players)", pads) : std::string(), events.size(),
                  events.empty() ? 0.0 : events.back().start_s);
      input->AddDriver(std::make_unique<ScriptInputDriver>(std::move(events)));
    }
  }
  return input;
}

}  // namespace mk9::script_input
