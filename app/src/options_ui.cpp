// mk9-nx (2026-11-08): the game's options for the players (options_ui.h).

#include "options_ui.h"
#include "mk9_start_guard.h"
#include "mk9_touch.h"

#include "mk9_platform.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#if defined(_WIN32)
#include <windows.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <string_view>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"

#include <SDL3/SDL_video.h>
#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ui/keybinds.h>

#include "mk9_brand.h"
#include "mk9_cheats.h"
#include "mk9_controls.h"
#include "mk9_overlay_input.h"
#include "mk9_plugins.h"
#include "mk9_updater.h"
#include "mk9_vita_costumes.h"
#include "online/i18n.h"
#include "online/avatars.h"
#include "online/flags.h"
#include "online/netplay.h"
#include "online/online_buttons.h"
#include "online/online_hud.h"
#include "online/online_shared.h"
#include "online/session.h"
#include "online/stats.h"
#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/overlay/overlay_ui.h"
#include "ui/hub.h"
#include "ui/mk_art.h"
#include "ui/mk_style.h"

#if defined(MK9_BUILTIN_CONFIG)
#include "mk9_builtin_config.h"  // the PC build's defaults (app/mk9_pc_defaults.toml): the keyboard's keys
#endif

REXCVAR_DEFINE_BOOL(mk9_options_show, false, "MK9", "The options window (F2) opens at start");
REXCVAR_DEFINE_BOOL(mk9_show_fps, false, "MK9", "The frames a second, top left (the options window, F2)");
REXCVAR_DEFINE_STRING(mk9_ui_scale, "auto", "MK9",
                      "The size of the overlay's windows (F1, F2): auto (by the window's height, 1080 lines = 100 %) or "
                      "a factor (1, 1.25, 1.5, 2)");
extern std::atomic<uint32_t> g_mk9_fps_game, g_mk9_fps_shown;  // mk9_frame_counter.cpp
REXCVAR_DEFINE_STRING(mk9_options_tab, "", "MK9",
                      "The options' tab shown first (Gráficos, Sistema, Controles, Juego, Interfaz, Online), or Acerca de or "
                      "Apóyame; empty = the first");
REXCVAR_DEFINE_STRING(mk9_options_test_preset, "", "MK9",
                      "Tests: this quality preset (Baja, Consola, Alta, Ultra) is chosen at start, as with its button");
REXCVAR_DEFINE_DOUBLE(mk9_options_test_cycle_s, 0.0, "MK9",
                      "Tests: every this many seconds the next choice of the next option of F2 (Gráficos, then Pantalla "
                      "e idioma, then the presets) is taken, as a player's click would, round after round (0: off)");

namespace mk9::options_ui {
namespace {

// mk9-lauta (2026-11-17): F2 in the player's language (i18n.h: the texts here are the Spanish keys)
using i18n::T;

// A runtime format (fmt) of a translated text.
template <typename... Args>
std::string Tf(const char* es, Args&&... args) {
  return fmt::format(fmt::runtime(T(es)), std::forward<Args>(args)...);
}

// A translated label with its Spanish id (ImGui keeps an item's state by its id: a language change keeps it).
std::string Tid(const char* es) { return std::string(T(es)) + "###" + es; }

struct Choice {
  const char* value;
  const char* label;
};

struct Option {
  const char* key;    // the cvar
  const char* label;
  std::vector<Choice> choices;
  const char* help;
  bool restart = false;  // the game reads it only when it starts
  bool toggle = false;   // on or off ("true" / "false"): a switch
};

#if defined(__ANDROID__)
// mk9-lauta (2026-12-25): the ways to use this phone's GPU (mk9_start_guard.h), F2 > Gráficos: before, an Adreno's
// driver alone (mk9_gpu_driver)
const Option& GraphicsWayOption() {
  static const std::vector<std::pair<std::string, std::string>> ways = mk9::start_guard::Ways();
  static const Option option = [] {
    Option o{"mk9_graphics_config",
             "Forma de dibujar",
             {},
             "Automática usa la primera que ande bien en este celular: si el juego se cierra solo, la próxima vez prueba "
             "otra. El modo cuidadoso le pide menos al driver y es un poco más lento: probalo si ves la imagen rota o con "
             "parpadeos. Turnip es un driver libre para los Snapdragon que trae el juego.",
             true};
    for (const auto& [value, name] : ways) o.choices.push_back({value.c_str(), name.c_str()});
    return o;
  }();
  return option;
}
#endif

const std::vector<Option>& GraphicsOptions() {
  static const std::vector<Option> options = {
#if defined(__ANDROID__)
      {"renut_resolution", "Resolución interna",
       {{"360p", "360p (la más liviana)"}, {"480p", "480p"}, {"540p", "540p"}, {"720p", "720p (la de la consola)"},
        {"1080p", "1080p"}, {"1440p", "1440p"}},
       "La resolución más alta a la que se dibuja el juego. Con la resolución dinámica baja sola cuando hace falta."},
#else
      {"renut_resolution", "Resolución interna",
       {{"480p", "480p (la más liviana)"}, {"720p", "720p (la de la consola)"}, {"1080p", "1080p"}, {"1440p", "1440p"},
        {"4K", "4K"}},
       "La resolución a la que se dibuja el juego. Bajarla es lo que más ayuda si no llega a 60."},
#endif
      {"renut_shadow_resolution", "Sombras",
       {{"Resolution", "Según la resolución"}, {"1x", "Consola (1x)"}, {"2x", "Nítidas (2x)"}, {"3x", "Muy nítidas (3x)"},
        {"4x", "Máximas (4x)"}},
       "La resolución de las sombras. \"Consola\" es la más liviana."},
      {"renut_ambient_occlusion", "Oclusión ambiental",
       {{"Half", "Media resolución (consola)"}, {"Full", "Resolución completa"}},
       "Las sombras de contacto entre objetos."},
      {"renut_anisotropic_filtering", "Filtrado de texturas",
       {{"Game", "El del juego"}, {"2x", "2x"}, {"4x", "4x"}, {"8x", "8x"}, {"16x", "16x"}},
       "Texturas más nítidas vistas de costado (el piso). Cuesta poco."},
      {"renut_post_process_precision", "Brillos y desenfoque",
       {{"Game", "Como en la consola"}, {"High", "Más precisos"}},
       "La precisión del brillo (bloom), la profundidad de campo y la oclusión ambiental."},
      {"mk9_draw_mode", "Cuadros dibujados",
       {{"all", "Todos (60 por segundo)"}, {"auto", "Automático (la mitad si no llega)"},
        {"half", "Uno de cada dos (30 por segundo)"}},
       "Con poca placa de video: el juego sigue a su velocidad (la pelea a 60 cuadros por segundo) y se dibuja uno de "
       "cada dos, la mitad de trabajo para la placa. \"Automático\" lo hace sólo mientras no llega a 60."},
      {"renut_vsync", "Sincronización vertical",
       {{"true", "Activada (sin cortes de imagen)"}, {"false", "Desactivada"}},
       "Activada, la imagen no se corta. Desactivada puede bajar un poco la latencia en monitores de más de 60 Hz.", false, true},
#if defined(__ANDROID__)
      {"mk9_dynamic_resolution", "Resolución dinámica",
       {{"false", "Apagada"}, {"true", "Activada"}},
       "Para que la pelea vaya siempre a 60: si el celular no llega a dibujarla, baja la resolución (hasta 360p) y la "
       "vuelve a subir cuando puede; nunca pasa de la que elegiste arriba.", false, true},
#else
      {"mk9_dynamic_resolution", "Resolución dinámica",
       {{"false", "Apagada"}, {"true", "Activada"}},
       "Si el juego no llega a 60 (un X-Ray, muchos efectos), baja la resolución interna un escalón (1080p, 720p, "
       "480p) y la vuelve a subir cuando sobra tiempo; nunca pasa de la que elegiste arriba.", false, true},
#endif
      {"banjo_renut_memory_policy", "Ahorro de memoria",
       {{"false", "Apagado"}, {"true", "Activado (con 4-6 GB de RAM)"}},
       "Suelta las texturas que no se usan y guarda menos copias: menos memoria a cambio de volver a armarlas cuando "
       "hacen falta. Se activa solo con 6 GB o menos.", false, true},
#if !defined(__ANDROID__)
      // mk9-lauta (2026-12-26, issue #50): not on a phone. Its GPU would keep every sample of each pass in the phone's
      // memory, several times a frame: the resolution, which does more for the edges, would go down to pay for it
      {"sa2_renut_msaa", "Antialiasing (MSAA)",
       {{"0", "Apagado (el del juego)"}, {"2", "2x"}, {"4", "4x"}, {"8", "8x"}},
       "Bordes más suaves; cada paso cuesta más placa de video.", true},
#endif
  };
  return options;
}

// mk9-lauta (2026-11-11, PLAN-0.4 E1): the graphics card, when the PC has more than one (a notebook's integrated and
// dedicated ones): the names the API listed when the device was made (null until there are two).
const Option* GpuOption() {
  static std::vector<std::string> names;
  static Option option{"renut_gpu_adapter", "Placa de video", {},
                       "Automática usa la que tiene más memoria (en una notebook, la dedicada). Se aplica al volver a "
                       "abrir el juego.",
                       true};
  static bool built = false;
  if (!built) {
    std::vector<std::string> listed = renut::gpu::AdapterNames();
    if (listed.size() < 2) return nullptr;
    names = std::move(listed);  // not touched again: the choices point into it
    option.choices.push_back({"", "Automática"});
    for (const std::string& name : names) option.choices.push_back({name.c_str(), name.c_str()});
    built = true;
  }
  return &option;
}

const std::vector<Option>& DisplayOptions() {
  static const std::vector<Option> options = {
#if !defined(__ANDROID__)  // (a phone: always the whole screen)
      {"fullscreen", "Pantalla",
       {{"true", "Pantalla completa"}, {"false", "Ventana"}},
       "F11 o Alt+Enter cambian entre pantalla completa y ventana en cualquier momento."},
#endif
#if defined(_WIN32)  // mk9-lauta (2026-11-13): Linux has Vulkan only
      {"renut_gpu_backend", "API gráfica",
       {{"d3d12", "DirectX 12"}, {"vulkan", "Vulkan"}, {"d3d11", "DirectX 11 (placas o drivers viejos)"}},
       "Si el juego anda mal o se ve raro con una, probá otra (algunas placas y drivers van mejor con Vulkan). DirectX "
       "11 es para placas o drivers viejos donde las otras no arrancan o se cierran. Se aplica al volver a abrir el "
       "juego.",
       true},
#endif
      {"mk9_ui_scale", "Tamaño de los menús",
       {{"auto", "Automático (según la pantalla)"}, {"1", "100 %"}, {"1.25", "125 %"}, {"1.5", "150 %"},
        {"2", "200 %"}},
#if defined(_WIN32)
       "El tamaño del texto de estas ventanas. Automático lo agranda en pantallas de más de 1080 líneas (1440p, 4K) y "
       "sigue la escala de Windows (125 %, 150 %)."},
#elif defined(__ANDROID__)
       "El tamaño del texto de estos menús. Automático: según el tamaño y la forma de la pantalla."},
#else
       "El tamaño del texto de estas ventanas. Automático lo agranda en pantallas de más de 1080 líneas (1440p, 4K) y "
       "sigue la escala del escritorio (125 %, 150 %)."},
#endif
      {"user_language", "Idioma del juego",
       {{"5", "Español"}, {"1", "English"}, {"9", "Português"}, {"4", "Français"}, {"3", "Deutsch"},
        {"6", "Italiano"}},
       "Los textos del juego y de estas ventanas (estas cambian al momento; el juego, al volver a abrirlo). Si no "
       "elegís uno, es el del sistema. En español el Modo Historia está doblado.",
       true},
      // mk9-lauta (2026-11-22): the game's 5.1 folded to stereo whatever the device says (the SDK's audio_output): a
      // player heard no announcer and no intros, and low voices in the fights
      {"audio_output", "Sonido",
       {{"auto", "Automático (según la placa de sonido)"}, {"stereo", "Estéreo (parlantes o auriculares)"}},
       "Si no se escuchan el locutor ni las presentaciones de los personajes, o las voces suenan bajas, elegí "
       "Estéreo: el sistema dice tener parlantes 5.1 o 7.1 y el juego manda las voces al parlante del centro. Se aplica al "
       "volver a abrir el juego.",
       true},
  };
  return options;
}

