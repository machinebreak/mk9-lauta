// MK9 online: what the online draws over the game (Renut's overlay), out of the way: the players' plates under the life
// bars, the connection between the super meters, the messages of the room as they come, and the field to answer one
// without leaving the fight. mk9-lauta (2026-12-22): taken out of online_ui.cpp and drawn in the game's style.
//
// Everything here can be turned off in F2 > Interfaz. UI thread, inside an overlay frame.

#pragma once

#include "imgui.h"

#include "online/netplay.h"
#include "online/room.h"

namespace mk9::online_hud {

// Once a frame, from the online's dialog, whatever is open.
void Draw(const room::State& room, bool menu_open);

// The key that opens the field to write to the room ("T"; "" none).
const char* ChatKeyName();

// One player's plate as a fight shows it (F2 > Interfaz shows a sample): the picture at the outer side, then the
// flag, the name and the record on a dark strip; from x rightward (right: leftward from x), h high from y. The width.
float DrawPlate(ImDrawList* list, const std::string& name, const std::string& country, const std::string& picture,
                const std::string& record, float x, float y, float h, bool right);

}  // namespace mk9::online_hud
