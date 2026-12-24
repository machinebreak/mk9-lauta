// The preview's scenes (preview.h).

#include "preview.h"

#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include <SDL3/SDL.h>
#include <fmt/format.h>

#include "imgui.h"

#include "first_run_ui.h"
#include "mk9_brand.h"
#include "mk9_frame_data.h"
#include "mk9_input_display.h"
#include "mk9_practice_record.h"
#include "mk9_touch.h"
#include "mocks.h"
#include "online/i18n.h"
#include "online/online_ui.h"
#include "options_ui.h"
#include "renut_engine/gpu/overlay/overlay_ui.h"
#include "ui/hub.h"
#include "ui/mk_art.h"
#include "ui/mk_style.h"
#include "ui/notices.h"
#include "ui/start_screens.h"

namespace {

using namespace mk9::ui;

// Every widget and ink in one picture.
const preview::Add kit("kit", [] {
  ApplyStyle();
  ImGui::GetStyle().FontScaleMain = Units();
  const ImGuiIO& io = ImGui::GetIO();
  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(io.DisplaySize);
  ImGui::Begin("##kit", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground);
  ImDrawList* list = ImGui::GetWindowDrawList();
  list->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, 120));
  float y = U(40);
  Words(list, ImVec2(U(60), y), "1 JUGADOR", U(48), kInkTitle);
  const char* items[] = {"KOMBATE", "MODO HISTORIA", "TORRE DE LOS RETOS", "ENTRENAMIENTO", "OPCIONES"};
  y += U(80);
  for (int i = 0; i < 5; ++i) {
    ImGui::SetCursorScreenPos(ImVec2(U(40), y));
    MenuItem(items[i], items[i], i == 0, U(420), U(62), i == 3);
    y += U(62);
  }
  Words(list, ImVec2(U(60), y + U(20)), "Seleccionar: ñandú, ¿PINGÜINO? ÁÉÍÓÚ Ñ", U(20), kInkPrompt);
  Words(list, ImVec2(U(60), y + U(60)), "Игрок 1 (Barlow)", U(20), kInkHeading);
  // panels
  const ImVec2 a(U(560), U(40)), b(U(1040), U(200));
  OrnateFrame(list, a, b);
  DrawBust(list, "Scorpion", ImVec2(U(950), U(196)), U(150), true);
  DrawFace(list, "Kung Lao", ImVec2(U(590), U(70)), U(90));
  const ImVec2 c(U(560), U(240)), d(U(1040), U(620));
  Panel(list, c, d);
  ImGui::SetCursorScreenPos(ImVec2(c.x + U(24), c.y + U(20)));
  ImGui::BeginChild("##panel", ImVec2(d.x - c.x - U(48), d.y - c.y - U(40)));
  Heading("Salas abiertas", ImGui::GetContentRegionAvail().x, "(3)");
  static int tab = 0;
  Tabs("tabs", {"Gráficos", "Pantalla", "Controles", "Online"}, &tab, ImGui::GetContentRegionAvail().x);
  ImGui::Dummy(ImVec2(0, U(6)));
  Button("primary", "Estoy listo", ImVec2(U(200), U(52)), ButtonKind::kPrimary);
  ImGui::SameLine();
  Button("normal", "Crear sala", ImVec2(U(200), U(52)));
  Button("danger", "Salir de la sala", ImVec2(U(200), U(44)), ButtonKind::kDanger);
  ImGui::SameLine();
  Button("quiet", "Copiar código", ImVec2(U(200), U(44)), ButtonKind::kQuiet);
  static int value = 1;
  Selector("sel", {"480p", "720p (la de la consola)", "1080p"}, &value, ImVec2(U(300), U(40)));
  static bool on = true, off = false;
  Switch("s1", &on, ImVec2(U(120), U(36)));
  ImGui::SameLine();
  Switch("s2", &off, ImVec2(U(120), U(36)));
  static char text[64] = "";
  Field("field", "Código de la sala", text, sizeof(text), U(240));
  ImGui::EndChild();
  // small pieces
  Signal(list, ImVec2(U(1100), U(60)), U(24), 4);
  Signal(list, ImVec2(U(1150), U(60)), U(24), 2);
  Tag(list, ImVec2(U(1200), U(58)), U(24), "2 CONTRA 2", color::kGold);
  Tag(list, ImVec2(U(1330), U(58)), U(24), "JUGANDO", color::kGood, true);
  Prompt(list, ImVec2(U(1100), U(110)), U(34), Art::kPadA, "Enter", "Elegir");
  Prompt(list, ImVec2(U(1300), U(110)), U(34), Art::kPadB, "Esc", "Volver");
  Working(list, ImVec2(U(1160), U(220)), U(110));
  float x = U(1100);
  for (const Art art : {Art::kPadA, Art::kPadB, Art::kPadX, Art::kPadY, Art::kPadLB, Art::kPadRB, Art::kPadLT, Art::kPadRT,
                        Art::kPadStart, Art::kPadBack, Art::kPadUp, Art::kBadgeVs, Art::kBadgeCrown, Art::kBadgeKing,
                        Art::kBadgeReady, Art::kCheck}) {
    if (const Sprite s = Get(art, U(40))) {
      const float w = U(40) * s.size.x / s.size.y;
      list->AddImage(s.texture, ImVec2(x, U(300)), ImVec2(x + w, U(340)));
      x += w + U(6);
    }
  }
  const char* fighters[] = {"Scorpion", "Sub-Zero", "Raiden", "Kung Lao", "Liu Kang", "Johnny Cage", "Sonya", "Jax",
                            "Kitana", "Mileena", "Jade", "Reptile", "Ermac", "Noob Saibot", "Smoke", "Sektor", "Cyrax",
                            "Cyberzero", "Kano", "Stryker", "Nightwolf", "Kabal", "Baraka", "Sheeva", "Sindel", "Quan Chi",
                            "Shang Tsung", "Skarlet", "Kenshi", "Rain", "Freddy Krueger", "Kratos", "Goro", "Kintaro",
                            "Shao Kahn"};
  for (int i = 0; i < 35; ++i) {
    const ImVec2 at(U(1100) + float(i % 12) * U(66), U(360) + float(i / 12) * U(66));
    list->AddRectFilled(at, ImVec2(at.x + U(60), at.y + U(60)), IM_COL32(60, 16, 10, 255));
    if (!DrawFace(list, fighters[i], at, U(60))) list->AddText(at, IM_COL32_WHITE, fighters[i]);
    list->AddRect(at, ImVec2(at.x + U(60), at.y + U(60)), color::kGoldDim);
  }
  const char* stages[] = {"pit", "kahnscoliseum", "courtyard", "temple", "hell", "graveyard"};
  for (int i = 0; i < 6; ++i) {
    const ImVec2 at(U(1100) + float(i) * U(130), U(580));
    DrawStage(list, stages[i], at, ImVec2(at.x + U(120), at.y + U(120)));
  }
  float iy = U(740);
  for (const Ink* ink : {&kInkTitle, &kInkHeading, &kInkButton, &kInkPrompt, &kInkGood, &kInkBad, &kInkFaint, &kInkItem,
                         &kInkItemChosen}) {
    Words(list, ImVec2(U(1100), iy), "GANASTE 12 - 5", U(24), *ink);
    Words(list, ImVec2(U(1420), iy), "Sala de Lauta", U(14), *ink);
    iy += U(36);
  }
  ImGui::End();
});

