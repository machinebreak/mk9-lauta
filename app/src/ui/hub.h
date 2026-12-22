// mk9-lauta (2026-12-22): the menu the overlay opens over the game: F1 (Back + Y, and ONLINE (F1) in the game's own
// menu) on the online pages, F2 (Back + Start) on the options, all in one place and in the game's style (mk_style.h):
// the pages at the left as the game's main menu has them, the player's card always at the top right, the page in the
// middle and the buttons' prompts below. On a phone or in a small window the pages go in a row above.
//
// The pages are drawn by their modules (online_ui, options_ui), inside a child window of the size of the content.

#pragma once

#include "imgui.h"

namespace mk9::ui::hub {

enum class Page { kPlay, kRoom, kChat, kProfile, kReplays, kOptions, kAbout, kSupport, kCount };

// Once: the menu goes into the overlay.
void Install();

// Any thread: opens it on a page (the next frame), or closes it.
void Open(Page page);
void Close();
bool IsOpen();
Page Current();

// Inside a page: the layout is the narrow one (a phone, a small window).
bool Narrow();

// What a page says next to its title, this frame ("3 abiertas"); set while it draws, shown the next frame.
void Note(const char* text);

}  // namespace mk9::ui::hub
