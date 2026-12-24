// What the preview's scenes set and its stand-ins (mocks.cpp) answer with.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "mk9_kratos.h"
#include "mk9_updater.h"
#include "online/fight_state.h"
#include "online/lobby.h"
#include "online/netplay.h"
#include "online/profiles.h"
#include "online/room.h"
#include "online/stats.h"

namespace preview {

struct World {
  mk9::lobby::State lobby;
  mk9::room::State room;
  mk9::netplay::SessionInfo session;
  mk9::stats::Summary totals;
  std::vector<mk9::stats::Match> matches;
  std::map<std::string, mk9::profiles::Card> profiles;  // the others' (none: no answer)
  mk9::updater::Status updater;
  std::string name = "Lauta", country = "AR";
  std::vector<std::string> blocked;
  bool pad = false;       // a controller in use: its prompts
  bool in_front = true;   // the game's window has the keyboard
  bool touch = false;     // the touch controls on the screen
  int game_state = 8;     // fight_state::GameState: a fight
  mk9::netplay::Preparing preparing;  // a fight's start waiting for its graphics
  int mode = 0;           // fight_state::Mode: 2 Practice
  mk9::fight_state::FighterFrame fighters[2];  // what the game's frame has of them
  std::string swapped;    // renderer_start: the graphics API swapped at this start
  std::string closed;     // last_exit: the game closed by itself the last time
  mk9::kratos::Fetch fetch;
};
extern World g_world;

// The world of most scenes: the lobby online with rooms and people talking, a record of 37 matches.
void Usual();
// The usual room of two, together; of four; and their sessions, in a fight.
void Together();
void Four(bool koth);
void Session(bool fight = true);

// Practice: a run of the game's frames through the panels' own code (the frame data, the recorder, the inputs).
// buttons: player 1's XInput bits; frames: how many.
void Practice();
void Frames(int frames, uint16_t buttons = 0, uint8_t right_trigger = 0);
// An attack of player 1's: its startup, whether it is blocked, and who is free first.
void Attack(int startup, bool blocked, int advantage, int recovery);

// A finger on the touch controls (an SDL event's type; a point of the window, 0-1).
void Finger(uint32_t type, uint64_t finger, float x, float y);

// A cvar of the game's, as a player would leave it.
void Set(const char* key, const char* value);

}  // namespace preview