// Every piece of the game's art, on grey, at its own size (or 3 times), with its number and size.
const preview::Add art("art", [] {
  const ImGuiIO& io = ImGui::GetIO();
  ImDrawList* list = ImGui::GetBackgroundDrawList();
  list->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(70, 76, 84, 255));
  float x = 10, y = 30, row = 0;
  for (int i = 0; i < int(Art::kCount); ++i) {
    const Sprite s = Get(Art(i));
    if (!s) continue;
    const float k = s.size.x < 80 ? 2.0f : s.size.x > 500 ? 500.0f / s.size.x : 1.0f, w = s.size.x * k, h = s.size.y * k;
    if (x + w > io.DisplaySize.x - 10) {
      x = 10;
      y += row + 34;
      row = 0;
    }
    list->AddRect(ImVec2(x - 1, y - 1), ImVec2(x + w + 1, y + h + 1), IM_COL32(0, 255, 255, 90));
    Draw(list, Art(i), ImVec2(x, y), ImVec2(x + w, y + h));
    const std::string name = std::to_string(i) + " " + std::to_string(int(s.size.x)) + "x" + std::to_string(int(s.size.y));
    list->AddText(ImVec2(x, y - 22), IM_COL32_WHITE, name.c_str());
    x += std::max(w, 90.0f) + 12;
    row = std::max(row, h);
  }
});