// mk9-lauta (2026-12-22): the cutscenes and the start (F2 > Juego)
const std::vector<Option>& GameOptions() {
  static const std::vector<Option> options = {
      // mk9-lauta (2026-11-17, issue #10): the boot logos (mk9_capture.cpp SkipLogosBlock)
      {"mk9_skip_logos", "Logos al iniciar",
       {{"false", "Mostrar"}, {"true", "Saltear"}},
       "Los videos de WB y NetherRealm del arranque (16 s). Al volver de una sesión online se saltean siempre. Se "
       "aplica al volver a abrir el juego.",
       true},
      // mk9-lauta (2026-11-17, issue #11): the cutscenes' pictures from the PC version's .bik (mk9_movie.cpp)
      {"mk9_movie_hq", "Videos de las cinemáticas",
       {{"true", "Los .bik si están (HD)"}, {"false", "Los del juego"}},
       "Si copiaste en la carpeta Movies del juego los .bik de la versión de PC (por ejemplo el mod de videos HQ "
       "sacados de PS3), las cinemáticas se ven con esos; el sonido sigue siendo el del juego."},
      // mk9-lauta (2026-11-17, issue #12): the cutscenes skipped (mk9_movie.cpp)
      {"mk9_skip_cutscenes", "Cinemáticas",
       {{"true", "Se saltean con START o A"}, {"false", "Como el original"}},
       "Las del Modo Historia: START o A las saltean, también la primera vez (el original no deja)."},
  };
  return options;
}

// mk9-lauta: the game's button prompts (F2 > Controles).
const Option kButtonIconsOption = {
    "mk9_button_icons", "Íconos de los botones",
    {{"auto", "Automático (según el mando)"}, {"xbox", "Xbox"}, {"playstation", "PlayStation"}, {"switch", "Switch"},
     {"keyboard", "Teclado"}},
#if defined(__ANDROID__)
    "Los botones que muestra el juego en sus menús y en la lista de movimientos. Automático: los del mando con el que "
    "jugás o, sin mando, los de la pantalla (A, B, X, Y).",
#else
    "Los botones que muestra el juego en sus menús y en la lista de movimientos. Automático: los del primer mando "
    "conectado al abrir el juego, o las teclas si no hay ninguno. Se aplica al volver a abrir el juego.",
#endif
    true};

// mk9-lauta (2026-11-23): player 1's fighter while the opponent is recorded in Practice (mk9_practice_record.cpp)
const Option kRecordGuardOption = {
    "mk9_practice_record_guard", "Tu luchador mientras grabás al rival",
    {{"none", "Quieto"}, {"stand", "Se cubre de pie"}, {"crouch", "Se cubre agachado"}},
    "Las presiones del rival siguen distinto si te pegan o si las cubrís: grabalas contra lo que quieras practicar. "
    "En Práctica también cambia con F8."};

// mk9-lauta (2026-11-23): where Practice's reset (BACK) leaves the fighters (mk9_practice_record.cpp)
const Option kPracticeResetOption = {
    "mk9_practice_reset", "Reiniciar la posición en Práctica (BACK)",
    {{"middle", "Al medio (como el juego)"}, {"left", "Esquina izquierda (vos contra la pared)"},
     {"right", "Esquina derecha (el rival contra la pared)"}},
    "Dónde quedan los dos al apretar BACK en Práctica. BACK + izquierda o derecha elige esa esquina para ese "
    "reinicio, sin cambiar esta opción."};

// mk9-lauta (2026-12-22): what is drawn over the game (F2 > Interfaz): over an online fight, then the messages and the
// notices.
const std::vector<Option>& FightOptions() {
  static const std::vector<Option> options = {
      {"mk9_online_badge", "Conexión con el rival",
       {{"full", "Completa (rival, señal y ping)"}, {"bars", "Sólo la señal"}, {"off", "Oculta"}},
       "Una línea abajo, entre las dos barras de súper; en los menús de la sesión, arriba a la derecha. Los problemas "
       "(conexión inestable, esperando al rival) se avisan siempre."},
      // mk9-lauta (2026-11-11)
      {"mk9_plates_names", "Nombres", {},
       "El nombre y la bandera de cada jugador debajo de su barra de vida, y en la selección de personajes.", false, true},
      {"mk9_plates_avatars", "Fotos de perfil", {},
       "La foto de cada jugador al lado de su nombre. Se cargan antes de la pelea: no cuestan nada mientras se juega.", false,
       true},
      // mk9-lauta (2026-11-17)
      {"mk9_plates_record", "Récord y racha", {},
       "Al lado del nombre, sus victorias y derrotas online y, si viene ganando, cuántas seguidas.", false, true},
  };
  return options;
}

const std::vector<Option>& NoticeOptions() {
  static const std::vector<Option> options = {
      {"mk9_chat_fight", "Mensajes de la sala",
       {{"all", "Siempre"}, {"menus", "Sólo en los menús"}, {"off", "Nunca"}},
       "Lo que te escriben aparece unos segundos a la izquierda, arriba de la barra de súper, y se va solo."},
      {"mk9_chat_key", "Tecla para escribir",
       {{"T", "T"}, {"Y", "Y"}, {"C", "C"}, {"V", "V"}, {"B", "B"}, {"G", "G"}, {"H", "H"}, {"N", "N"}, {"M", "M"}, {"F3", "F3"},
        {"F4", "F4"}, {"", "Ninguna"}},
       "Abre un renglón para escribirle a la sala sin salir de la pelea: Enter manda y Esc cancela. Mientras escribís, las "
       "teclas no llegan al juego (los mandos siguen). Si la tecla es de tu luchador, no hace nada."},
      {"mk9_chat_phrases", "Frases rápidas con el mando", {},
       "En una sesión, BACK + la cruz manda una frase: arriba \"¡Buena pelea!\", derecha \"¿Otra?\", abajo \"Un segundo\", "
       "izquierda \"Me tengo que ir\".", false, true},
      {"mk9_notice_room", "Novedades de la sala", {}, "Quién entra, quién se va y quién está listo, con los mensajes.", false, true},
#if !defined(__ANDROID__)  // (a phone has one window, and pauses the game behind another)
      {"mk9_notice_focus", "Aviso de teclado en otra ventana", {},
       "Si jugás con teclado y otra ventana lo tiene, un renglón abajo lo dice unos segundos. Con mando no aparece.", false,
       true},
      {"mk9_online_notify", "Avisar con otra ventana adelante", {},
       "El ícono del juego titila y suena un aviso cuando entra un rival, aparece una partida rápida o te escriben.", false,
       true},
#else
      // mk9-lauta (2026-12-23): mk9_background.h
      {"mk9_online_notify", "Avisar con el juego en segundo plano", {},
       "Si salís del juego con una sala abierta, la sala sigue. Una notificación te avisa cuando entra un rival, cuando está "
       "listo o te escribe, y cuando empieza la pelea.", false, true},
#endif
  };
  return options;
}

// Practice's recorder on the screen (mk9_practice_record.cpp)
const Option kRecordPanelOption = {
    "mk9_practice_panel", "Grabación del rival",
    {{"compact", "Compacta"}, {"full", "Con las teclas"}, {"off", "Oculta"}},
    "Abajo, al medio. Compacta: sólo mientras grabás o reproducís. Con las teclas: también cuáles son. Oculta, las teclas "
    "siguen andando."};

const std::vector<Option>& OnlineOptions() {
  static const std::vector<Option> options = {
      {"mk9_net_rollback_delay", "Retraso de entrada en las peleas",
       {{"-1", "Automático (recomendado)"}, {"0", "Ninguno"}, {"1", "1 cuadro"}, {"2", "2 cuadros"},
        {"3", "3 cuadros"}, {"4", "4 cuadros"}, {"5", "5 cuadros"}, {"6", "6 cuadros"}, {"7", "7 cuadros"}},
       "Cuadros que espera cada golpe tuyo antes de verse. Con menos retraso tus golpes salen antes pero el rollback "
       "corrige más (los personajes \"saltan\"); con más, al revés. Automático: 2 cuadros con ping bajo y más con ping "
       "alto, ajustándose durante toda la pelea. Cada jugador elige el suyo."},
      {"mk9_avatars_others", "Fotos de los otros jugadores", {},
       "Las fotos de perfil de los demás, en la sala, en la pelea y en los perfiles. Las de los jugadores que "
       "silenciaste no se ven nunca.", false, true},
      {"mk9_net_record", "Grabar replays", {},
       "Guarda las entradas de cada sesión online (unos 3 KB por segundo, en la carpeta logs; las últimas 10) para "
       "verlas en Replays. No usa internet ni se nota en el juego. Vale desde la próxima sesión.", false, true},
  };
  return options;
}

struct Preset {
  const char* label;
  const char* help;
  std::vector<std::pair<const char*, const char*>> values;
};

