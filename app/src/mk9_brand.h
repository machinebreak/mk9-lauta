// mk9-lauta (2026-11-11): the release's own look: the "MK9 BY LAUTA" logo and Lauta's social networks, for the screens
// (the first start's welcome, the menu's Apoyar) and the game's main menu.
//
// The pictures are inside the executable (app/src/brand, made by tools/brand/make_brand_assets.py): the logo at 1024,
// 640, 400 and 240 px wide and the networks' icons (Simple Icons, CC0) at 128, 64 and 32 px, each drawn from the size
// nearest to what it is drawn at (the overlay's textures have no mipmaps). They are textures of the overlay's ImGui,
// decoded the first time they are drawn.
//
// On the game's main menu (Install), never in an online session's game nor with an overlay window open: mk9-lauta
// (2026-12-22) the player's card at the top right with how many are online and the ways into the menu (mk9_menu_card),
// and at the bottom right, small, the logo, the networks' icons and "Apoyar" (mk9_brand_menu): F2 > Interfaz.

#pragma once

#include <cstddef>
#include <string_view>

#include "imgui.h"

namespace mk9::brand {

// mk9-lauta (2026-11-16): after the networks, "Apóyame"'s: Mercado Pago (from Argentina: an alias, copied when its
// button is pressed; Cafecito's place until 2026-11-17), Ko-fi (the rest of Latin America and the world), Patreon (every
// month) and the heart of the button that opens the menu's Apoyar (no page of its own).
enum class Social { kDiscord, kWhatsApp, kInstagram, kKick, kYouTube, kX, kMercadoPago, kKofi, kPatreon, kHeart };
constexpr int kSocialCount = 10;

struct Link {
  Social id;
  const char* name;   // "Discord"
  const char* label;  // the button's words, in Spanish (i18n::T has the others): "Unirme al Discord"
  const char* url;    // "" for the heart (its button opens the menu's Apoyar) and Mercado Pago (its button copies `copy`)
  ImU32 color;        // the network's
  const char* copy = nullptr;  // what pressing the button copies to the clipboard instead of opening a page (the alias)
};
const Link& LinkOf(Social social);

// The release's project page and its latest release (the updater's repository).
inline constexpr const char* kProjectUrl = "https://github.com/machinebreak/mk9-lauta";
inline constexpr const char* kDownloadUrl = "https://github.com/machinebreak/mk9-lauta/releases/latest";

// The logo's height for a width (its pictures' proportion).
float LogoHeight(float width);
// The logo at the cursor, `width` px wide, centered in the content region when center (an ImGui item).
void Logo(float width, bool center = true);
// mk9-lauta (2026-12-23): the ImGui context the pictures are in is about to end (the small window's before the game):
// they are read again in the next one that shows them.
void Forget();
// The logo at a position of a draw list.
void LogoAt(ImDrawList* list, const ImVec2& pos, float width, ImU32 tint = IM_COL32_WHITE);
// A network's icon, `size` px square, in `color` (the icons are white: the color tints them).
void IconAt(ImDrawList* list, Social social, const ImVec2& pos, float size, ImU32 color);

// A button as the menus have them: dark, a thin gold border, the network's icon in its color and the label in the
// game's lettering (solid: the network's color behind, the icon white: Discord's); under the mouse the border lights in
// the network's color. Pressed: the link opens in the browser. label: nullptr for the network's own words (translated),
// "" for the icon alone. True when pressed.
bool SocialButton(Social social, const ImVec2& size, bool solid = false, const char* label = nullptr);
// The networks as a block of buttons `width` px wide: Discord's across, the others `columns` a row.
void SocialButtons(float width, int columns, float height);

// mk9-lauta (2026-11-16): the menu's "Apoyar" page: what a donation keeps going (the online's server, the updates), the
// way to give (Ko-fi) and, for whoever cannot, the networks to follow. `width` px wide, in the current window.
void SupportPanel(float width);

// Once (mk9_capture.cpp, with the other overlay windows): the main menu's corner.
void Install();

// mk9-lauta (2026-12-22): the game's main menu asks for one of its texts (its section MainMenu; the game thread, the
// scripts' Localize in mk9_select_preview.cpp). The item in focus asks for its description ("KryptDesc"): that says which
// page is up. Extras and Options have the game's prompts at the bottom right, where the networks are: they step aside.
void OnMenuText(std::string_view key);

}  // namespace mk9::brand