// --- the menu and what is drawn over the game, by the screens' own code ---

// The screens installed once, in the game's order (mk9_capture.cpp), and drawn as the overlay does each frame.
void Frame() {
  static const bool once = [] {
    mk9::i18n::FollowGame(preview::g_options.language.c_str());
    preview::Set("mk9_online_country", "AR");
    preview::Set("user_language", preview::g_options.language.c_str());
    if (preview::g_options.scene.rfind("first_", 0) == 0) preview::Set("mk9_first_run_done", "false");
    preview::Set("mk9_touch_controls", "on");  // (the scenes without a phone turn them off)
    mk9::brand::Install();
    mk9::touch::Install();
    mk9::first_run_ui::Install();
    mk9::online_ui::Install();
    mk9::options_ui::Install();
    hub::Install();
    mk9::input_display::Install();
    mk9::frame_data::Install();
    mk9::practice_record::Install();
    notices::Install();
    return true;
  }();
  (void)once;
  for (renut::gpu::overlay::Dialog* d : preview::Dialogs()) d->Draw();
}

// A scene: its world once, then a frame of every screen. page: the menu opens on it; then: what happens after the first
// frame (a message comes, a key is pressed).
struct Shown {
  Shown(const char* name, std::function<void()> world, int page = -1, std::function<void()> then = nullptr,
        std::function<void()> each = nullptr) {
    preview::Scenes()[name] = [name, world, page, then, each] {
      static std::string current;
      static int leaving = 0;
      static bool fresh = false;
      if (current != name) {
        leaving = current.empty() ? 0 : 12;  // the scene before closes first, a frame at a time
        current = name;
        fresh = true;
        hub::Close();
      }
      if (leaving > 0) {
        --leaving;
        Frame();
        return;
      }
      if (fresh) {
        fresh = false;
        world();
        Frame();  // (the first one installs the screens)
        preview::Set("mk9_touch_controls", preview::g_world.touch ? "on" : "off");
        Frame();
        if (page >= 0) hub::Open(hub::Page(page));
        if (then) then();
      }
      if (each) each();
      Frame();
    };
  }
};
void Comes(const char* name, const char* text) { preview::g_world.room.chat.push_back({name, text, !*name}); }
constexpr int P(hub::Page page) { return int(page); }

