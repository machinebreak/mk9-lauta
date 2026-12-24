// mk9-lauta (2026-12-23, tests): what a player's hands do, with a player's timing, and what the game made of it.
//
// MK9_TEST_KEYS (mk9_controls.cpp) and MK9_TEST_PAD (here, a virtual SDL controller) take a timeline: "@<file>" or the
// text itself, items apart by ';' or a new line, each "<seconds> <+|-><name>[,<+|-><name>...]": '+' presses, '-' lets
// go; keys by SDL's names ("Left", "A", "Keypad 7"), pad buttons by SDL's ("a", "dpleft", "leftshoulder") and axes with
// their value ("+leftx:-0.9", "-leftx"). With a line "@fight" the seconds count from three seconds into the first fight
// (MK9_TEST_MOVES has to be on). MK9_TEST_HITCH="<frames> <ms>": every so many frames the game's thread waits
// that long before it reads the pads, as an online fight's does for the other's inputs. MK9_TEST_MOVES=1: each change
// of the pads the game reads and each move they make, in the log.

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace mk9::input_test {

struct Item {
  double at_s = 0;
  std::vector<std::pair<std::string, bool>> changes;  // the name, pressed
};
// The timeline of an environment variable: empty when it is not set or is not one.
std::vector<Item> Timeline(const char* variable);
// Plays it from now: 'play' at each item's time, on a thread of its own.
void Run(std::vector<Item> items, std::function<void(const Item&)> play);

// Once the window exists: the virtual controller, if there is a timeline for it.
void StartPad();
// The game's thread, before and after the frame reads the pads.
void BeforePads();
void AfterPads(uint8_t* base);
bool LoggingMoves();

}  // namespace mk9::input_test
