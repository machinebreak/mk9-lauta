// mk9-lauta (2026-12-22): what the player is told out of a fight, at the right of the screen under their card
// (mk_style.h BeginNotice): a newer release with its download and its restart (mk9_updater.h), a graphics API swapped
// at this start (mk9_renderer_start.h), and on a phone a game that closed by itself the last time (mk9_last_exit.h).
// Only before the game's menu and in it: never over a fight, a movie or
// the menu of F1 / F2, whose "Acerca de" page has the update too. And, under a loading picture, the line that says a
// fight's start is preparing its graphics.

#pragma once

namespace mk9::ui::notices {

// Once: they go into the overlay, over the game's menu's corner (mk9_brand.h: drawn before them, it says where they
// begin).
void Install();

}  // namespace mk9::ui::notices