const Shown play("play", [] { preview::Usual(); }, P(hub::Page::kPlay));
const Shown play_empty("play_empty", [] { preview::Usual(); preview::g_world.lobby.rooms.clear(); }, P(hub::Page::kPlay));
const Shown play_offline("play_offline", [] {
  preview::Usual();
  preview::g_world.lobby.link = mk9::lobby::Link::kRetrying;
  preview::g_world.lobby.link_error = "dns";
  preview::g_world.lobby.rooms.clear();
}, P(hub::Page::kPlay));
const Shown searching("searching", [] {
  preview::Usual();
  preview::g_world.room.phase = mk9::room::Phase::kSearching;
}, P(hub::Page::kPlay));
const Shown no_name("no_name", [] {
  preview::Usual();
  preview::g_world.name.clear();
}, P(hub::Page::kPlay));
const Shown room_alone("room_alone", [] {
  preview::Usual();
  preview::Together();
  preview::g_world.room.phase = mk9::room::Phase::kHosting;
  preview::g_world.room.other.clear();
  preview::g_world.room.chat.resize(1);
}, P(hub::Page::kRoom));
const Shown room_two("room", [] { preview::Usual(); preview::Together(); }, P(hub::Page::kRoom));
const Shown room_differs("room_differs", [] {
  preview::Usual();
  preview::Together();
  mk9::room::State& r = preview::g_world.room;
  r.content_differs = true;
  r.content_why = fmt::format(fmt::runtime(mk9::i18n::T("{} todavía no tiene a Kratos (se le descarga solo): cuando le termine, tiene que "
                                                        "reiniciar el juego para pelear online con vos.")),
                              r.other);
}, P(hub::Page::kRoom));
const Shown room_four("room_four", [] { preview::Usual(); preview::Four(false); }, P(hub::Page::kRoom));
const Shown room_koth("room_koth", [] { preview::Usual(); preview::Four(true); }, P(hub::Page::kRoom));
const Shown chat("chat", [] { preview::Usual(); preview::g_world.blocked = {"Spammer22"}; }, P(hub::Page::kChat));
const Shown profile("profile", [] { preview::Usual(); }, P(hub::Page::kProfile));
const Shown profile_new("profile_new", [] {
  preview::Usual();
  preview::g_world.totals = {};
  preview::g_world.matches.clear();
}, P(hub::Page::kProfile));
const Shown replays("replays", [] { preview::Usual(); }, P(hub::Page::kReplays));
const Shown options("options", [] { preview::Usual(); }, P(hub::Page::kOptions));
const Shown about("about", [] { preview::Usual(); }, P(hub::Page::kAbout));
const Shown support("support", [] { preview::Usual(); }, P(hub::Page::kSupport));
const Shown drawer("drawer", [] { preview::Usual(); preview::Together(); preview::Session(); }, P(hub::Page::kRoom));
const Shown drawer_koth("drawer_koth", [] { preview::Usual(); preview::Four(true); preview::Session(); }, P(hub::Page::kRoom));

// another player's, over the menu (the online's own test opens it after 8 s)
const Shown profile_other("profile_other", [] {
  preview::Usual();
  preview::Set("mk9_online_test_profile", "SubZeroMX");
}, P(hub::Page::kChat), [] { std::this_thread::sleep_for(std::chrono::milliseconds(8200)); });

// the game's own menu, with what goes over it
void Menu() {
  preview::Usual();
  preview::g_world.game_state = 3;
}
void Update(mk9::updater::Phase phase, const char* message = "") {
  mk9::updater::Status& u = preview::g_world.updater;
  u.phase = phase;
  u.message = message;
  u.latest = "1.5.0";
  u.page = "https://github.com";
  u.notes = "## MK9 By Lauta 1.5.0\n\n- Los menus de F1 y F2, de nuevo.\n- El chat en la pelea.";
  u.installable = true;
}
const Shown menu("menu", [] { Menu(); });
const Shown menu_new("menu_new", [] {
  Menu();
  preview::g_world.totals = {};
  preview::g_world.matches.clear();
});
const Shown menu_update("menu_update", [] { Menu(); Update(mk9::updater::Phase::kAvailable); });
const Shown menu_download("menu_download", [] {
  Menu();
  Update(mk9::updater::Phase::kDownloading);
  preview::g_world.updater.progress = 0.45;
  preview::g_world.fetch.downloading = true;
  preview::g_world.fetch.progress = 0.62f;
});
const Shown menu_ready("menu_ready", [] {
  Menu();
  Update(mk9::updater::Phase::kReady);
  preview::g_world.fetch.ready = true;
});
const Shown menu_swapped("menu_swapped", [] {
  Menu();
  Update(mk9::updater::Phase::kAvailable, "Hay una version nueva, pero sin el archivo firmado: bajala a mano.");
  preview::g_world.updater.installable = false;
  preview::g_world.swapped = "El juego no pudo arrancar con Vulkan en esta PC: volvio a DirectX 12, que si anda. Si queres probar de nuevo, esta en F2 > Sistema > API grafica.";
});
const Shown menu_closed("menu_closed", [] {
  Menu();
  preview::g_world.touch = true;
  preview::g_world.closed = mk9::i18n::T("Fue la última vez que jugaste. Si mandás los logs al Discord con el modelo del celular, se puede ver qué pasó.");
});
const Shown preparing("preparing", [] { preview::Usual(); preview::g_world.preparing = {412, 173, 3.0f, 15.0f}; });
const Shown menu_searching("menu_searching", [] { Menu(); preview::g_world.room.phase = mk9::room::Phase::kSearching; });
const Shown menu_touch("menu_touch", [] { Menu(); preview::g_world.touch = true; });
const Shown menu_touch_download("menu_touch_download", [] {
  Menu();
  preview::g_world.touch = true;
  preview::g_world.fetch.downloading = true;
  preview::g_world.fetch.progress = 0.62f;
});
const Shown menu_touch_update("menu_touch_update", [] {
  Menu();
  Update(mk9::updater::Phase::kAvailable);
  preview::g_world.touch = true;
});
const Shown play_update("play_update", [] { Menu(); Update(mk9::updater::Phase::kAvailable); }, P(hub::Page::kPlay));
const Shown about_update("about_update", [] { Menu(); Update(mk9::updater::Phase::kAvailable, "Hay una version nueva: v1.5.0."); }, P(hub::Page::kAbout));

