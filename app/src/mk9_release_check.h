// mk9-lauta (2026-12-23): Mortal Kombat 9's release check, as an option of each player (F2 > Controles).
//
// A special move comes out when its button is pressed after the directions, and in this game also when a button held
// since before them is let go ("release check"; nothing in the game's own options turns it off). Some players count on
// it; others get moves they did not ask for by it. Off, a move takes a press only.
//
// In an online fight both machines run both players' moves, so each has to know the other's choice: it travels in the
// pad itself, in a bit no controller button uses, frame by frame with the rest of the input. The recordings (replays,
// spectators) and a rollback's frames run again have it too. Only between games that know the bit (the HELLO says so):
// against an older one the release check stays on, as that game plays it.

#pragma once

#include <cstdint>

namespace mk9::release_check {

// The player's choice (mk9_release_check).
bool On();
// The choice into a pad (X_INPUT_GAMEPAD as the guest stores it, big-endian) that both machines will play.
void Mark(uint8_t* gamepad);

}  // namespace mk9::release_check
