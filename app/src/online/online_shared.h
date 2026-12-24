// MK9 online: what the online's pages (online_ui.cpp) and what it draws over a fight (online_hud.cpp) share.

#pragma once

#include <string>
#include <utility>

#include <fmt/format.h>

#include "online/i18n.h"
#include "online/netplay.h"
#include "online/room.h"

namespace mk9::online_ui {

using i18n::T;

// A runtime format (fmt) of a translated text.
template <typename... Args>
std::string Tf(const char* es, Args&&... args) {
  return fmt::format(fmt::runtime(T(es)), std::forward<Args>(args)...);
}

// The rival's name; mk9-lauta (2026-11-17): in a room of four, everyone else's ("Ana, Beto y Caro").
std::string Other(const room::State& room);

// mk9-lauta (2026-11-17): King of the Hill. A session's machine by its member's lobby id (-1: none), the member of a
// machine, and this machine's side in the fight now (-1: it waits in line).
int MachineOf(const netplay::SessionInfo& info, const std::string& id);
const room::Member* MemberOfMachine(const room::State& room, const netplay::SessionInfo& info, int machine);
int LocalSide(const netplay::SessionInfo& info);

// mk9-lauta (2026-11-10): the connection as four bars, from its round trip, how much that moves and the pings lost:
// 4 good, 1 bad.
int Quality(const netplay::SessionInfo& info);

// mk9-lauta (2026-11-17): an online record as the plates show it: "12V 5D", and " · racha 3" from two wins in a row
// ("" with none said)
std::string RecordText(int won, int lost, int streak);

// "1:05", "12:30", "1:02:03" for seconds.
std::string Duration(double seconds);

// The way out of a session (the page's button, the end's window): the goodbye goes to the rival over the room and the
// session's own path, then the game starts again as it was (once the session ended, or after a moment).
void LeaveSession();
bool Leaving();

}  // namespace mk9::online_ui