// The first start's steps, one a run: on to each with Enter, a name typed on the way.
void FirstRun(int step) {
  static int frame = 0, at = 0;
  ImGuiIO& io = ImGui::GetIO();
  ++frame;
  static bool typed = false;
  if (frame % 8 == 4 && at == 2 && !typed) {
    typed = true;
    io.AddInputCharactersUTF8("Lauta");
  }
  if (frame % 8 == 6 && at < step) {
    io.AddKeyEvent(ImGuiKey_Enter, true);
    ++at;
  }
  if (frame % 8 == 0) io.AddKeyEvent(ImGuiKey_Enter, false);
}
const Shown first_welcome("first_welcome", [] { Menu(); }, -1, nullptr, [] { FirstRun(0); });
const Shown first_language("first_language", [] { Menu(); }, -1, nullptr, [] { FirstRun(1); });
const Shown first_name("first_name", [] { Menu(); }, -1, nullptr, [] { FirstRun(2); });
const Shown first_quality("first_quality", [] { Menu(); }, -1, nullptr, [] { FirstRun(3); });
const Shown first_pad("first_pad", [] { Menu(); }, -1, [] {
  ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_HasGamepad;
}, [] {
  FirstRun(4);
  static int n = 0;
  if (++n > 44) ImGui::GetIO().AddKeyEvent(ImGuiKey_GamepadFaceLeft, true);
  if (n > 46) ImGui::GetIO().AddKeyEvent(ImGuiKey_GamepadDpadRight, true);
});
const Shown first_done("first_done", [] { Menu(); }, -1, nullptr, [] { FirstRun(5); });

