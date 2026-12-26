// mk9-lauta (2026-12-15): the on-screen touch controls (docs/android/plan.md, 8.1).
//
// The controls are drawn over the game by the overlay (the art: app/src/touch/touch_controls.png, made by
// tools/android/make_touch_assets.py) and the fingers on them become a synthetic pad, "Touch", which the input system
// seats on player 1 with the keyboard and any real controller (their states merge). To the game it is a controller:
// menus, every mode and the online (with "Botones en el online") work as with one.
//
// Left: an 8-way stick. Right: 1-4 (front punch, back punch, front kick, back kick: X, Y, A, B), block (RT), throw
// (RB), flip stance (LT), tag (LB), X-Ray (LT + RT). Top: pause (START), the menu (BACK + START: the options, F2) and,
// in a session, a message to the room.
// A finger may slide from one button to the next. They hide while an overlay window is open (F1, F2, the first
// start's steps: those take the finger as a mouse) and, in "auto", while a real controller is connected.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>

union SDL_Event;

namespace rex::input {
class InputDriver;
}

namespace mk9::touch {

// The synthetic pad (the input system's setup, mk9_script_input.cpp CreateInputSystem); null where touch is off.
std::unique_ptr<rex::input::InputDriver> CreateDriver();

// Once, with the overlay's other windows (mk9_capture.cpp): the dialog that draws the controls and the overlay's
// finger handler.
void Install();

// mk9-lauta (2026-12-15): whether the touch controls are on the screen now (the Practice panels move to the left,
// out of the buttons' way).
bool Visible();

// mk9-lauta (2026-12-26): whether the player plays with them, an open window or not: the game's own pictures of the
// buttons are then the ones under the controls (mk9_button_icons.cpp).
bool Playing();

// mk9-lauta (2026-12-23): the band of the screen from `top` to `bottom` (pixels), clear of the controls: *left and
// *right, its ends, moved in as far as those that reach into it (a tablet has them over the picture's corners). As they
// came while the controls are hidden. The UI thread's.
void ClearBand(float top, float bottom, float* left, float* right);

// The buttons the touch controls hold now (XInput bits; 0 while they are hidden): the overlay's controller reads them
// (mk9_overlay_input.cpp), as the game does through the synthetic pad, which leaves out the menu's button.
uint16_t Buttons();

// mk9-lauta (2026-12-23): a frame of the game starts, just before it and the overlay read the pads
// (mk9_overlay_input.cpp): a tap counts until one of them did.
void OnFrame();

// mk9-lauta (2026-12-22): the chat's button, on the screen while a session offers it (online_hud.cpp, each frame); and
// whether it was touched since this was last asked.
void OfferChat(bool offered);
bool TakeChat();

// mk9-lauta (2026-12-16): the layout editor: each control dragged where the player wants it (kept in
// touch_layout.txt in the app's folder), until its bar's "Guardar"; the game gets no touch input meanwhile.
// `done` runs once the player saves (UI thread).
void StartEditing(std::function<void()> done = {});
bool Editing();

}  // namespace mk9::touch
