package ar.lauta.mk9;

import org.libsdl.app.SDLActivity;

/**
 * MK9 by Lauta: SDL's activity with the port's native libraries (docs/android/plan.md). The game itself is
 * libmain.so, started through SDL_main; this class grows the Android-only pieces (the disc image picker, the Wi-Fi
 * low-latency lock, the display mode, vibration) as the port needs them.
 */
public class MK9Activity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        // Dependencies first: the C++ runtime, SDL, the ReXGlue runtime; then the game. The SDK's RelWithDebInfo
        // builds name their libraries with an "rd" suffix (CMAKE_RELWITHDEBINFO_POSTFIX), SDL's included.
        return new String[] { "c++_shared", "SDL3rd", "rexruntimerd", "main" };
    }
}