// A phone's pages before the game, where neither the overlay nor the game's art are (--scale: the phone's density).
void Start(const std::function<void(const StartScreen&)>& draw) {
  mk9::i18n::FollowGame(preview::g_options.language.c_str());
  ApplyStyle();
  const ImGuiIO& io = ImGui::GetIO();
  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(io.DisplaySize);
  ImGui::Begin("##small_window", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
  draw({preview::g_options.scale, ImVec4(io.DisplaySize.x * 0.036f, 0, 0, 0)});  // (a camera's hole at the left)
  ImGui::End();
}
Installing Phone(const char* gpu, int gigabytes, double free) {
  Installing s;
  s.gpu = gpu;
  s.memory = (uint64_t(gigabytes) << 30) - (300ull << 20);
  s.free_known = true;
  s.free = uint64_t(free * 1e9);
  s.needed = 7529796391;
  return s;
}
const preview::Add install("install", [] { Start([](const StartScreen& on) { DrawInstalling(Phone("Mali-G57 MC2", 6, 23.4), false, on); }); });
const preview::Add install_poor("install_poor", [] { Start([](const StartScreen& on) { DrawInstalling(Phone("Adreno (TM) 610", 3, 4.2), false, on); }); });
const preview::Add install_stopped("install_stopped", [] {
  Start([](const StartScreen& on) {
    Installing s = Phone("Adreno (TM) 740", 12, 61);
    s.status = mk9::i18n::T("no es la versión que usa mk9-lauta (Mortal Kombat Komplete Edition de Xbox 360, la europea: En, Fr, De, Es, It, Pt).");
    DrawInstalling(s, false, on);
  });
});
const preview::Add install_cannot("install_cannot", [] {
  Start([](const StartScreen& on) {
    Installing s = Phone("PowerVR Rogue GE8320", 4, 30);
    s.gpu_cannot = true;
    DrawInstalling(s, true, on);
  });
});
const preview::Add install_copy("install_copy", [] {
  Start([](const StartScreen& on) {
    Installing s = Phone("Mali-G57 MC2", 6, 20);
    s.running = true;
    s.total = 7261360935;
    s.done = 3120000000;
    s.status = "Asset/CHAR_Scorpion_A_SCRIPTASSETS.xxx";
    DrawInstalling(s, false, on);
  });
});
const preview::Add install_done("install_done", [] {
  Start([](const StartScreen& on) {
    Installing s = Phone("Mali-G57 MC2", 6, 16);
    s.finished = true;
    s.total = s.done = 7261360935;
    DrawInstalling(s, false, on);
  });
});
const preview::Add install_download("install_download", [] {
  Start([](const StartScreen& on) {
    DrawDownloading({mk9::i18n::T("Descargando a Kratos"),
                     mk9::i18n::T("Kratos se suma al juego (una sola vez, unos 96 MB). Cuando termine, el juego arranca con él, listo "
                                  "para jugar online con los que también lo tienen."),
                     "41 de 96 MB", mk9::i18n::T("Si cerrás el juego, la descarga sigue la próxima vez que lo abras."), 0.43f},
                    on);
  });
});

// over a fight
const Shown fight("fight", [] { preview::Usual(); preview::Together(); preview::Session(); });
const Shown fight_chat("fight_chat", [] { preview::Usual(); preview::Together(); preview::Session(); }, -1, [] {
  Comes("SubZeroMX", "qué buen combo ese, me agarraste dormido");
  Comes("Lauta", "jaja venía entrenándolo toda la semana");
  Comes("SubZeroMX", "otra?");
});
const Shown fight_write("fight_write", [] { preview::Usual(); preview::Together(); preview::Session(); }, -1, [] {
  Comes("SubZeroMX", "otra?");
  ImGui::GetIO().AddKeyEvent(ImGuiKey_T, true);
});
const Shown fight_phrases("fight_phrases", [] { preview::Usual(); preview::Together(); preview::Session(); }, -1, [] {
  ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_HasGamepad;
  ImGui::GetIO().AddKeyEvent(ImGuiKey_GamepadBack, true);
});
const Shown fight_focus("fight_focus", [] {
  preview::Usual();
  preview::Together();
  preview::Session();
  preview::Set("mnk_mode", "true");
  preview::g_world.in_front = false;
});
const Shown fight_koth("fight_koth", [] { preview::Usual(); preview::Four(true); preview::Session(); });
const Shown select("select", [] { preview::Usual(); preview::Together(); preview::Session(false); });
const Shown fight_bad("fight_bad", [] {
  preview::Usual();
  preview::Together();
  preview::Session();
  preview::g_world.session.loss_pct = 6;
  preview::g_world.session.jitter_ms = 48;
  preview::g_world.session.rtt_ms = 240;
});
const Shown fight_silent("fight_silent", [] {
  preview::Usual();
  preview::Together();
  preview::Session();
  preview::g_world.session.silent_s = 14;
  preview::g_world.session.timeout_s = 30;
});
// Practice
void Combo() {
  preview::Set("mk9_input_display", "true");
  preview::Practice();
  for (const uint16_t pad : {0x0008, 0x0000, 0x4000, 0x8000, 0x0002, 0x0006, 0x2000, 0x0000, 0x0008, 0x000A, 0x5000}) {
    preview::Frames(7 + pad % 11, pad);
  }
  preview::Frames(24, 0x0002, 255);
  preview::Attack(10, false, 3, 14);
}
const Shown practice("practice", [] { preview::Usual(); Combo(); });
const Shown practice_block("practice_block", [] {
  preview::Usual();
  Combo();
  preview::Attack(15, true, -11, 20);
  preview::Set("mk9_practice_panel", "full");
});
const Shown practice_whiff("practice_whiff", [] {
  preview::Usual();
  preview::Set("mk9_practice_panel", "compact");
  preview::Practice();
  auto& a = preview::g_world.fighters[0];
  a.move = 77;
  a.action = 0x5200;
  a.attack = 1;
  preview::Frames(9);
  a.attack = 3;
  preview::Frames(12);
  a.action = 0;
  a.move = ~0u;
  preview::Frames(3);
});
// (the recorder goes as the game's frames do; the dummy stands still: not HUMANA)
const Shown practice_record("practice_record", [] { preview::Usual(); preview::Practice(); }, -1, [] {
  ImGui::GetIO().AddKeyEvent(ImGuiKey_F5, true);
}, [] { preview::Frames(20, 0x4000); });
const Shown practice_play("practice_play", [] { preview::Usual(); preview::Practice(); }, -1, nullptr, [] {
  static int n = 0;
  preview::g_world.fighters[1].action = 0x2000;
  ++n;
  if (n == 2 || n == 12) ImGui::GetIO().AddKeyEvent(ImGuiKey_F5, true);
  if (n == 4 || n == 14) ImGui::GetIO().AddKeyEvent(ImGuiKey_F5, false);
  if (n == 15) ImGui::GetIO().AddKeyEvent(ImGuiKey_F6, true);
  if (n == 16) ImGui::GetIO().AddKeyEvent(ImGuiKey_F7, true);
  preview::Frames(n < 14 ? 20 : 12, 0x4000);
});
const Shown practice_pad("practice_pad", [] {
  preview::Usual();
  preview::Set("mk9_practice_panel", "full");
  preview::Practice();
}, -1, [] {
  ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_HasGamepad;
  ImGui::GetIO().AddKeyEvent(ImGuiKey_GamepadStart, true);
}, [] { preview::Frames(1); });
const Shown fight_touch("fight_touch", [] {
  preview::Usual();
  preview::Together();
  preview::Session();
  preview::g_world.touch = true;
}, -1, [] {
  Comes("SubZeroMX", "otra?");
  preview::Finger(SDL_EVENT_FINGER_DOWN, 1, 0.17f, 0.76f);
  preview::Finger(SDL_EVENT_FINGER_DOWN, 2, 0.82f, 0.56f);
});
const Shown fight_touch_write("fight_touch_write", [] {
  preview::Usual();
  preview::Together();
  preview::Session();
  preview::g_world.touch = true;
}, -1, [] {
  Comes("SubZeroMX", "qué buen combo ese, me agarraste dormido");
  Comes("SubZeroMX", "otra?");
  Frame();
  preview::Finger(SDL_EVENT_FINGER_DOWN, 1, 0.029f, 0.19f);
  Frame();
  preview::Finger(SDL_EVENT_FINGER_UP, 1, 0.029f, 0.19f);
});
// the layout editor (F2 > Controles > Mover los botones), before and after a button is touched
const Shown touch_editor("touch_editor", [] { Menu(); preview::g_world.touch = true; }, -1, [] { mk9::touch::StartEditing(); });
const Shown touch_editor_size("touch_editor_size", [] { Menu(); preview::g_world.touch = true; }, -1, [] {
  mk9::touch::StartEditing();
  Frame();
  preview::Finger(SDL_EVENT_FINGER_DOWN, 1, 0.82f, 0.56f);
  preview::Finger(SDL_EVENT_FINGER_MOTION, 1, 0.78f, 0.52f);
});
const Shown practice_touch("practice_touch", [] { preview::Usual(); Combo(); preview::g_world.touch = true; });
const Shown ended("ended", [] {
  preview::Usual();
  preview::Together();
  preview::Session();
  preview::g_world.session.ended = true;
  preview::g_world.session.end_reason = mk9::netplay::EndReason::kPeerLeft;
  preview::g_world.session.quitality = 1;
});

}  // namespace
