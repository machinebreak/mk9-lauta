// MK9 online: what a fight's state says about the match (mk9-lauta, 2026-11-10): the fighters' characters and health,
// for the players' records (who won, with whom).

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace mk9::fight_state {

// The character player 0 or 1 fights with, as the game names it ("CHAR_SCORPION"; "" when there is none). Game thread.
std::string CharacterName(uint8_t* base, int player);
// That name for people ("Scorpion", "Sub-Zero"); one already so stays as it is.
std::string DisplayName(const std::string& game_name);
// The fighter's health, 0-1 (-1: no fighter). Game thread.
float Health(uint8_t* base, int player);

// The game's state (its GS_ names: sub_829B01D8), -1 when there is no game object yet. Game thread.
// mk9-lauta (2026-12-09): kStateFinish: the match decided, the fight goes on to its end (FINISH HIM, the fatality, the
// winner's pose); then 9 for a frame and the next load
enum GameState : int { kStateLoadingFight = 1, kStateAttract = 2, kStateMainMenu = 3, kStateSelect = 7, kStatePlay = 8, kStateFinish = 11 };
int State(uint8_t* base);

// mk9-lauta (2026-11-17): the game's mode ([[0x833848D4] + 8], as the scripts ask it: 0 the Ladder, 1 VERSUS, 2
// Practice, 12 / 13 Test Your Luck), -1 when there is none. Game thread.
int Mode(uint8_t* base);

// mk9-lauta (2026-11-17): what the frame data reads of a fighter at a frame's boundary (mk9_frame_data.h; found with
// mk9_fighter_dump in Practice and checked against the community's MK9 frame data, engine-map.md). Game thread.
struct FighterFrame {
  uint32_t action = 0;      // object +0x1D4: what it does, its kind in bits 8-15: 0x52 / 0x53 an attack standing /
                            // crouching, 0x46 / 0x47 hit, 0x0A blocking, 0x20 walking or jumping, 0x01 crouching; 0
                            // standing. Kinds with 0x40 hold the fighter (it cannot act)
  uint32_t move = ~0u;      // +0x188: the attack's id (~0u: none), a new one for each attack
  uint32_t attack = 0;      // +0x2F74: the attack's state: 1 under way, 3 once it touched (a hit or a block)
  float animation = 0.0f;   // +0x2D4: the frame of its animation (-1 at a new animation's first)
  float health = 0.0f;      // +0x78C0
};
// False when there is no fighter object (or it cannot be read).
bool ReadFighter(uint8_t* base, int player, FighterFrame* out);
// mk9-lauta (2026-12-22): whether an offline fight stands still (the pause menu): both fighters' animations at the same
// frame for a third of a second. Watch: each frame's boundary (game thread); Paused: any thread (Practice's panels hide).
void Watch(uint8_t* base);
bool Paused();
// mk9-lauta (2026-12-22): whether the fight's first round started: the fighters' entrances are over and the game's bars
// are on the screen (the names under them wait for it). The game thread says it (mk9_capture.cpp's hooks of the stage's
// and the rounds' start); any thread asks.
void SetRoundStarted(bool started);
bool RoundStarted();
// mk9-lauta (2026-11-18): a fighter's position, its actor's location (+0xDC, +0xE0, +0xE4: x, y, z). False with no
// fighter (or it cannot be read).
void DumpPlayers(uint8_t* base);  // diagnostic (MK9_TEST_TAG_DUMP)
bool Position(uint8_t* base, int player, float out[3]);
// mk9-lauta (2026-11-23): a fighter put somewhere else (Practice's reset in a corner): its actor's location written.
// Game thread, at a frame's boundary. False with no fighter.
bool SetPosition(uint8_t* base, int player, const float in[3]);

// A match decided (the fight's mode over: netplay.cpp), as both games see it.
struct Result {
  int me = 0;                 // this machine's player (0: the host, player 1)
  std::string characters[2];  // DisplayName, by player
  float health[2] = {-1, -1};
  bool tag = false;           // a tag match (two fighters a side): no winner taken
  // mk9-lauta (2026-12-09): the quitality: decided by a player leaving the fight (its health then: 1 the one who
  // stayed, 0 the one who left)
  bool quit = false;
};
// The game thread reports it (at the frame the fight's mode ended); the online screens take it (any thread).
void Report(uint8_t* base, int me);
// mk9-lauta (2026-12-09): a 1v1 fight that ended with a player leaving it (or going quiet): won by the one who stayed.
void Forfeit(uint8_t* base, int me, bool won);
bool Take(Result* out);

// mk9_diag_fighters: each fighter's character and health in the log.
void Diagnose(uint8_t* base);
// The fighters' state for a fight's sync hash (A2): seed and the fight's state hashed (seed as it is out of a fight).
// The ranges are the ones the two machines always had the same (fighter_diff.py). Game thread, at a frame's boundary;
// key: the frame's (epoch << 32 | frame), whose hashed bytes are kept (the latest 64 frames) for a desync's report.
uint64_t HashFighters(uint8_t* base, uint64_t seed, uint64_t key);
// The fight as the players see it: each player's health (object +0x78C0, 8 bytes) and position (actor +0xDC, 12 bytes),
// hashed into seed (seed as it is out of a fight's play or with a fighter missing). What the two screens show apart:
// netplay.cpp's sync hash has it (a desync the players hear of), as HashFighters is a diagnostic. Game thread.
uint64_t HashCore(uint8_t* base, uint64_t seed);
// A desync's report (A3): the kept frames of upto's epoch up to it, with the ranges they come from, to a file
// (tools/online/desync_report.py compares the two players'). Game thread.
bool WriteFighters(const std::filesystem::path& file, uint64_t upto);
// The rollback SyncTest (snapshot.cpp, mk9_synctest): at a frame's boundary at rest, the fighters' whole state (each
// player's block of the match's info, fighter object and actor) after the frame `key` (the game's frame counter): its
// first run kept, a run again compared word by word; the words that came out otherwise are logged ("[synctest]
// fighters") and counted (SyncTestFighterSummary). What a rollback does not bring back the same in the fighters.
void SyncTestFighters(uint8_t* base, uint32_t key);
std::string SyncTestFighterSummary();
// mk9_net_test_desync_frame (tests): right before that game frame runs (each run of it), the guest (player 1) takes
// 5 % of player 1's fighter's health. Host-side write: the timeline does not see its page change (a rollback past it
// does not undo it, a run again takes 5 % more). player: netplay::LocalPlayer().
void TestDesync(uint8_t* base, int player);
// mk9_fighter_dump (tests): at a frame's boundary in a fight, every mk9_fighter_dump_every frames of the game's frame
// counter, each player's block of the match's info and the start of their fighter's object, to a file. Game thread.
void DumpFighters(uint8_t* base);

}  // namespace mk9::fight_state