// (app/recomplauncher.json has them too, for a launcher's page of the game: changed together)
const std::vector<Preset>& Presets() {
#if defined(__ANDROID__)
  // mk9-lauta (2026-12-25): a phone's are the most each may draw: the resolution goes down from there, and one of every
  // two frames is drawn when the lowest is still too much (phone_quality.h). The game itself always runs at 60.
  static const std::vector<Preset> presets = {
      {"Muy baja", "Para celulares de gama baja o con 4 GB de RAM: hasta 480p, con todo lo más liviano.",
       {{"renut_resolution", "480p"}, {"renut_shadow_resolution", "Resolution"}, {"renut_ambient_occlusion", "Half"},
        {"renut_anisotropic_filtering", "Game"}, {"renut_post_process_precision", "Game"},
        {"mk9_draw_mode", "auto"}, {"mk9_dynamic_resolution", "true"}}},
      {"Baja", "Para celulares de gama media: hasta 540p, con las sombras y los efectos de la consola.",
       {{"renut_resolution", "540p"}, {"renut_shadow_resolution", "1x"}, {"renut_ambient_occlusion", "Half"},
        {"renut_anisotropic_filtering", "Game"}, {"renut_post_process_precision", "Game"},
        {"mk9_draw_mode", "auto"}, {"mk9_dynamic_resolution", "true"}}},
      {"Consola", "Para celulares de gama alta: hasta 720p, como en la Xbox 360.",
       {{"renut_resolution", "720p"}, {"renut_shadow_resolution", "1x"}, {"renut_ambient_occlusion", "Half"},
        {"renut_anisotropic_filtering", "Game"}, {"renut_post_process_precision", "Game"},
        {"mk9_draw_mode", "auto"}, {"mk9_dynamic_resolution", "true"}}},
      {"Alta", "Para los celulares más potentes: hasta 1080p, sombras nítidas, texturas filtradas. Calienta más y gasta más "
               "batería.",
       {{"renut_resolution", "1080p"}, {"renut_shadow_resolution", "2x"}, {"renut_ambient_occlusion", "Full"},
        {"renut_anisotropic_filtering", "8x"}, {"renut_post_process_precision", "High"},
        {"mk9_draw_mode", "auto"}, {"mk9_dynamic_resolution", "true"}}},
      {"Ultra", "Hasta 1440p y todo al máximo: calienta mucho y gasta mucha batería.",
       {{"renut_resolution", "1440p"}, {"renut_shadow_resolution", "4x"}, {"renut_ambient_occlusion", "Full"},
        {"renut_anisotropic_filtering", "16x"}, {"renut_post_process_precision", "High"},
        {"mk9_draw_mode", "auto"}, {"mk9_dynamic_resolution", "true"}}},
  };
  return presets;
#endif
  static const std::vector<Preset> presets_pc = {
      {"Muy baja",
       "Para equipos muy modestos (netbooks, celulares de gama baja, 4 GB de RAM): 480p, todo como en la consola y, si no "
       "llega a 60, se dibuja uno de cada dos cuadros (el juego sigue a su velocidad).",
       {{"renut_resolution", "480p"}, {"renut_shadow_resolution", "1x"}, {"renut_ambient_occlusion", "Half"},
        {"renut_anisotropic_filtering", "Game"}, {"renut_post_process_precision", "Game"},
        {"mk9_draw_mode", "auto"}, {"mk9_dynamic_resolution", "false"}}},
      {"Baja", "Para equipos con poca placa de video: 480p, sombras y efectos como en la consola.",
       {{"renut_resolution", "480p"}, {"renut_shadow_resolution", "1x"}, {"renut_ambient_occlusion", "Half"},
        {"renut_anisotropic_filtering", "Game"}, {"renut_post_process_precision", "Game"},
        {"mk9_draw_mode", "all"}, {"mk9_dynamic_resolution", "false"}}},
      {"Consola", "Como en la Xbox 360: 720p.",
       {{"renut_resolution", "720p"}, {"renut_shadow_resolution", "Resolution"}, {"renut_ambient_occlusion", "Half"},
        {"renut_anisotropic_filtering", "Game"}, {"renut_post_process_precision", "Game"},
        {"mk9_draw_mode", "all"}, {"mk9_dynamic_resolution", "false"}}},
      {"Alta", "1080p, sombras nítidas, texturas filtradas.",
       {{"renut_resolution", "1080p"}, {"renut_shadow_resolution", "2x"}, {"renut_ambient_occlusion", "Full"},
        {"renut_anisotropic_filtering", "8x"}, {"renut_post_process_precision", "High"},
        {"mk9_draw_mode", "all"}, {"mk9_dynamic_resolution", "true"}}},
      {"Ultra", "1440p y todo al máximo: para placas de video potentes.",
       {{"renut_resolution", "1440p"}, {"renut_shadow_resolution", "4x"}, {"renut_ambient_occlusion", "Full"},
        {"renut_anisotropic_filtering", "16x"}, {"renut_post_process_precision", "High"},
        {"mk9_draw_mode", "all"}, {"mk9_dynamic_resolution", "true"}}},
  };
  return presets_pc;
}

// A key's value in the PC build's compiled-in defaults (app/mk9_pc_defaults.toml), else the cvar's own default.
std::string BuiltInDefault(const std::string& key) {
#if defined(MK9_BUILTIN_CONFIG)
  std::istringstream in{std::string(kMk9BuiltInConfig)};
  for (std::string line; std::getline(in, line);) {
    size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
    if (line.compare(i, key.size(), key) != 0) continue;
    size_t j = i + key.size();
    while (j < line.size() && (line[j] == ' ' || line[j] == '\t')) ++j;
    if (j >= line.size() || line[j] != '=') continue;
    const size_t open = line.find('"', j);
    const size_t close = open == std::string::npos ? std::string::npos : line.find('"', open + 1);
    if (close != std::string::npos) return line.substr(open + 1, close - open - 1);
  }
#endif
  const rex::cvar::FlagEntry* info = rex::cvar::GetFlagInfo(key);
  return info ? info->default_value : std::string();
}

// A bind's keys without the ones that are this virtual key (the key moves to another action).
std::string WithoutKey(const std::string& bind, int virtual_key) {
  std::string out;
  std::istringstream in(bind);
  for (std::string token; std::getline(in, token, ',');) {
    while (!token.empty() && token.front() == ' ') token.erase(token.begin());
    while (!token.empty() && token.back() == ' ') token.pop_back();
    if (token.empty()) continue;
    if (token.find('+') == std::string::npos && int(rex::ui::ParseVirtualKey(token)) == virtual_key) continue;
    if (!out.empty()) out += ",";
    out += token;
  }
  return out;
}

// mk9-lauta (2026-11-22, issue #18): a bind without any key the given binds have (the second keyboard player's keys
// leave the first's).
std::string WithoutKeysOf(std::string bind, const std::vector<std::string>& others) {
  for (const std::string& other : others) {
    std::istringstream in(other);
    for (std::string token; std::getline(in, token, ',');) {
      while (!token.empty() && token.front() == ' ') token.erase(token.begin());
      while (!token.empty() && token.back() == ' ') token.pop_back();
      if (token.empty() || token.find('+') != std::string::npos) continue;
      const int vk = int(rex::ui::ParseVirtualKey(token));
      if (vk > 0) bind = WithoutKey(bind, vk);
    }
  }
  return bind;
}

std::filesystem::path ConfigPath() {
  return mk9::platform::ExeDir() / "mk9.toml";
}

// A key's line as TOML (a string quoted).
std::string TomlLine(const std::string& key, const std::string& value) {
  const rex::cvar::FlagEntry* info = rex::cvar::GetFlagInfo(key);
  const bool quoted = info && info->type == rex::cvar::FlagType::String;
  return key + " = " + (quoted ? "\"" + value + "\"" : value);
}

// The keys' lines in mk9.toml replaced (or added at its end) with these values; every other line as it was.
}  // namespace

float UiScale() {
  const std::string value = REXCVAR_GET(mk9_ui_scale);
  if (value.empty() || value == "auto") {
    // the screen's lines past 1080, or Windows' scale (E6, 2026-11-11: a 1080p notebook at 150 % had menus two thirds
    // the size of its own), whichever is larger
    const float height = ImGui::GetIO().DisplaySize.y;
#if defined(__ANDROID__)
    // mk9-lauta (2026-12-23): every phone's screen 432 units high, as one of 1080 lines: by their densities one of 1440
    // (3.5) had them a quarter smaller, and in one of 720 (2.0) the room's chat and the list of rooms did not fit
    const float most = std::max(1.0f, height / 432.0f);
#else
    const float most = 2.5f;
#endif
    return std::clamp(std::max(height / 1080.0f, renut::gpu::overlay::DpiScale()), 1.0f, most);
  }
  const float factor = std::strtof(value.c_str(), nullptr);
  return factor >= 0.5f && factor <= 3.0f ? factor : 1.0f;
}

const char* PresetHelp(const std::string& name) {
  for (const Preset& p : Presets()) {
    if (name == p.label) return p.help;
  }
  return "";
}

const std::vector<std::pair<const char*, const char*>>* PresetValues(const std::string& name) {
  for (const Preset& p : Presets()) {
    if (name == p.label) return &p.values;
  }
  return nullptr;
}

std::vector<std::pair<std::string, std::string>> GraphicsKeys() {
  std::vector<std::pair<std::string, std::string>> keys;
  for (const Option& o : GraphicsOptions()) keys.emplace_back(o.key, o.label);
  return keys;
}

std::string GraphicsOf(const std::string& preset) {
  const auto* values = PresetValues(preset);
  std::string text;
  for (const Option& o : GraphicsOptions()) {
    std::string value = BuiltInDefault(o.key);
    if (values) {
      for (const auto& [key, its] : *values) {
        if (std::string_view(key) == o.key) value = its;
      }
    }
    text += std::string(o.key) + "=" + value + ";";
  }
  return text;
}

