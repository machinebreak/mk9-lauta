// mk9-lauta (2026-12-23, tests): mk9_input_test.h.

#include "mk9_input_test.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <thread>
#include <utility>

#include <rex/input/sdl/sdl_input_driver.h>
#include <rex/logging.h>

#include "online/fight_state.h"

namespace mk9::online {
uint64_t CurrentFrame();  // mk9_capture.cpp
}

namespace mk9::input_test {
namespace {

using Clock = std::chrono::steady_clock;

std::atomic<bool> g_fighting{true};  // false: a timeline that waits for the fight ("@fight")

const char* Env(const char* name) {
  const char* value = std::getenv(name);
  return value && *value ? value : nullptr;
}

}  // namespace

std::vector<Item> Timeline(const char* variable) {
  std::vector<Item> items;
  const char* text = Env(variable);
  if (!text) return items;
  std::string all = text;
  if (all[0] == '@') {
    std::ifstream file(all.substr(1));
    if (!file) REXLOG_WARN("[test] {}: cannot open {}", variable, all.substr(1));
    std::stringstream content;
    content << file.rdbuf();
    all = content.str();
  }
  for (char& c : all) {
    if (c == ';' || c == '\r') c = '\n';
  }
  std::istringstream lines(all);
  for (std::string line; std::getline(lines, line);) {
    if (line == "@fight") g_fighting.store(false, std::memory_order_relaxed);
    const size_t space = line.find(' ');
    if (space == std::string::npos || space + 1 >= line.size()) continue;
    if (line[space + 1] != '+' && line[space + 1] != '-') return {};  // (MK9_TEST_KEYS' older form)
    Item item;
    item.at_s = std::atof(line.substr(0, space).c_str());
    std::istringstream names(line.substr(space + 1));
    for (std::string name; std::getline(names, name, ',');) {
      if (name.size() > 1) item.changes.emplace_back(name.substr(1), name[0] == '+');
    }
    items.push_back(std::move(item));
  }
  return items;
}

void Run(std::vector<Item> items, std::function<void(const Item&)> play) {
  std::thread([items = std::move(items), play = std::move(play)] {
    while (!g_fighting.load(std::memory_order_relaxed)) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const auto start = Clock::now();
    for (const Item& item : items) {
      std::this_thread::sleep_until(start + std::chrono::microseconds(int64_t(item.at_s * 1e6)));
      play(item);
    }
    REXLOG_INFO("[test] the timeline is over ({} items)", items.size());
  }).detach();
}

void StartPad() {
  auto items = Timeline("MK9_TEST_PAD");
  if (items.empty()) return;
  Run(std::move(items), [](const Item& item) {
    for (const auto& [name, down] : item.changes) {
      const size_t colon = name.find(':');
      const float value = !down ? 0.0f : colon == std::string::npos ? 1.0f : float(std::atof(name.c_str() + colon + 1));
      if (!rex::input::sdl::SetTestPad(name.substr(0, colon).c_str(), value)) {
        REXLOG_WARN("[test] the virtual controller has no '{}'", name);
      }
    }
  });
}

bool LoggingMoves() {
  static const bool on = Env("MK9_TEST_MOVES") != nullptr;
  return on;
}

void BeforePads() {
  static const std::pair<int, int> hitch = [] {
    std::pair<int, int> h{0, 0};
    if (const char* text = Env("MK9_TEST_HITCH")) {
      h.first = std::atoi(text);
      if (const char* ms = std::strchr(text, ' ')) h.second = std::atoi(ms);
    }
    return h;
  }();
  if (hitch.first <= 0) return;
  if (mk9::online::CurrentFrame() % uint64_t(hitch.first) == 0) {
    std::this_thread::sleep_for(std::chrono::milliseconds(hitch.second));
  }
}

void AfterPads(uint8_t* base) {
  if (!LoggingMoves()) return;
  if (fight_state::State(base) == fight_state::kStatePlay) {
    static int frames = 0;
    if (++frames == 200) g_fighting.store(true, std::memory_order_relaxed);
    static uint32_t moves[2] = {~0u, ~0u};
    static float health[2] = {-1, -1};
    for (int player = 0; player < 2; ++player) {
      fight_state::FighterFrame f;
      if (!fight_state::ReadFighter(base, player, &f)) continue;
      if (f.move != moves[player]) {
        REXLOG_INFO("[moves] frame {} fighter {}: attack {:08X} (action {:08X})", mk9::online::CurrentFrame(), player, f.move, f.action);
      }
      if (f.health < health[player]) {
        REXLOG_INFO("[moves] frame {} fighter {}: hit, health {:.3f} -> {:.3f}", mk9::online::CurrentFrame(), player, health[player], f.health);
      }
      moves[player] = f.move;
      health[player] = f.health;
    }
  }
  static uint8_t last[2][12] = {};
  for (int user = 0; user < 2; ++user) {
    const uint8_t* pad = base + 0x83425370 + 260 * user;  // the raw state's pad (sub_829D5230)
    if (std::memcmp(pad, last[user], 12) == 0) continue;
    std::memcpy(last[user], pad, 12);
    const auto be = [](const uint8_t* p) { return int16_t(uint16_t(p[0]) << 8 | p[1]); };
    REXLOG_INFO("[moves] frame {} user {}: buttons {:04X} triggers {} {} stick {} {}", mk9::online::CurrentFrame(), user,
                uint16_t(be(pad)), pad[2], pad[3], be(pad + 4), be(pad + 6));
  }
}

}  // namespace mk9::input_test
