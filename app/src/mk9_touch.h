// mk9-lauta (2026-12-15): the on-screen touch controls (docs/android/plan.md, 8.1).
//
// The controls are drawn over the game by the overlay (the art: app/src/touch/touch_controls.png, made by
// tools/android/make_touch_assets.py) and the fingers on them become a synthetic pad, "Touch", which the input system
// seats on player 1 with the keyboard and any real controller (their states merge). To the game it is a controller:
// menus, every mode and the online (with "Botones en el online") work as with one.
//
// Left: an 8-way stick. Right: 1-4 (front punch, back punch, front kick, back kick: X, Y, A, B), block (RT), throw
// (RB), flip stance (LT), tag (LB), X-Ray (LT + RT). Top: pause (START) and the menu (BACK + START: the options, F2).
// A finger may slide from one button to the next. They hide while an overlay window is open (F1, F2, the first
// start's steps: those take the finger as a mouse) and, in "auto", while a real controller is connected.
#pragma once

#include <cstdint>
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

// The buttons the touch controls hold now (XInput bits; 0 while they are hidden): the overlay's controller reads them
// (mk9_overlay_input.cpp), as the game does through the synthetic pad.
uint16_t Buttons();

// mk9-lauta (2026-12-16): the layout editor: each control dragged where the player wants it (kept in
// touch_layout.txt in the app's folder), until its bar's "Listo"; the game gets no touch input meanwhile.
void StartEditing();
bool Editing();

}  // namespace mk9::touch
