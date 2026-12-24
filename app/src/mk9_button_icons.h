// mk9-nx (2026-10-26): Switch button icons in place of the Xbox ones MK9 draws (mk9_button_icons). After usf4-nx's
// usf4_button_icons (itself after the Mortal Kombat: Shaolin Monks port's port/vk/button_icons.cpp). MK9's menus take
// their prompts from four BC3 atlases (Scaleform images: three 128x128 with a grid of ~33.5-pixel cells, and the
// input display's and move list's 256x256 with 32-pixel icons 36 apart: the face buttons, shoulders, triggers, START
// and BACK, with the game's own arrows, sticks and symbols). Renut redraws the Xbox cells
// at upload (render/textures.cpp), before the copy to the GPU: the atlas is decoded, the cells are drawn over and the
// blocks they touch are encoded again. With input_xbox_layout (the default) buttons are mapped by position, so each
// icon becomes the Switch button in that place: Xbox A (bottom) is the Switch's B, B (right) its A, X (left) its Y,
// Y (top) its X; LB/RB are L/R, LT/RT are ZL/ZR, START is + and BACK is -.
#pragma once

#include <cstdint>

namespace mk9::button_icons {

// Whether a texture's first level of this size can be one of the atlases (BC3, 128x128 or 256x256): only those are
// hashed.
bool Candidate(uint32_t width, uint32_t height);

// The atlas's first level as uploaded (BC3 blocks, 'row_pitch' bytes a row of blocks): whether it is one of the Xbox
// atlases; if so it is redrawn in place with the buttons mk9_button_icons says (none with "xbox"). Render thread.
bool Paint(uint8_t *data, uint32_t width, uint32_t height, uint32_t row_pitch);

// mk9-lauta (2026-12-24, issue #21): whose buttons they show. The usual (mk9_button_icons), or the keys of the player
// that opened the pause menu, when that player is on the keyboard (mk9_controls.cpp FollowPause; any thread).
enum class Source { kUsual, kKeyboard, kSecondKeyboard };
void SetSource(Source source);

// Another number once what the pictures show is another (the player, the kind of controller, a key): an atlas painted
// before that is uploaded again. Render thread.
uint32_t Generation();

// FNV-1a 64 of the level's bytes without row padding (the atlases' table key; for diagnostics).
uint64_t Hash(const uint8_t *data, uint32_t width, uint32_t height, uint32_t row_pitch);

}  // namespace mk9::button_icons
