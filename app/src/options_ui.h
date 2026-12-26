// mk9-nx (2026-11-08): the game's options for the players, in Spanish (Renut's overlay, F2): a quality preset (Baja,
// Consola, Alta, Ultra) and each of Renut's graphics options; the controls (the keyboard on or off, the player it
// plays, each action's key, bound by pressing it, mk9_controls.h; the pads connected); full screen or a window (also
// F11 and Alt+Enter, any time) and the game's language; the online fights' input delay. A change applies at once (MSAA
// and the language: from the next start) and is kept in mk9.toml beside the executable: only these keys are written
// there, the rest of the file and the options given on the command line stay as they are.

#pragma once

#include <string>
#include <utility>
#include <vector>

#include "ui/hub.h"

namespace mk9::options_ui {

// Once (any thread): the window goes into the overlay.
void Install();

// mk9-lauta (2026-11-09): a quality preset's keys and values ("Muy baja", "Baja", "Consola", "Alta", "Ultra"; nullptr
// for another name), and the keys' lines written to mk9.toml (replaced or added; every other line as it was).
const std::vector<std::pair<const char*, const char*>>* PresetValues(const std::string& name);
// What it is, for the players (the Spanish text: i18n::T).
const char* PresetHelp(const std::string& name);
// mk9-lauta (2026-12-26): F2 > Gráficos: each option's key and its name (the Spanish text: i18n::T); and all of them as a
// preset has them, or by default where it says nothing ("key=value;" for each one).
std::vector<std::pair<std::string, std::string>> GraphicsKeys();
std::string GraphicsOf(const std::string& preset);
bool SaveToConfig(const std::vector<std::pair<std::string, std::string>>& values);

// mk9-lauta: the overlay windows' text size (mk9_ui_scale; inside an overlay frame, on the UI thread).
float UiScale();

// mk9-lauta (2026-11-16): the menu opens (any thread; at its next frame) on its support page (the main menu's Apoyar).
void OpenSupport();

// mk9-lauta (2026-12-22): for the menu (ui/hub.h; UI thread, inside its frame): the options' page, about and support;
// and whether a key is being chosen for an action (the menu's own keys wait), and that let go of.
void DrawPage(ui::hub::Page page);
bool Capturing();
void StopCapture();

}  // namespace mk9::options_ui
