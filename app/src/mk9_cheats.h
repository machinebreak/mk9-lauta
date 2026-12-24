// mk9-lauta (2026-12-24, issue #23): cheats for playing offline (F2 > Juego > Trucos): endless coins, the whole Krypt
// bought, rounds with no time limit, and player 1's life and super meter always full. Each is a cvar (mk9_cheat_*) that
// the menu does not write to mk9.toml: they go off with the game. Never in an online session's game.

#pragma once

#include <cstdint>

#include <rex/ppc/context.h>

namespace mk9::cheats {

// At each frame's boundary (game thread): what is on, held.
void OnFrame(const PPCContext& ctx, uint8_t* base);

// Everything in the Krypt bought, without spending: asked by the menu (any thread), done by the game thread once the
// player's progress is loaded (the main menu), and saved as after a purchase.
void UnlockKrypt();
enum class Krypt : int { kLocked, kAsked, kUnlocked };
Krypt KryptState();

}  // namespace mk9::cheats