bool SaveToConfig(const std::vector<std::pair<std::string, std::string>>& values) {
  static std::mutex mutex;
  std::lock_guard lock(mutex);
  const std::filesystem::path path = ConfigPath();
  std::vector<std::string> lines;
  {
    std::ifstream in(path, std::ios::binary);
    for (std::string line; std::getline(in, line);) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      lines.push_back(line);
    }
  }
  for (const auto& [key, value] : values) {
    bool found = false;
    for (std::string& line : lines) {
      size_t i = 0;
      while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
      if (line.compare(i, key.size(), key) != 0) continue;
      size_t j = i + key.size();
      while (j < line.size() && (line[j] == ' ' || line[j] == '\t')) ++j;
      if (j >= line.size() || line[j] != '=') continue;
      line = TomlLine(key, value);
      found = true;
    }
    if (!found) lines.push_back(TomlLine(key, value));
  }
  std::string text;
  for (const std::string& line : lines) text += line + "\r\n";
  // mk9-lauta (2026-12-23): written aside and put in its place once it is whole: with the disk full, writing over it left
  // the player with an empty one
  std::filesystem::path aside = path;
  aside += ".new";
  std::error_code ec;
  if (std::ofstream out(aside, std::ios::binary | std::ios::trunc); out) {
    out.write(text.data(), std::streamsize(text.size()));
    out.close();
    if (!out) {
      std::filesystem::remove(aside, ec);
      return false;
    }
    std::filesystem::rename(aside, path, ec);
    if (!ec) return true;
    std::filesystem::remove(aside, ec);
  }
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) return false;
  out.write(text.data(), std::streamsize(text.size()));
  out.close();
  return bool(out);
}

namespace {

using namespace mk9::ui;

// The tabs of the options' page.
enum Tab { kTabGraphics, kTabDisplay, kTabControls, kTabGame, kTabScreen, kTabOnline, kTabCount };
constexpr const char* kTabs[kTabCount] = {"Gráficos", "Sistema", "Controles", "Juego", "Interfaz", "Online"};

class Options : public renut::gpu::overlay::Dialog {
 public:
  // Each overlay frame, whatever is open: the keys of any moment, the counter and the tests.
  void Draw() override {
    if (static bool tested = false; !tested) {
      tested = true;
      for (const Preset& p : Presets()) {
        if (REXCVAR_GET(mk9_options_test_preset) == p.label) Apply(p);
      }
      const std::string& wanted = REXCVAR_GET(mk9_options_tab);
      for (int i = 0; i < kTabCount; ++i) {
        if (wanted == kTabs[i] || (i == kTabDisplay && wanted == "Pantalla e idioma")) tab_ = i;
      }
      if (REXCVAR_GET(mk9_options_show)) {
        // (mk9-lauta, 2026-11-16: "Apoyame" without the accent names Apóyame too: a command line's accent may not arrive)
        hub::Open(wanted == "Acerca de" ? hub::Page::kAbout
                  : wanted == "Apóyame" || wanted == "Apoyame" ? hub::Page::kSupport : hub::Page::kOptions);
      }
    }
    TestCycle();
    // Full screen or a window, any time (on the window's thread, where the SDK changes the window)
    const ImGuiIO& keys = ImGui::GetIO();
    if (ImGui::IsKeyPressed(ImGuiKey_F11, false) || (keys.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_Enter, false))) {
      const bool full = rex::cvar::GetFlagByName("fullscreen") == "true";
      Set({{"fullscreen", full ? "false" : "true"}}, T(full ? "Ventana" : "Pantalla completa"));
    }
    if (capturing_ >= 0) TakeKey();
    if (REXCVAR_GET(mk9_show_fps)) DrawFps();
  }

  void DrawPage(hub::Page page) {
    if (page == hub::Page::kAbout) {
      DrawAbout();
    } else if (page == hub::Page::kSupport) {
      const float w = std::min(ImGui::GetContentRegionAvail().x, U(760.0f));
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (ImGui::GetContentRegionAvail().x - w) * 0.5f);
      ImGui::BeginChild("##support", ImVec2(w, 0), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
      brand::SupportPanel(ImGui::GetContentRegionAvail().x - (ImGui::GetScrollMaxY() > 0 ? U(6.0f) : 0.0f));
      ImGui::EndChild();
    } else {
      DrawOptions();
    }
  }

  void StopCapture() {
    if (capturing_ < 0) return;
    capturing_ = -1;
    controls::CaptureNextKey(false);
  }
  bool capturing() const { return capturing_ >= 0; }

 private:
  // --- the page ----------------------------------------------------------------------------------------------------------

  void DrawOptions() {
    const float w = ImGui::GetContentRegionAvail().x;
    std::vector<std::string> labels;
    for (const char* tab : kTabs) labels.push_back(T(tab));
    if (Tabs("##tabs", labels, &tab_, w)) {
      StopCapture();
      help_.clear();
      help_label_.clear();
    }
    const float foot = HelpHeight(w);
    ImGui::PushID(tab_);
    if (ImGui::BeginChild("##rows", ImVec2(w, ImGui::GetContentRegionAvail().y - foot - ImGui::GetStyle().ItemSpacing.y),
                          ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground)) {
      overlay_input::PageScroll();  // LT / RT: a page (F2 of the plan)
      ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(U(8.0f), U(2.0f)));
      row_ = 0;
      switch (tab_) {
        case kTabGraphics: DrawGraphics(); break;
        case kTabDisplay: DrawDisplay(); break;
        case kTabControls: DrawControls(); break;
        case kTabGame: DrawGame(); break;
        case kTabScreen: DrawScreen(); break;
        default:
          for (const Option& o : OnlineOptions()) DrawOption(o);
          break;
      }
      ImGui::PopStyleVar();
    }
    ImGui::EndChild();
    ImGui::PopID();
    DrawHelp(w, foot);
  }

  // What the row under the cursor is, said once below the list, and what a change did.
  float HelpHeight(float w) const {
    const float text = Paragraph(nullptr, Face::kRegular, U(16.0f), ImVec2(), w - U(330.0f), 0, help_);
    // (a phone: the room is the list's until there is something to say)
    const bool says = !help_.empty() || restart_ || (!note_.empty() && ImGui::GetTime() - note_at_ < 4.0);
    return std::round(std::clamp(text + U(14.0f), U(hub::Narrow() && !says ? 32.0f : 58.0f), U(hub::Narrow() ? 74.0f : 104.0f)));
  }
  void DrawHelp(float w, float h) {
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    GoldRule(list, at, w, 0.6f);
    const float size = U(16.0f), y = at.y + (h < U(50.0f) ? U(8.0f) : U(12.0f));
    if (!help_.empty()) {
      Paragraph(list, Face::kRegular, size, ImVec2(at.x, y), w - U(330.0f), color::kMuted, help_);
    } else {
      Text(list, Face::kRegular, size, ImVec2(at.x, y), color::kFaint, T("Los cambios se aplican al momento y quedan guardados."), w - U(330.0f));
    }
    if (restart_ && !netplay::SessionGame()) {
      const char* label = T("Reiniciar ahora");
      const ImVec2 button(ButtonWidth(label, U(38.0f), ButtonKind::kPrimary), std::round(U(38.0f)));
      ImGui::SetCursorScreenPos(ImVec2(at.x + w - button.x, y - U(2.0f)));
      if (Button("##restart", label, button, ButtonKind::kPrimary)) updater::Restart();
      const char* why = T("Hay cambios que esperan");
      const float s = U(14.0f);
      Text(list, Face::kRegular, s, ImVec2(at.x + w - TextWidth(Face::kRegular, s, why), y + button.y + U(2.0f)), color::kWarn, why);
    } else if (!note_.empty() && ImGui::GetTime() - note_at_ < 4.0) {
      const float s = U(15.0f), fit = U(310.0f), wide = std::min(fit, TextWidth(Face::kStrong, s, note_));
      Text(list, Face::kStrong, s, ImVec2(at.x + w - wide, y), note_ok_ ? color::kGood : color::kBad, note_, fit);
    }
    ImGui::SetCursorScreenPos(at);
    ImGui::Dummy(ImVec2(w, h));
  }

  // --- the rows ----------------------------------------------------------------------------------------------------------

  // A row: its label at the left, its control at the right (drawn by `control`, `size` big). Under the cursor its help
  // goes below the list. restart: it applies when the game opens again.
  void Row(const char* id, const std::string& label, const std::string& help, bool restart,
           const std::function<void(const ImVec2& size)>& control, const char* aside = nullptr, float control_w = 0) {
    ImGui::PushID(id);
    const float w = ImGui::GetContentRegionAvail().x - U(6.0f), h = std::round(U(46.0f)), ch = std::round(U(36.0f));
    const float cw = std::round(control_w > 0 ? control_w : std::min(U(380.0f), w * 0.46f));
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImGuiID mine = ImGui::GetID("##row");
    const bool hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseHoveringRect(a, b);
    const bool lit = hovered || focused_ == mine;
    if (row_++ % 2 == 0) list->AddRectFilled(a, b, IM_COL32(255, 214, 170, 9));
    if (lit) {
      const ImU32 light = IM_COL32(204, 80, 22, 105);
      list->AddRectFilledMultiColor(a, b, light, Fade(light, 0.0f), Fade(light, 0.0f), light);
      list->AddRectFilled(a, ImVec2(a.x + std::max(2.0f, U(3.0f)), b.y), color::kGold);
    }
    const float size = U(17.5f), x = a.x + U(14.0f), room = w - cw - U(34.0f);
    const float tag_h = U(18.0f), tag_w = restart ? TagWidth(tag_h, T("AL REINICIAR")) + U(10.0f) : 0.0f;
    const float text = Text(list, Face::kStrong, size, ImVec2(x, a.y + (h - size * 1.24f) * 0.5f), lit ? IM_COL32_WHITE : color::kText,
                            label, room - tag_w);
    if (restart) Tag(list, ImVec2(x + text + U(10.0f), a.y + (h - tag_h) * 0.5f), tag_h, T("AL REINICIAR"), color::kFaint);
    if (aside) {
      const float s = U(15.0f), aw = TextWidth(Face::kRegular, s, aside);
      if (text + aw + U(24.0f) < room) Text(list, Face::kRegular, s, ImVec2(b.x - cw - U(24.0f) - aw, a.y + (h - s * 1.24f) * 0.5f), color::kFaint, aside);
    }
    ImGui::SetCursorScreenPos(ImVec2(b.x - cw - U(8.0f), a.y + (h - ch) * 0.5f));
    control(ImVec2(cw, ch));
    const bool focus = ImGui::IsItemFocused() && GImGui->NavCursorVisible;
    if (focus) focused_ = mine;
    else if (focused_ == mine) focused_ = 0;
    if (focus || hovered) help_ = help;
    ImGui::SetCursorScreenPos(a);
    ImGui::Dummy(ImVec2(w, h));
    ImGui::PopID();
  }

  void ToggleRow(const char* key, const char* label, const char* help, bool restart = false,
                 const std::function<void(bool)>& after = nullptr) {
    if (!rex::cvar::GetFlagInfo(key)) return;  // not in this build
    bool on = Current(key) == "true";
    Row(key, T(label), T(help), restart, [&](const ImVec2& size) {
      if (!Switch("##value", &on, size)) return;
      Set({{key, on ? "true" : "false"}}, Tf(on ? "{}: sí" : "{}: no", T(label)));
      if (after) after(on);
    });
  }

  void DrawOption(const Option& o) {
    if (!rex::cvar::GetFlagInfo(o.key)) return;  // not in this build
    if (o.toggle) {
      ToggleRow(o.key, o.label, o.help, o.restart);
      return;
    }
    const std::string current = Current(o.key);
    std::vector<std::string> labels;
    int index = -1;
    for (size_t i = 0; i < o.choices.size(); ++i) {
      labels.push_back(T(o.choices[i].label));
      if (current == o.choices[i].value) index = int(i);
    }
    if (index < 0) {  // a value of the file's own: shown as it is, until another is chosen
      index = int(labels.size());
      labels.push_back(current);
    }
    Row(o.key, T(o.label), T(o.help), o.restart, [&](const ImVec2& size) {
      if (!Selector("##value", labels, &index, size) || index >= int(o.choices.size())) return;
      Set({{o.key, o.choices[size_t(index)].value}}, Tf("{}: {}", T(o.label), labels[size_t(index)]));
    });
  }

  // A choice of values made at run time (the monitors, the window's sizes).
  void DrawChoices(const char* id, const char* label, const std::vector<std::pair<std::string, std::string>>& choices,
                   const std::string& current, const char* help, bool restart, const std::function<void(const std::string&)>& set) {
    std::vector<std::string> labels;
    int index = 0;
    for (size_t i = 0; i < choices.size(); ++i) {
      labels.push_back(choices[i].second);
      if (choices[i].first == current) index = int(i);
    }
    Row(id, T(label), T(help), restart, [&](const ImVec2& size) {
      if (Selector("##value", labels, &index, size)) set(choices[size_t(index)].first);
    });
  }

  void Section(const char* title, const char* note = nullptr) {
    ImGui::Dummy(ImVec2(0, U(row_ ? 12.0f : 2.0f)));
    Heading(T(title), ImGui::GetContentRegionAvail().x, note ? T(note) : nullptr);
    row_ = 0;
  }

  // --- the tabs ----------------------------------------------------------------------------------------------------------

  void DrawGraphics() {
    // the quality, all at once: the preset every option is on lit
    const float w = ImGui::GetContentRegionAvail().x - U(6.0f), gap = U(8.0f), h = std::round(U(44.0f));
    const std::vector<Preset>& presets = Presets();
    const float each = std::floor((w - gap * float(presets.size() - 1)) / float(presets.size()));
    for (size_t i = 0; i < presets.size(); ++i) {
      const Preset& p = presets[i];
      bool active = true;  // every option as the preset has it
      for (const auto& [key, value] : p.values) active &= Current(key) == value;
      if (i) ImGui::SameLine(0, gap);
      if (Button(p.label, T(p.label), ImVec2(each, h), active ? ButtonKind::kPrimary : ButtonKind::kNormal)) Apply(p);
      if (ItemLit()) help_ = T(p.help);
    }
    ImGui::Dummy(ImVec2(0, U(8.0f)));
    for (const Option& o : GraphicsOptions()) DrawOption(o);
#if defined(__ANDROID__)
    DrawOption(GraphicsWayOption());
#endif
  }

  void DrawDisplay() {
    for (const Option& o : DisplayOptions()) DrawOption(o);
    if (const Option* gpu = GpuOption()) DrawOption(*gpu);
#if !defined(__ANDROID__)
    DrawMonitor();
    DrawWindowSize();
#endif
  }

  // The monitor the game opens on (the SDK's monitor: 1-based in SDL's order, 0 the system's default).
  void DrawMonitor() {
    if (!rex::cvar::GetFlagInfo("monitor")) return;
    int count = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&count);
    std::vector<std::pair<std::string, std::string>> choices = {{"0", T("Automático (el principal)")}};
    for (int i = 0; i < count && displays; ++i) {
      const char* name = SDL_GetDisplayName(displays[i]);
      const SDL_DisplayMode* mode = SDL_GetDesktopDisplayMode(displays[i]);
      choices.emplace_back(std::to_string(i + 1), fmt::format("{}: {}{}", i + 1, name ? name : "monitor",
                                                              mode ? fmt::format(" ({}x{})", mode->w, mode->h) : std::string()));
    }
    if (displays) SDL_free(displays);
    if (count < 2) return;  // one monitor: nothing to choose
    DrawChoices("monitor", "Monitor", choices, Current("monitor"),
                "En qué monitor se abre el juego (en pantalla completa, ese). Se aplica al volver a abrir el juego.", true,
                [&](const std::string& value) { Set({{"monitor", value}}, T("Monitor")); });
  }

  // The window's size at start (the SDK's window_width / window_height, 0 = 1280x720); dragging its border works too.
  void DrawWindowSize() {
    if (!rex::cvar::GetFlagInfo("window_width")) return;
    std::vector<std::pair<std::string, std::string>> sizes = {
        {"0x0", T("Automático (1280x720)")}, {"1280x720", "1280x720"}, {"1600x900", "1600x900"},
        {"1920x1080", "1920x1080"},          {"2560x1440", "2560x1440"},
    };
    const std::string current = Current("window_width") + "x" + Current("window_height");
    if (std::none_of(sizes.begin(), sizes.end(), [&](const auto& s) { return s.first == current; })) sizes.push_back({current, current});
    DrawChoices("window_size", "Tamaño de la ventana", sizes, current,
                "El tamaño con el que abre en ventana (también se puede arrastrar el borde). Se aplica al volver a abrir el "
                "juego.", true, [&](const std::string& value) {
                  const size_t x = value.find('x');
                  Set({{"window_width", value.substr(0, x)}, {"window_height", value.substr(x + 1)}}, T("Tamaño de la ventana"));
                });
  }

  void DrawGame() {
    Section("Práctica");
    ToggleRow("mk9_practice_record", "Grabar al rival en Práctica",
#if defined(__ANDROID__)
              "En Práctica, abajo al medio: el punto rojo graba, el triángulo reproduce y el tercero lo repite. Mientras "
              "grabás, manejás al rival: tiene que estar en HUMANA (Pausa > Opciones de IA > Tipo de enemigo).");
#else
              "F5 (BACK + LB) graba, F6 (BACK + RB) reproduce y F7 (BACK + X) lo repite. Mientras grabás, tu mando maneja al "
              "rival: tiene que estar en HUMANA (Pausa > Opciones de IA > Tipo de enemigo).");
