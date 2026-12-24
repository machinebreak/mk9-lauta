// MK9 online: the lobby (docs/online/lobby.md): the players' names, the open rooms, the global chat, quick match, and
// the relay the two players of a room talk through until their own path is up (the ICE handshake, the room's chat).
//
// The server is the one the web games share (the VPS, wss://107-172-143-35.sslip.io/lobby?game=mk9pc; its source is
// ps2-web-recomp's scripts/lobby_server.py, which runs locally for tests too): JSON messages over a WebSocket, a lobby
// for each game. Here over WinHTTP's WebSocket (TLS for wss), one thread receiving and one sending; it reconnects by
// itself and says hello again with the name, and the room it hosts or is a guest of (lobby.cpp, "the link").
//
//   mk9_lobby_url=<ws(s)://host[:port]/lobby?game=mk9pc>   the lobby ("off": none; tests never use the real one)

#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace mk9::lobby {

struct Room {
  std::string code;       // 4-8 letters and digits
  std::string title, host, country;
  bool playing = false;   // else waiting for a guest
  int64_t since = 0;      // ms since 1970
};

struct ChatLine {
  int64_t id = 0;         // 0: a line of the lobby's own (a ban, a notice)
  std::string name, country, text;
  int64_t at = 0;         // ms since 1970
  bool staff = false;
};

enum class Link { kOff, kConnecting, kOnline, kRetrying };

struct State {
  Link link = Link::kOff;   // (kOnline still for the first seconds of a link that fell: it comes back by itself)
  bool up = false;          // the connection is there right now, and was heard from a moment ago
  std::string name;         // the name the lobby gave
  bool named = false;       // the lobby took the name asked for
  std::string name_error;   // why not: "empty", "reserved", "token"
  int online = 0;           // players in this game's lobby
  std::vector<Room> rooms;  // the open ones, oldest first
  std::deque<ChatLine> chat;
  std::string notice;       // the staff's notice for every page
  std::string error;        // the last refusal: "slow", "links", "muted", "banned"
  // mk9-lauta (2026-11-11): why the link is down ("" while up): "dns", "connect", "timeout", "tls", "http", "other";
  // the WinHTTP error and the HTTP status it came with
  std::string link_error;
  uint32_t link_code = 0, link_status = 0;
  uint64_t version = 0;     // bumped on every change
};

// What the room's flow waits for: a message the other player relayed, the answer to a quick search.
struct Event {
  enum class Kind { kSig, kMatch } kind = Kind::kSig;
  std::string room;         // kSig: the room it came through; kMatch: the room found ("" for none)
  nlohmann::json data;      // kSig: what the other player sent
};

// mk9_lobby_url is set.
bool Configured();
// Connects as name (any thread; again: a new name).
void Start(const std::string& name);
void Stop();
State Snapshot();

void SetName(const std::string& name);
// mk9-lauta (2026-11-10): this player's country (two letters, flags.h): the lobby shows it next to the name in the
// global chat and the rooms list. Said with the name at every connection, and at once when it changes.
void SetCountry(const std::string& country);
void Chat(const std::string& text);
// Hosts the room code (open: in the list; playing: no longer waiting for a guest). mk9-lauta (2026-12-23): kept, as the
// room joined: a link that comes back says it again, and so does a list that lost it.
void Host(const std::string& room, const std::string& title, bool open, bool playing);
void Unhost();
// Joins the room code as the guest id (the host's relayed messages come to it); "" leaves it. mk9-lauta (2026-11-11):
// a link that comes back joins it again; in no room, the game is the guest of its own profile room (profiles.h).
void Join(const std::string& room, const std::string& id);
void Quick();
// mk9-lauta (2026-12-23): the connections made so far (any thread): a new one, and what was said last may be lost.
uint32_t Links();
// The connection keeps falling: only what a room cannot do without goes through it (no pictures).
bool Fragile();
// Relays data to the room's host, or to its guest id.
void SigToHost(const std::string& room, const nlohmann::json& data);
void SigToGuest(const std::string& room, const std::string& id, const nlohmann::json& data);
bool PollEvent(Event* event);
// The relayed messages of the ICE handshake (their data has "ice"), apart: ice_link.cpp takes them.
bool PollIce(Event* event);
// mk9-lauta (2026-11-11): the profiles' (their data has "pf"), apart: profiles.cpp takes them.
bool PollProfile(Event* event);

// The ICE servers for a room's path (GET /ice on the lobby's host: STUN, and TURN with credentials of hours), as the
// WebRTC API takes them: [{urls: [...], username, credential}]. Blocks (by the lobby's address too when the DNS does
// not know its name; the last answer kept when none comes); empty on failure.
nlohmann::json IceServers();
// This game reaches the lobby at its address (its DNS does not know the lobby's name): a game started from here
// (a session's, a spectator's, the way back) gets --mk9_lobby_by_address and goes there from the start.
bool ByAddress();

}  // namespace mk9::lobby
