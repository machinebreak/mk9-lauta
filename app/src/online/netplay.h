// MK9 online: the two-player session at the game's frame boundary (docs/online/netplay-design.md, path A).
//
// The game reads its gamepads once per frame in sub_829D5230; at its entry (mk9_capture.cpp) OnFrame exchanges this
// frame's inputs with the peer and, in lockstep, waits for theirs. The capture interface's blocks of users 0 and 1
// (sub_82A1C550, also hooked there) then get the session's inputs: player 1 is the host's pad, player 2 the guest's,
// on both machines alike; users 2 and 3 read as disconnected.
//
// Some things the game polls end on each machine's own clock (a full-screen movie playing, a scene getting ready);
// they travel with the inputs as flags, and the game sees them end at the same frame on both machines (Busy, Ready).

#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct PPCContext;

namespace mk9::netplay {

// Things the game polls that end on each machine's own clock: one bit each in the inputs.
enum BusyFlag : uint8_t {
  kBusyMovie = 1 << 0,  // a full-screen movie is playing (sub_829CE600)
  // mk9-lauta (2026-11-24): King of the Hill: this machine's player is AFK (mk9_net_afk): it watches, the line skips
  // it. Not a poll's: the game never asks for it (netplay.cpp reads it from the inputs)
  kBusyAfk = 1 << 7,
};

// Readiness polls (0 = not yet) that end on each machine's own clock: one bit each in the inputs.
enum ReadyFlag : uint8_t {
  kReadyScene = 1 << 0,      // the scripts' last wait before a fight starts (native 824a5268, sub_82A30588)
  kReadyStreaming = 1 << 1,  // the engine's streaming done, waited on just before (native 8247bf38, sub_82A2EAB8)
  kReadyModeGate = 1 << 2,   // the Versus selection's gate to the fight mode (native 824a56d0, sub_82A311D8)
  kReadyTask = 1 << 3,       // mk9-lauta (2026-11-10): the engine's task at 0x8341EF1C done (native 8247b658)
  kReadyMovie = 1 << 4,      // mk9-lauta (2026-11-18): a fight's load waits on a movie (native 82474738, protocol 13)
};

// A session is configured (mk9_net_host / mk9_net_join).
bool Active();
// mk9-lauta (2026-12-11): the game thread waits for another machine now (its inputs, a barrier, the handshake): a
// stall that is the network's or the other game's, not this game's (the hang watch, mk9_hang_watch.h). Any thread.
bool WaitingForPeer();
// mk9-lauta (2026-12-26): how long the game has waited so far for other machines (their inputs, a fight's barrier), and
// whether a fight online is in its opening (its first two seconds, in lockstep while the rollback learns its memory).
// Neither says what this machine can draw. Any thread (sa2_renut_pacing.cpp).
double WaitedMs();
bool FightOpening();
// mk9-lauta (2026-12-23): a fight's start waits for the graphics its stage and its fighters need (mk9_prebuild_wait_s),
// with the picture still: how many of them there were and are left, for how long it has been and how long it may be at
// most. total 0: no wait. Any thread (the line that says so, ui/notices.cpp).
struct Preparing {
  uint32_t total = 0, left = 0;
  float seconds = 0, limit = 0;
};
Preparing PreparingFight();
// mk9-lauta (2026-12-26): the game asks for a package, or has all those it asked for: a stage that is in waits for its
// graphics before its first picture. The game's thread (loading.cpp).
void PackageAsked(const uint8_t* base, const std::string& name);
void PackagesIn();
// mk9-lauta (2026-11-10): this game is a session's (a player's or a spectator's), from its first frame to its last,
// whether the session has started, runs or ended.
bool SessionGame();
// mk9-lauta (2026-11-18): a recording of this session protocol plays back here (a replay, a spectator's feed): this
// release's, and those from 1.4.0 on (12: its fights' loads waited on the movie with each machine's own answer, which
// is what a game watching it gives too; 13, 1.4.1's: the same fights).
bool CanWatchProtocol(int protocol);
// The fight's load waits on its movie with every machine's word (kReadyMovie): a session of this protocol's, or a
// recording of it; not a recording of 1.4.0's.
bool MovieWaitAgreed();
// This machine's player in a session (0 the host, 1 the guest); -1 with no session and for a spectator.
int LocalPlayer();
// mk9-lauta (2026-11-11): the game's state (fight_state.h State) at a recent frame, sessions or not (any thread); -1
// before the game has one.
int GameState();
// Test logs: the epoch and the epoch's frame running, and whether it runs again (a rollback's hidden frames); -1 when no
// session runs.
int64_t FrameRunning(uint32_t* epoch = nullptr, bool* again = nullptr);
// The frame boundary (game thread; ctx: the hook's, for the guest calls a rollback makes). game_frame: the game's
// frame number (1-based, mk9_capture.cpp).
void OnFrame(PPCContext& ctx, uint8_t* base, uint64_t game_frame);
// What the game gets from a busy poll this frame (game thread): local, what the poll gave on this machine. While the
// session runs, it stays busy until neither machine was busy at the frame whose inputs this frame plays (and this
// machine is not now): the same on both.
uint32_t Busy(BusyFlag flag, uint32_t local);
// What the game gets from a readiness poll this frame (game thread): local, what the poll gave on this machine. While
// the session runs, it reads ready only once both machines' polls said ready in the frame before this frame's inputs
// left (s - delay - 1), and not ready otherwise: the same on both.
uint32_t Ready(ReadyFlag flag, uint32_t local);
// The game is about to do something a rollback cannot undo, outside the simulation's memory (game thread, during a
// frame; what: for the log), such as the music changing tracks. In a fight with rollback the frame first waits for the
// other player's inputs up to it. True: every frame so far ran on the right inputs, so no rollback will run this one
// again (go ahead); false: one of them ran on a wrong prediction and this frame will be run again (leave the action to
// the corrected run). Anywhere else: true.
bool ConfirmFrame(const char* what);
// The game asks for a package to load (UObject::LoadPackageAsync; game thread, during a frame). In a fight with
// rollback that only happens once the fight is decided (FINISH HIM's FatalityArt, the victory, the menus after it),
// and what follows (loads, saves, the sound's teardown, the music) cannot be undone: once the frame is confirmed the
// rest of the epoch goes on in lockstep, as after the fight's mode ends. True: go ahead; false: the frame ran on a
// wrong prediction and will be run again, so the load is left to the corrected run (nothing in the frame waits for an
// asynchronous load). package: its name, for the log.
bool AboutToLoad(const char* package = "");
// A barrier both machines reach (game thread, during a frame; what: for the log): the generators are reseeded on the
// spot with the next epoch's seed, and the next frame boundary waits for the other machine (netplay.cpp).
void Barrier(uint8_t* base, const char* what);
// A check of the game's own (sub_82A1C5C0: tag, value; game thread): this frame's go into the sync hash both players
// compare.
void OnCheck(uint32_t tag, uint32_t value);
// Once, at the session's first frame: the seed both players start the game's random number generators from (seed.h).
bool TakeSessionSeed(uint32_t* seed);
// Why a session ended.
enum class EndReason : uint8_t {
  kNone,
  kLeft,      // this player left (Leave)
  kPeerLeft,  // the other player left (its goodbye, here or through the room)
  kPeerLost,  // no word from the other player for mk9_net_timeout_s
  kDesync,    // the two games' sync hashes differed: each game went its own way
  kFailed,    // the session could not start (no path to the other player, a different build)
  kOtherVersion,  // the other player's game is another release of mk9-lauta (SessionInfo::peer_release)
  // mk9-lauta (2026-11-21): a recording (a replay, a spectator's match) of a game with other content than this one's
  // (Kratos, the PS Vita costumes: SessionInfo::other_content)
  kOtherContent,
};
// The session as the online screens show it.
struct SessionInfo {
  bool active = false;
  bool ended = false;       // it ran, or tried to, and is over (end_reason)
  EndReason end_reason = EndReason::kNone;
  // mk9-lauta (2026-12-09): the session ended in the middle of a 1v1 fight: 1 the other player left it or went quiet
  // (the match is this side's, the quitality), -1 this player left it (lost), 0 neither
  int quitality = 0;
  int player = 0;           // 0: player 1 (the host), 1: player 2
  double rtt_ms = 0;
  int delay = 0;            // this epoch's input delay, frames
  bool rollback = false;    // a fight with rollback
  bool speculating = false; // ... past its intro
  uint64_t rollbacks = 0, resimulated = 0;
  bool desynced = false;
  bool waiting = false;     // the game is waiting for the other player's inputs (for longer than a moment)
  double waiting_s = 0;     // ... this long so far
  // mk9-lauta (2026-11-11, PLAN-0.4 C5): seconds since the last word from the other player, and the ones after which
  // the session ends (mk9_net_timeout_s)
  double silent_s = 0, timeout_s = 0;
  std::string peer_release; // the other player's release ("0.2.1"; empty: not said, 0.2.0 and older say nothing)
  // mk9-lauta (2026-11-10): the connection's indicator: how much the round trip moves (the last pongs' standard
  // deviation), the share of pings that got no answer (the last ~12 s), and a path through a relay (TURN)
  double jitter_ms = 0;
  double loss_pct = 0;
  bool relayed = false;
  // mk9-lauta (2026-11-10): a spectator's game (feed.h): how far behind the match it plays, whether it is catching up
  // (frames run hidden and fast), and the frames whose sync hash differed from the players'
  bool watching = false;
  double behind_s = 0;
  // in a fight's epoch (the players': with rollback; a spectator's: the one it plays back), past its intro, and the
  // game's state (fight_state.h State) at the last frame
  bool in_fight = false;
  bool fight_on = false;
  int game_state = -1;
  bool catching_up = false;
  uint64_t watch_diffs = 0;
  // mk9-lauta (2026-11-11, F5): a replay (mk9_net_replay): watching a recording read from a file
  bool replay = false;
  // mk9-lauta (2026-11-21): kOtherContent: the recording's content as the rooms say it ("none": the disc's alone)
  std::string other_content;
  // mk9-lauta (2026-11-11, A3): the folder of this session's desync report (logs\desync_<date>_p<N>; empty: none)
  std::string desync_report;
  // mk9-lauta (2026-11-13): the people at this machine and at the other one (mk9_net_local_players; a spectator: the
  // host's and the guest's). mk9-lauta (2026-11-17): with more machines, peer_players is all the others' together
  int local_players = 1, peer_players = 1;
  // mk9-lauta (2026-11-17): the session's machines (2-4; the connection's numbers are the farthest one's)
  int machines = 2;
  // mk9-lauta (2026-11-17): King of the Hill (mk9_net_koth): the machines fighting (players 1 and 2), the ones in line
  // in order, the king (the last match's winner, -1: none yet) and its wins in a row; each machine's lobby id in the
  // room ("" the host's; the room's members by it)
  bool koth = false;
  int koth_seat[2] = {-1, -1};
  std::vector<int> koth_line;
  int koth_king = -1, koth_streak = 0;
  int koth_match_seat[2] = {-1, -1};  // the seats of the match decided last (its result's sides)
  uint8_t koth_afk = 0;  // mk9-lauta (2026-11-24): the machines AFK now (their last inputs say it), one bit each
  std::vector<std::string> machine_ids;
};
SessionInfo Info();
// This player leaves the session (any thread): at its next frame boundary, or while it waits for the other player,
// the game thread says goodbye to the peer and the session ends (EndReason::kLeft).
void Leave();
// The other player said goodbye through the lobby's room (room.h; any thread): the session ends the same way as with
// its goodbye over the session's own path (EndReason::kPeerLeft).
void PeerLeft();
// A capture block (sub_82A1C550's arguments; r1: the caller's stack pointer). Replaces the players' raw gamepad
// blocks while the session runs.
void OverrideBlock(uint8_t* base, uint32_t tag, uint32_t data, uint32_t size, uint32_t user, uint32_t r1);

}  // namespace mk9::netplay
