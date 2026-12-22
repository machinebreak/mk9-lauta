// MK9 online: the online's pages of the overlay's menu (ui/hub.h; F1 opens it on them): the player's name (needed to
// play online, kept in online_name.txt), the lobby (players online, the open rooms, quick match, a room to create,
// public or private, or to join by its code), the global chat, the room (who is in it, ready, its chat), the profile,
// the replays, and the player's card the menu always shows. In a room's session its page has the room's chat, the
// rival's ping and the way back to the lobby. What it draws over a fight: online_hud.h.

#pragma once

#include <string>

#include "imgui.h"

#include "ui/hub.h"

namespace mk9::online_ui {

// Once (any thread): what it does each frame goes into the overlay; with a name kept, the lobby connects.
void Install();

// mk9-lauta (2026-11-11, F3): the online name the first start's steps chose (UI thread): saved, the lobby connects
// with it, and the menu does not need to open by itself for it.
void UseName(const std::string& name);

// mk9-lauta (2026-11-17, issue #10): the game is about to close (its close confirmed; any thread): in a room or a
// session, the goodbye goes to the others (through the lobby too: it gets there while the game thread waits for the
// others' inputs) and waits a moment for it to go out. Nothing otherwise.
void LeaveBeforeClose();

// mk9-lauta (2026-11-18, issue #13): the online's pages open, as F1 would open them (any thread: the main menu's
// ONLINE (F1) chosen, mk9_localization.cpp).
void Show();

// --- for the menu (UI thread, inside its frame) ---

// In a room (searching for one is not), in its session or watching one, and with global chat unread.
bool InRoom();
bool InSession();
bool UnreadChat();
// The key that writes to the room without the menu ("" none).
std::string ChatKeyName();
void DrawPage(ui::hub::Page page);
// The lobby's light and how many are in it, at the cursor; the player's card, true when pressed; over everything,
// another player's profile.
void DrawLink(float width);
bool DrawCard(const ImVec2& size);
void DrawOver();

}  // namespace mk9::online_ui
