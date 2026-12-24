// mk9-lauta (2026-12-22): the game's own look for the overlay (F1, F2, the notices): its menu lettering, frames,
// ornaments, buttons and portraits, read from the player's own game files at the start and never shipped with the
// program.
//
// The game's menus are Scaleform movies whose pictures and letters sit in their packages as textures: the ladder's
// opponents and their gold frame (ui_ps_ladder), the main menu's selector (ui_s_mainmenu), the menus' font as an atlas
// in white (ui_i_tower_hud: "Birch Std MKSmallMenu_Bold", 1024x512, the glyphs' places in the movie's own table), the
// original online's badges (ui_o_lan_chatroom), the buttons (ui_c_buttonLib) and Practice's recorder (ui_i_recorder).
// A thread reads them (Start); until it is done, or where a piece is missing, everything here says so and the callers
// draw plain shapes and Barlow instead.
//
// Everything but Start is for the UI thread, inside an overlay frame.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include "imgui.h"

namespace mk9::ui {

enum class Art {
  // ui_ps_ladder
  kFrame,        // the opponents' frame: gold, keys at the corners, black to red inside (its half sun cut off)
  kTopEdge,      // a line with a key ornament at each end
  kSun,          // a line with a half sun under its middle
  kKey,          // a corner's key
  kGlow,         // a red glow, round
  kSeal,         // the dragon's seal, worn stone
  kCrest,        // the ladder's crest: the burning dragon between two dragons
  kDragon,       // a dragon's tail, red, along a left edge
  kFlare,        // an orange flare, across
  // ui_s_mainmenu
  kDiamond,      // the menu's selector
  kChevron,      // over and under it
  kArrow,        // the arrow at the sides of "1 PLAYER" (pointing left)
  kCrescent,     // the light crescent beside it (its left one)
  kStreak,       // the selected item's light, fading to the right
  kBlood,        // a splash of blood
  kBloodDrops,   // small drops
  // ui_i_tower_hud
  kKeyLine,      // a line that grows out of nothing and ends in a key ornament at its right
  kBanner,       // the red banner with the dragon
  kLight,        // a white light, across
  // ui_o_lan_chatroom
  kBadgeReady,   // green, blank
  kBadgeBusy,    // red, blank
  kBadgeVs,      // "Vs."
  kBadgeTag,     // "T"
  kBadgeCrown,   // a crown, red
  kBadgeKing,    // a crown, green
  kCheck,        // a gold tick
  // ui_o_connecting
  kRing,         // the ring around the medal
  kMedal,        // the dragon medal
  kComet,        // the comet that goes round it
  // ui_c_buttonLib
  kPadA, kPadB, kPadX, kPadY, kPadLB, kPadRB, kPadLT, kPadRT, kPadStart, kPadBack, kPadLS, kPadUp, kPadDown,
  kPadLeft, kPadRight,
  // ui_i_recorder
  kRecordFrame,  // an angled bar's frame
  kRecordDot,    // the red dot
  kPlayMark,     // the green triangle
  kCount
};

// Once: the thread that reads them (game_root: the folder with Asset in it).
void Start(const std::filesystem::path& game_root);
// The thread is done (whatever it found).
bool Loaded();

struct Sprite {
  ImTextureRef texture;
  ImVec2 uv0{0, 0}, uv1{1, 1};
  ImVec2 size;  // in the art's own pixels
  explicit operator bool() const { return size.x > 0; }
};
// The piece, at the level nearest to `width` pixels across (the overlay's textures have no mipmaps).
Sprite Get(Art art, float width = 1e9f);
bool Draw(ImDrawList* list, Art art, const ImVec2& a, const ImVec2& b, ImU32 tint = IM_COL32_WHITE);
// Turned (radians, clockwise) around its middle.
bool DrawTurned(ImDrawList* list, Art art, const ImVec2& center, const ImVec2& size, float angle,
                ImU32 tint = IM_COL32_WHITE);

// A fighter's ladder portrait by the name the game gives them ("Scorpion", "Kung Lao", "Cyberzero"): the bust cut to
// what is drawn, or their face alone in a square. Nothing for a name it does not know.
bool HasPortrait(std::string_view fighter);
bool DrawBust(ImDrawList* list, std::string_view fighter, const ImVec2& bottom_center, float height, bool mirrored,
              ImU32 tint = IM_COL32_WHITE);
bool DrawFace(ImDrawList* list, std::string_view fighter, const ImVec2& a, float size, ImU32 tint = IM_COL32_WHITE);
// The bust in a box's bottom corner, cut to the box. Where the art itself ends (a shoulder) on the outer side, that is
// at the box's own; on the inner one it fades.
struct Stand {
  bool right = true;    // the right corner, looking left (else the left one, looking right)
  float height = 0;     // the bust's (0: a little more than the box's)
  float sink = 0;       // how far its bottom goes under the box's
  bool rise = false;    // over the box's top, when the art has the whole head
  ImU32 tint = IM_COL32_WHITE;
};
bool StandBust(ImDrawList* list, std::string_view fighter, const ImVec2& a, const ImVec2& b, const Stand& how = {});
// A stage's round picture (the ladder's): "pit", "kahnscoliseum", "courtyard", "temple", "hell"...
bool DrawStage(ImDrawList* list, std::string_view stage, const ImVec2& a, const ImVec2& b, ImU32 tint = IM_COL32_WHITE);

// --- the lettering --------------------------------------------------------------------------------------------------

// How the game draws a word: a vertical gradient inside an outline, and a shadow. The outline's width is in the
// atlas's pixels (the capitals are 64 high): 2 reads as the menus' thin gold line, 4 as the titles' thick red one.
struct Ink {
  ImU32 top, bottom;
  ImU32 outline = 0;
  float width = 2.0f;
  ImU32 shadow = IM_COL32(0, 0, 0, 170);
  float drop = 0.06f;      // the shadow's offset, of the capitals' height
  float tracking = 0.02f;  // extra space between letters, of the capitals' height
};

// The game's font is there and has every letter of the text (else the overlay's title font draws it).
bool CanLetter(std::string_view text);
// A line's width for capitals `cap` pixels high.
float LetterWidth(std::string_view text, float cap, const Ink& ink);
// Drawn with its capitals' top at pos.y. Returns the width.
float Letter(ImDrawList* list, const ImVec2& pos, std::string_view text, float cap, const Ink& ink);

}  // namespace mk9::ui