#endif
    DrawOption(kRecordGuardOption);
    DrawOption(kPracticeResetOption);
    Section("Personajes");
    // mk9-lauta (2026-11-23): the character select's fighters in 3D (mk9_select_preview.h)
    ToggleRow("mk9_select_preview", "Personajes en 3D en la selección",
              "Con su traje, animados y con voz, en vez del dibujo del juego.");
    // mk9-lauta (2026-11-21): the PS Vita costumes (mk9_vita_costumes.h), at the next start
    if (rex::cvar::GetFlagInfo("mk9_vita_costumes")) {
      std::string help = T("Aparecen en la selección de personaje, con sus Babalities.");
      if (rex::cvar::GetFlagByName("mk9_vita_costumes") != "false") {  // what this start has
        help += " ";
        help += vita_costumes::Installed()
                    ? Tf("{} trajes listos.", vita_costumes::Summary())
                    : std::string(T("No se pudieron armar desde los archivos del juego: la carpeta logs dice por qué."));
        // the pack of the ones made of the Vita's own data, when its download at this start failed
        if (vita_costumes::PackMissing()) {
          help += std::string(" ") + T("Los hechos con datos de la PS Vita no se pudieron descargar: se descargan la próxima vez que abras el juego.");
        }
      }
      bool vita = Current("mk9_vita_costumes") != "false";
      Row("mk9_vita_costumes", T("Trajes extra de la versión de PS Vita"), help, true, [&](const ImVec2& size) {
        if (Switch("##value", &vita, size)) {
          Set({{"mk9_vita_costumes", vita ? "true" : "false"}}, T(vita ? "Trajes de PS Vita activados" : "Trajes de PS Vita desactivados"));
        }
      });
    }
    Section("Videos y arranque");
    for (const Option& o : GameOptions()) DrawOption(o);
    DrawCheats();
  }

  // mk9-lauta (2026-12-24, issue #23): the offline modes' cheats (mk9_cheats.h). They are not saved to mk9.toml.
  void DrawCheats() {
    if (mk9::netplay::SessionGame()) return;
    Section("Trucos", "sin conexión y hasta que cierres el juego");
    const auto cheat = [&](const char* key, const char* label, const char* help) {
      bool on = rex::cvar::GetFlagByName(key) == "true";
      Row(key, T(label), T(help), false, [&](const ImVec2& size) {
        if (Switch("##value", &on, size)) rex::cvar::SetFlagByName(key, on ? "true" : "false");
      });
    };
    cheat("mk9_cheat_health", "Vida infinita", "El jugador 1 no pierde vida.");
    cheat("mk9_cheat_meter", "Súper barra llena", "El jugador 1 siempre tiene listo el X-Ray.");
    cheat("mk9_cheat_time", "Rondas sin tiempo", "El reloj se detiene. En un reto que pide aguantar hasta que se acabe, apagalo.");
    cheat("mk9_cheat_coins", "Monedas infinitas", "Siempre 999.999 para gastar en la Kripta. Lo que compres queda en tu partida.");
    const cheats::Krypt krypt = cheats::KryptState();
    Row("krypt", T("Toda la Kripta"),
        T("Trajes, segundas Fatalities, códigos, dibujos y música, sin comprarlos. No se puede deshacer: antes se guarda una "
          "copia de tu progreso."),
        false, [&](const ImVec2& size) {
          const char* label = krypt == cheats::Krypt::kUnlocked ? "Desbloqueada" : krypt == cheats::Krypt::kAsked ? "Entrá al menú del juego..." : "Desbloquear";
          if (Button("##unlock", T(label), size, ButtonKind::kNormal, krypt == cheats::Krypt::kLocked)) cheats::UnlockKrypt();
        });
  }

  // mk9-lauta (2026-12-22): everything the overlay draws over the game, each with its switch, in one place.
  void DrawScreen() {
    Section("En las peleas online");
    for (const Option& o : FightOptions()) DrawOption(o);
    {
      // how the fights show this player, on a piece of a stage
      const float w = ImGui::GetContentRegionAvail().x - U(6.0f), h = std::round(U(66.0f)), plate = std::round(U(42.0f));
      const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
      ImDrawList* list = ImGui::GetWindowDrawList();
      list->AddRectFilledMultiColor(a, b, IM_COL32(74, 58, 52, 255), IM_COL32(44, 44, 58, 255), IM_COL32(24, 26, 36, 255), IM_COL32(48, 34, 32, 255));
      list->PushClipRect(a, b, true);
      DrawStage(list, "pit", ImVec2(b.x - w * 0.42f, a.y - w * 0.16f), ImVec2(b.x + w * 0.02f, a.y + w * 0.28f), IM_COL32(255, 255, 255, 190));
      list->PopClipRect();
      list->AddRect(a, b, IM_COL32(126, 86, 44, 150));
      const stats::Summary own = stats::Totals();
      const bool names = Current("mk9_plates_names") != "false";
      if (names) {
        online_hud::DrawPlate(list, session::LoadName().empty() ? std::string(T("Tu nombre")) : session::LoadName(), flags::Mine(),
                              Current("mk9_plates_avatars") != "false" ? avatars::MineHash() : std::string(),
                              Current("mk9_plates_record") != "false" ? online_ui::RecordText(own.won, own.lost, own.streak) : std::string(),
                              a.x + U(14.0f), a.y + (h - plate) * 0.5f, plate, false);
      } else {
        Text(list, Face::kRegular, U(16.0f), ImVec2(a.x + U(18.0f), a.y + h * 0.36f), color::kFaint, T("Sin nombres en la pelea"));
      }
      ImGui::Dummy(ImVec2(w, h));
    }
    Section("Mensajes y avisos");
    for (const Option& o : NoticeOptions()) {
      if (KeysThere() || std::strcmp(o.key, "mk9_chat_key")) DrawOption(o);
    }
    Section("En Práctica");
    ToggleRow("mk9_frame_data", "Frame data", "Arriba, al medio: el arranque de cada golpe y la ventaja que deja al golpear o al bloquear.");
    DrawOption(kRecordPanelOption);
    Section("En todas las peleas");
    ToggleRow("mk9_input_display", "Tus botones en la pelea", "Las direcciones y los golpes como los recibió el juego, con los cuadros que duró cada uno: para practicar combos.");
    ToggleRow("mk9_show_fps", "Cuadros por segundo", "Arriba a la izquierda: los que se ven y, si se saltean, los del juego.");
    Section("En el menú del juego");
    ToggleRow("mk9_menu_card", "Tu perfil", "Arriba a la derecha del menú principal: tu foto, tu bandera, tu récord y cuántos hay en línea.");
    ToggleRow("mk9_brand_menu", "Redes y comunidad", "Abajo a la derecha del menú principal: el logo, los íconos de Discord, WhatsApp, Instagram, Kick, YouTube y X, y Apoyar.");
  }

  // --- the controls ------------------------------------------------------------------------------------------------------

  // mk9-lauta (2026-12-15): Android's touch controls (mk9_touch.cpp): when they show, their size and opacity, the
  // vibration and the buttons' names. They hide while the menu is open: the changes show when it closes.
  void DrawTouch() {
#if defined(__ANDROID__) || defined(MK9_UI_PREVIEW)
    Section("Controles táctiles");
    static const Option mode = {"mk9_touch_controls", "Botones en la pantalla",
                                {{"auto", "Automático"}, {"on", "Siempre"}, {"off", "Nunca"}},
                                "Automático: se esconden mientras usás un mando y vuelven al tocar la pantalla."};
    DrawOption(mode);
    const auto slider = [&](const char* label, const char* key, int lo, int hi, const char* help) {
      int value = std::atoi(rex::cvar::GetFlagByName(key).c_str());
      Row(key, T(label), T(help), false, [&](const ImVec2& size) {
        bool done = false;
        const bool changed = Slider("##value", &value, lo, hi, 5, size, &done);
        if (done) Set({{key, std::to_string(value)}}, Tf("{}: {} %", T(label), value));
        else if (changed) rex::cvar::SetFlagByName(key, std::to_string(value));
      });
    };
    slider("Tamaño", "mk9_touch_scale", 60, 150, "El tamaño de todos los botones. Cada uno tiene el suyo en Mover los botones.");
    slider("Opacidad", "mk9_touch_opacity", 20, 100, "Cuánto se ven los botones sobre la pelea.");
    ToggleRow("mk9_touch_vibration", "Vibrar al tocar un botón", "Una vibración corta en cada toque.");
    ToggleRow("mk9_touch_labels", "Nombres debajo de los botones", "Qué botón del mando es cada uno (A, B, X, Y) y, en la pelea, qué hace.");
    Row("touch_layout", T("Posición de los botones"), T("Arrastrá cada botón a donde te quede cómodo y cambiá su tamaño."), false,
        [&](const ImVec2& size) {
          if (Button("##move", T("Mover los botones"), size)) {
            hub::Close();
            mk9::touch::StartEditing([] { ui::hub::Open(ui::hub::Page::kOptions); });  // (and back here)
          }
        });
#endif
  }

  // mk9-lauta (2026-12-26): a phone, unless a keyboard is plugged or paired, does without the thirty rows about its keys
  static bool KeysThere() {
#if defined(__ANDROID__)
    return mk9::platform::HasKeyboard();
#else
    return true;
#endif
  }

  void DrawKeyboard() {
    if (!KeysThere()) return;
    Section("Teclado");
    bool keyboard = rex::cvar::GetFlagByName("mnk_mode") == "true";
    Row("mnk_mode", T("Jugar con el teclado"), T("El teclado aprieta los botones de un mando: cada tecla, el que dice la tabla."), false,
        [&](const ImVec2& size) {
          if (Switch("##value", &keyboard, size)) {
            Set({{"mnk_mode", keyboard ? "true" : "false"}}, T(keyboard ? "Teclado activado" : "Teclado desactivado"));
          }
        });
    if (keyboard) {
      int player = rex::cvar::GetFlagByName("mk9_keyboard_player") == "2" ? 1 : 0;
      Row("mk9_keyboard_player", T("El teclado maneja al"),
          T("Jugador 2: para un Versus en esta PC con el teclado y un mando (el mando es el Jugador 1). Online manejás a tu "
            "luchador con el teclado y con cualquier mando conectado."), false, [&](const ImVec2& size) {
            if (Selector("##value", {T("Jugador 1"), T("Jugador 2")}, &player, size)) {
              Set({{"mk9_keyboard_player", player ? "2" : "1"}},
                  T(player ? "El teclado maneja al Jugador 2" : "El teclado maneja al Jugador 1"));
            }
          });
      // mk9-lauta (2026-11-22, issue #18): two players on one keyboard, each with keys of their own
      bool second = rex::cvar::GetFlagByName("mnk_second_player") == "true";
      Row("mnk_second_player", T("Dos jugadores en el mismo teclado"),
          T("Una tecla es de un solo jugador: si la elegís para uno, se la saco al otro. Algunos teclados no registran muchas "
            "teclas apretadas a la vez."), false, [&](const ImVec2& size) {
            if (Switch("##value", &second, size)) SetSecondPlayer(second);
          });
      // mk9-lauta (2026-12-23, issue #38): a hand goes to the other direction before it leaves the first one
      static const Option opposites = {"mnk_opposites", "Dos direcciones contrarias a la vez",
                                       {{"last", "Gana la última"}, {"neutral", "Se anulan"}},
                                       "Atrás y adelante apretados juntos. Gana la última: atrás, adelante sale aunque todavía no hayas "
                                       "soltado atrás."};
      DrawOption(opposites);
      // mk9-lauta (2026-12-24, issue #22): an arcade cabinet has no arrows, Enter or Escape
      ToggleRow("mk9_menu_player_keys", "Usar este menú con las teclas de pelea",
                "Las direcciones mueven, patada frontal acepta y patada trasera vuelve. Back y Start juntas abren el menú, como con un mando.");
      ToggleRow("mk9_menu_two_starts", "Abrir este menú con los dos Start",
                "El Start de los dos jugadores a la vez, para un gabinete arcade sin botón Back. Back y Start siguen andando.");
      Section(second ? "Teclas del primero" : "Teclas");
      DrawKeys(0);
      if (second) {
        Section("Teclas del segundo");
        DrawKeys(kSecondBase);
      }
    }
  }

  void DrawControls() {
    DrawTouch();
    // mk9-lauta (2026-12-23): mk9_release_check.h
    Section("Movimientos especiales");
    ToggleRow("mk9_release_check", "También al soltar el botón",
              "El juego prueba el movimiento dos veces: al apretar el botón y al soltarlo. Apagado, sólo cuenta apretar. Online cada uno "
              "juega con lo suyo, si los dos tienen esta versión o una más nueva.");
    DrawKeyboard();
    Section("Mandos");
    for (const controls::Device& d : controls::Devices()) {
      if (d.keyboard) continue;
      const ImVec2 at = ImGui::GetCursorScreenPos();
      const float size = U(17.0f), h = std::round(U(34.0f));
      ImDrawList* list = ImGui::GetWindowDrawList();
      const float w = Tag(list, ImVec2(at.x + U(14.0f), at.y + U(5.0f)), U(24.0f), d.player > 0 ? Tf("JUGADOR {}", d.player) : std::string(T("SIN LUGAR")),
                          d.player > 0 ? color::kGold : color::kFaint);
      Text(list, Face::kStrong, size, ImVec2(at.x + w + U(28.0f), at.y + U(6.0f)), color::kText, d.name);
      ImGui::Dummy(ImVec2(ImGui::GetContentRegionAvail().x, h));
    }
    if (const std::vector<controls::Device> all = controls::Devices();
        std::all_of(all.begin(), all.end(), [](const controls::Device& d) { return d.keyboard; })) {
      const ImVec2 at = ImGui::GetCursorScreenPos();
      const float w = ImGui::GetContentRegionAvail().x - U(20.0f);
      const float h = Paragraph(ImGui::GetWindowDrawList(), Face::kRegular, U(16.0f), ImVec2(at.x + U(14.0f), at.y + U(4.0f)), w, color::kMuted,
                                T("Ninguno. Los de Xbox, PlayStation y Switch Pro andan apenas se conectan; el primero que se conecta es el Jugador 1."));
      ImGui::Dummy(ImVec2(w, h + U(12.0f)));
    }
    DrawOption(kButtonIconsOption);
    ToggleRow("input_rumble", "Vibración del mando", "Qué golpe hace cada botón se cambia en el menú del juego: OPCIONES > MANDO (para las peleas online, acá abajo).");
    DrawOnlineButtons();
  }

  // mk9-lauta (2026-11-16): the buttons of the online fights (online_buttons.h): a session's game always plays with the
  // game's own, so the player's go here and this machine's pad is turned into the game's before it is sent.
  void DrawOnlineButtons() {
    Section("Botones en el online");
    const char* help = T("Las peleas online usan siempre los botones de fábrica del juego (cada una arranca con un perfil nuevo para que "
                         "sea igual de los dos lados). Elegí acá qué botón hace cada golpe: tu rival no se entera y no cambia nada para él.");
    online_buttons::Layout layout = online_buttons::Current();
    bool changed = false;
    std::vector<std::string> buttons;
    for (int b = 0; b < online_buttons::kButtonCount; ++b) buttons.push_back(T(online_buttons::ButtonLabel(online_buttons::Button(b))));
    for (int a = 0; a < online_buttons::kActionCount; ++a) {
      const online_buttons::Button current = layout[size_t(a)];
      int index = int(current);
      ImGui::PushID(a);
      Row("online_button", T(online_buttons::ActionLabel(a)), help, false, [&](const ImVec2& size) {
        if (!Selector("##button", buttons, &index, size)) return;
        const auto button = online_buttons::Button(index);
        // the move that had it takes this one's, as OPCIONES > MANDO does (no button does two moves)
        for (auto& other : layout) {
          if (other == button) other = current;
        }
        layout[size_t(a)] = button;
        changed = true;
      });
      ImGui::PopID();
    }
    if (layout != online_buttons::kGameLayout) {
      const char* label = T("Volver a los botones de fábrica");
      if (Button("##factory_buttons", label, ImVec2(ButtonWidth(label, U(38.0f)), std::round(U(38.0f))))) {
        layout = online_buttons::kGameLayout;
        changed = true;
      }
    }
    if (changed) {
      online_buttons::SetCurrent(layout);
      const std::string text = online_buttons::Encode(layout);
      Set({{"mk9_net_buttons", text}}, text.empty() ? std::string(T("Botones en el online: los de fábrica")) : Tf("Botones en el online: {}", text));
    }
  }

  // mk9-lauta (2026-11-22, issue #18): the actions of the table at base 0 (the keyboard's) or kSecondBase (the second
  // keyboard player's); capturing_ is base + the action's index.
  static constexpr int kSecondBase = 100;
  static const std::vector<controls::Action>& TableActions(int base) {
    return base == kSecondBase ? controls::SecondPlayerActions() : controls::Actions();
  }

  // The second keyboard player on or off: on, the first player's keys lose the ones the second's use (the arrows)
  void SetSecondPlayer(bool on) {
    StopCapture();
    std::vector<std::pair<std::string, std::string>> values{{"mnk_second_player", on ? "true" : "false"}};
    if (on) {
      std::vector<std::string> theirs;
      for (const controls::Action& a : controls::SecondPlayerActions()) theirs.push_back(rex::cvar::GetFlagByName(a.cvar));
      for (const controls::Action& a : controls::Actions()) {
        const std::string bind = rex::cvar::GetFlagByName(a.cvar);
        const std::string without = WithoutKeysOf(bind, theirs);
        if (without != bind) values.emplace_back(a.cvar, without);
      }
    }
    Set(values, T(on ? "Dos jugadores en el teclado" : "Un jugador en el teclado"));
  }

  void DrawKeys(int base) {
    const auto& actions = TableActions(base);
    for (int i = 0; i < int(actions.size()); ++i) {
      const controls::Action& a = actions[size_t(i)];
      const int id = base + i;
      ImGui::PushID(id);
      const std::string keys = controls::KeysLabel(rex::cvar::GetFlagByName(a.cvar));
      Row("key", T(a.label), T("Elegila y apretá la tecla nueva. Si la usaba otra acción, pasa a ésta."), false, [&](const ImVec2& size) {
        const bool waiting = capturing_ == id;
        if (Button("##key", waiting ? T("Apretá una tecla...") : keys.empty() ? T("(ninguna)") : keys.c_str(), size,
                   waiting ? ButtonKind::kPrimary : ButtonKind::kNormal)) {
          if (waiting) {
            StopCapture();
          } else {
            capturing_ = id;
            controls::CaptureNextKey(true);
          }
        }
      }, T(a.button), U(280.0f));
      ImGui::PopID();
    }
    if (base != 0) return;
    const char* label = T("Volver a las teclas de fábrica");
    ImGui::Dummy(ImVec2(0, U(4.0f)));
    if (!Button("##factory_keys", label, ImVec2(ButtonWidth(label, U(38.0f)), std::round(U(38.0f))))) return;
    StopCapture();
    std::vector<std::pair<std::string, std::string>> values;
    // with a second keyboard player, both to their own, the first's without the second's
    const bool second = rex::cvar::GetFlagByName("mnk_second_player") == "true";
    std::vector<std::string> theirs;
    if (second) {
      for (const controls::Action& a : controls::SecondPlayerActions()) {
        const std::string bind = BuiltInDefault(a.cvar);
        values.emplace_back(a.cvar, bind);
        theirs.push_back(bind);
      }
    }
    for (const controls::Action& a : actions) values.emplace_back(a.cvar, WithoutKeysOf(BuiltInDefault(a.cvar), theirs));
    Set(values, T("Teclas de fábrica"));
  }

  // The key pressed for the action waiting for one: it is that action's only key now, and no other action's.
  void TakeKey() {
    const int vk = controls::TakeCapturedKey();
    if (vk < 0) return;
    const int base = capturing_ >= kSecondBase ? kSecondBase : 0;
    const auto& actions = TableActions(base);
    const controls::Action& action = actions[size_t(capturing_ - base)];
    capturing_ = -1;
    const std::string name = controls::KeyName(vk);
    if (name.empty()) {
      Say(false, T("Esa tecla no se puede usar: elegí otra"));
      return;
    }
    std::vector<std::pair<std::string, std::string>> values{{action.cvar, name}};
    std::string moved;
    // mk9-lauta (2026-11-22, issue #18): from the other keyboard player's actions too, when there is one
    const bool second = rex::cvar::GetFlagByName("mnk_second_player") == "true";
    for (const int table : {0, kSecondBase}) {
      if (table == kSecondBase && !second) continue;
      for (const controls::Action& other : TableActions(table)) {
        if (&other == &action) continue;
        const std::string bind = rex::cvar::GetFlagByName(other.cvar);
        const std::string without = WithoutKey(bind, vk);
        if (without != bind) {
          values.emplace_back(other.cvar, without);
          moved = table == base ? std::string(T(other.label)) : Tf("{} del otro jugador", T(other.label));
        }
      }
    }
    Set(values, std::string(T(action.label)) + ": " + controls::KeysLabel(name) +
                    (moved.empty() ? std::string() : Tf(" (se la saqué a {})", moved)));
  }

  // --- the page: about ---------------------------------------------------------------------------------------------------

  // mk9-lauta: the version, the updater, the logs folder and the project's page; mk9-lauta (2026-11-11): the logo and
  // Lauta's networks.
  void DrawAbout() {
    const updater::Status st = updater::GetStatus();
    const float w = ImGui::GetContentRegionAvail().x, h = std::round(U(42.0f));
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float logo = std::min(w * 0.30f, U(300.0f)), logo_h = brand::LogoHeight(logo);
    brand::LogoAt(list, at, logo);
    const float x = at.x + logo + U(26.0f), room = w - logo - U(26.0f);
    ui::Words(list, ImVec2(x, at.y + U(6.0f)), "MK9 ONLINE  " + st.current, U(24.0f), kInkHeading);
#if defined(__ANDROID__)
    const char* about = T("Mortal Kombat Komplete Edition para Android, con online con rollback y crossplay con PC.");
#else
    const char* about = T("Mortal Kombat Komplete Edition para PC, con online con rollback. Hecho por y para la comunidad.");
#endif
    Paragraph(list, Face::kRegular, U(17.0f), ImVec2(x, at.y + U(44.0f)), room, color::kMuted, about);
    // mk9-lauta (2026-11-16, issue #8): third-party code running in the game, always in sight
    if (const std::vector<std::string> plugins = plugins::Loaded(); !plugins.empty()) {
      std::string names;
      for (const std::string& name : plugins) names += (names.empty() ? "" : ", ") + name;
      Paragraph(list, Face::kStrong, U(15.0f), ImVec2(x, at.y + U(72.0f)), room, color::kWarn,
                Tf("Plugins de código cargados (mk9_plugins en mk9.toml): {}", names));
    }
    ImGui::Dummy(ImVec2(w, std::max(logo_h, U(108.0f))));

    Heading(T("Actualizaciones"), w);
    if (mk9::platform::ByLauncher()) {
      ImGui::Dummy(ImVec2(w, Paragraph(list, Face::kRegular, U(16.0f), ImGui::GetCursorScreenPos(), w, color::kMuted,
                                       T("Abriste el juego con RecompLauncher, que instala las versiones nuevas: acá no "
                                         "hay nada que hacer."))));
    } else {
      DrawUpdates(st, w, h);
    }

    Heading(T("Si algo falla"), w);
    {
#if defined(__ANDROID__)
      const char* help = T("Tocá Mandar los logs (o el ícono MK9 logs) y mandalos al Discord con el modelo del celular.");
      const char* logs = T("Mandar los logs");
#else
      const char* help = T("La carpeta logs tiene lo que pasó: mandá el último mk9_*.log (y el crash_*.dmp de la misma hora si el "
                           "juego se cerró de golpe).");
      const char* logs = T("Abrir la carpeta de logs");
#endif
      const ImVec2 p = ImGui::GetCursorScreenPos();
      ImGui::Dummy(ImVec2(w, Paragraph(list, Face::kRegular, U(16.0f), p, w, color::kMuted, help)));
      if (Button("##logs", logs, ImVec2(ButtonWidth(logs, h), h))) updater::Open(updater::LogsFolder());
      ImGui::SameLine();
      if (Button("##issue", T("Reportar un problema"), ImVec2(ButtonWidth(T("Reportar un problema"), h), h))) {
        updater::Open("https://github.com/machinebreak/mk9-lauta/issues");
      }
      ImGui::SameLine();
      if (Button("##project", T("Página del proyecto"), ImVec2(ButtonWidth(T("Página del proyecto"), h), h))) {
        updater::Open("https://github.com/machinebreak/mk9-lauta");
      }
    }
    Heading(T("Comunidad y redes"), w);
    brand::SocialButtons(std::min(w, U(900.0f)), 3, std::round(U(38.0f)));
  }

  // The updater: whether it looks at the start, its button, and what the newer release brings.
  void DrawUpdates(const updater::Status& st, float w, float h) {
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float left = ImGui::GetCursorScreenPos().x;
    row_ = 0;
    ToggleRow("mk9_update_check", "Buscar una versión nueva al iniciar", "Avisa en el menú del juego cuando sale una.");
    ImGui::Dummy(ImVec2(0, U(4.0f)));
    const bool busy = st.phase == updater::Phase::kChecking || st.phase == updater::Phase::kDownloading;
    const char* label = st.phase == updater::Phase::kAvailable ? T("Actualizar ahora")
#if defined(__ANDROID__)
                        : st.phase == updater::Phase::kReady ? T("Instalar ahora")
#else
                        : st.phase == updater::Phase::kReady ? T("Reiniciar ahora")
#endif
                                                             : T("Buscar ahora");
    const bool wanted = st.phase == updater::Phase::kAvailable || st.phase == updater::Phase::kReady;
    if (Button("##update", label, ImVec2(std::max(U(220.0f), ButtonWidth(label, h, ButtonKind::kPrimary)), h),
               wanted ? ButtonKind::kPrimary : ButtonKind::kNormal, !busy)) {
      if (st.phase == updater::Phase::kAvailable) updater::Download();
      else if (st.phase == updater::Phase::kReady) updater::InstallAndRestart();
      else updater::CheckNow();
    }
    const ImVec2 note(ImGui::GetItemRectMax().x + U(16.0f), ImGui::GetItemRectMin().y);
    if (!st.message.empty()) {
      Text(list, Face::kRegular, U(16.0f), ImVec2(note.x, note.y + U(11.0f)), color::kMuted, st.message, left + w - note.x);
    }
    if (st.phase == updater::Phase::kDownloading) {
      const ImVec2 bar = ImGui::GetCursorScreenPos();
      const float t = std::round(U(9.0f));
      Progress(list, bar, ImVec2(bar.x + w, bar.y + t), float(st.progress));
      ImGui::Dummy(ImVec2(w, t));
    }
    // what the newer release brings (its page's own text)
    if (!st.notes.empty() && !st.latest.empty() && st.phase != updater::Phase::kUpToDate && st.phase != updater::Phase::kChecking) {
      Heading(Tf("Novedades de la {}", st.latest).c_str(), w);
      DrawNotes(st.notes, w);
    }
  }

  // A release's notes, as plain as they come: titles, points and paragraphs, with the marks of links and bold taken off.
  void DrawNotes(const std::string& notes, float w) {
    ImDrawList* list = ImGui::GetWindowDrawList();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, U(5.0f)));
    for (size_t at = 0; at < notes.size();) {
      const size_t end = std::min(notes.find('\n', at), notes.size());
      std::string line = notes.substr(at, end - at), plain;
      at = end + 1;
      size_t from = line.find_first_not_of(" \t\r");
      if (from == std::string::npos) continue;
      const bool title = line[from] == '#', point = !title && (line[from] == '-' || line[from] == '*') && line.compare(from, 2, "**");
      if (title) from = line.find_first_not_of("# ", from);
      else if (point) from = line.find_first_not_of("-* ", from);
      for (size_t i = std::min(from, line.size()); i < line.size(); ++i) {
        const char c = line[i];
        if (c == '*' || c == '`' || c == '\r' || c == '[') continue;
        if (c == ']' && i + 1 < line.size() && line[i + 1] == '(') {  // [text](address): the text
          i = std::min(line.find(')', i), line.size());
          continue;
        }
        if (c != ']') plain.push_back(c);
      }
      if (plain.empty()) continue;
      const float size = U(title ? 18.0f : 16.0f), in = point ? U(16.0f) : 0.0f;
      const Face face = title ? Face::kStrong : Face::kRegular;
      const ImVec2 p = ImGui::GetCursorScreenPos();
      if (point) list->AddCircleFilled(ImVec2(p.x + U(5.0f), p.y + size * 0.62f), std::max(1.5f, U(2.2f)), color::kGoldDim);
      const float h = Paragraph(list, face, size, ImVec2(p.x + in, p.y), std::min(w, U(1000.0f)) - in, title ? color::kGold : color::kMuted, plain);
      ImGui::Dummy(ImVec2(w, h));
    }
    ImGui::PopStyleVar();
    ImGui::Dummy(ImVec2(0, U(6.0f)));
  }

  // The frames a second, top left: the shown ones, and the game's when they differ (the performance mode).
  void DrawFps() {
    const uint32_t game = g_mk9_fps_game.load(std::memory_order_relaxed);
    const uint32_t shown = g_mk9_fps_shown.load(std::memory_order_relaxed);
    ImDrawList* list = ImGui::GetBackgroundDrawList();
    const std::string text = shown + 2 < game ? Tf("{} FPS (juego a {})", shown, game) : fmt::format("{} FPS", shown);
    const float size = U(15.0f), w = TextWidth(Face::kStrong, size, text), h = U(24.0f);
    ImVec2 at(U(8.0f), U(6.0f));
    // (a phone: past the camera and the menu's button)
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    float right = 0;
    ScreenEdges(screen, &at.x, &right);
    if (mk9::touch::Visible()) {
      right = screen.x;
      mk9::touch::ClearBand(at.y, at.y + h, &at.x, &right);
    }
    const ImU32 dark = IM_COL32(6, 3, 3, 170);
    list->AddRectFilledMultiColor(at, ImVec2(at.x + w + U(44.0f), at.y + h), dark, Fade(dark, 0), Fade(dark, 0), dark);
    Text(list, Face::kStrong, size, ImVec2(at.x + U(8.0f), at.y + (h - size * 1.24f) * 0.5f), game >= 58 ? color::kGood : color::kWarn, text, 0, true);
  }

  // mk9-lauta (2026-11-15): tests (mk9_options_test_cycle_s): F2's choices one after another, each through Set as its
  // click goes: every choice of every graphics and display option (not the API nor the language, which only write
  // mk9.toml for the next start), then each quality preset, round after round. The Linux players' "it crashes when I
  // change a setting" is this, unattended.
  void TestCycle() {
    const double every = REXCVAR_GET(mk9_options_test_cycle_s);
    if (!(every > 0.0)) return;
    const auto now = std::chrono::steady_clock::now();
    const auto step = std::chrono::milliseconds(int64_t(every * 1000.0));
    if (test_next_ == std::chrono::steady_clock::time_point{}) test_next_ = now + step;
    if (now < test_next_) return;
    test_next_ = now + step;
    std::vector<const Option*> options;
    for (const Option& o : GraphicsOptions()) options.push_back(&o);
    for (const auto* list : {&DisplayOptions(), &GameOptions()}) {
      for (const Option& o : *list) {
        if (std::string_view(o.key) != "renut_gpu_backend" && std::string_view(o.key) != "user_language") options.push_back(&o);
      }
    }
    const size_t presets = Presets().size();
    const size_t total = options.size() + presets;
    for (size_t tries = 0; tries < total; ++tries) {
      const size_t at = test_option_ % total;
      if (at >= options.size()) {  // a preset's button
        const Preset& p = Presets()[at - options.size()];
        ++test_option_;
        test_choice_ = 0;
        REXLOG_INFO("[options] test {}: the preset \"{}\"", ++test_steps_, p.label);
        Apply(p);
        return;
      }
      const Option& o = *options[at];
      if (!rex::cvar::GetFlagInfo(o.key) || test_choice_ >= o.choices.size()) {
        ++test_option_;
        test_choice_ = 0;
        continue;
      }
      const Choice& c = o.choices[test_choice_++];
      if (test_choice_ >= o.choices.size()) {
        ++test_option_;
        test_choice_ = 0;
      }
      REXLOG_INFO("[options] test {}: {} = {}", ++test_steps_, o.key, c.value);
      Set({{o.key, c.value}}, o.label);
      return;
    }
  }

  void Apply(const Preset& p) {
    std::vector<std::pair<std::string, std::string>> values;
    for (const auto& [key, value] : p.values) values.emplace_back(key, value);
    Set(values, Tf("Calidad {}", T(p.label)));
  }

  // The value shown: one kept for the next start (an option read only then), else the one in use.
  std::string Current(const char* key) const {
    if (auto it = pending_.find(key); it != pending_.end()) return it->second;
    return rex::cvar::GetFlagByName(key);
  }

  void Say(bool ok, const std::string& text) {
    note_ok_ = ok;
    note_ = text;
    note_at_ = ImGui::GetTime();
  }

  // Applied now where the option allows it (else kept for the next start), and written to mk9.toml.
  void Set(const std::vector<std::pair<std::string, std::string>>& values, const std::string& what) {
    bool later = false;
    for (const auto& [key, value] : values) {
      if (rex::cvar::SetFlagByName(key, value)) {
        pending_.erase(key);
      } else {
        pending_[key] = value;
        later = true;
      }
      for (const auto* list : {&GraphicsOptions(), &DisplayOptions(), &GameOptions()}) {
        for (const Option& o : *list) later |= o.restart && key == o.key;
      }
      later |= key == "renut_gpu_adapter" || key == "monitor" || key == "window_width";
      later |= key == kButtonIconsOption.key || key == "mk9_vita_costumes" || key == "mk9_graphics_config";
      // mk9-lauta (2026-11-17): F1, F2 and the other windows change language at once (the game, at its next start)
      if (key == "user_language") i18n::FollowGame(value.c_str());
    }
    restart_ |= later;
    const bool saved = SaveToConfig(values);
    Say(saved, !saved ? std::string(T("No se pudo guardar en mk9.toml")) : what);
    REXLOG_INFO("[options] {}{} ({})", what, later ? " (next start)" : "",
                saved ? "saved to mk9.toml" : "could not save mk9.toml");
  }

  int tab_ = 0, row_ = 0;
  // mk9_options_test_cycle_s: the next test step's time, option and choice
  std::chrono::steady_clock::time_point test_next_{};
  size_t test_option_ = 0, test_choice_ = 0, test_steps_ = 0;
  int capturing_ = -1;  // the action waiting for its key (Controles), -1: none
  ImGuiID focused_ = 0;  // the row the controller is on
  std::string help_, help_label_, note_;
  bool note_ok_ = true, restart_ = false;  // restart_: something chosen waits for the game to open again
  double note_at_ = -1e9;
  std::map<std::string, std::string> pending_;
};

Options* g_options = nullptr;

}  // namespace

void Install() {
  static std::once_flag once;
  std::call_once(once, [] {
    static Options options;
    g_options = &options;
    renut::gpu::overlay::AddDialog(&options);
  });
}

void OpenSupport() { ui::hub::Open(ui::hub::Page::kSupport); }

void DrawPage(ui::hub::Page page) {
  if (g_options) g_options->DrawPage(page);
}
bool Capturing() { return g_options && g_options->capturing(); }
void StopCapture() {
  if (g_options) g_options->StopCapture();
}

}  // namespace mk9::options_ui
