// MK9 online: drawing the player's attention to the game while its window is not in front (mk9-lauta, 2026-11-10):
// a rival came into the room, a quick match found one, the rival is ready or wrote.

#pragma once

namespace mk9::notify {

// The game's window, when it is not the one in front (minimized, behind another program): its taskbar button
// flashes until it is brought up and, with sound, Windows' notification sound plays. Nothing when it is in front.
void Attention(bool sound);
// mk9-lauta (2026-12-09): the game's window is the one in front, where the keyboard goes (true when it cannot be
// told).
bool InFront();
// ... and asks to be, the forceful way (Windows; a session's start: the game started again by the session can open
// in front of the others and still not get the keyboard, issue #31).
void BringToFront();

}  // namespace mk9::notify
