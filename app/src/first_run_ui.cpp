// mk9-lauta (2026-11-11, PLAN-0.4 F3): the first start's steps (first_run_ui.h).

#include "first_run_ui.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"  // SetFocusID: a step's main button gets the controller's focus

#include <rex/cvar.h>
#include <rex/logging.h>

#include "mk9_brand.h"
#include "mk9_controls.h"
#include "mk9_hardware.h"
#include "mk9_overlay_input.h"
#include "mk9_updater.h"
#include "online/flags.h"
#include "online/i18n.h"
#include "online/netplay.h"
#include "online/online_hud.h"
#include "online/online_ui.h"
#include "options_ui.h"
#include "renut_engine/gpu/overlay/overlay_ui.h"
#include "ui/mk_art.h"
#include "ui/mk_style.h"

REXCVAR_DEFINE_BOOL(mk9_first_run_done, true, "MK9",
                    "The first start's steps (language, online name, quality, controller) are done: the first start "
                    "writes false to mk9.toml, and they show until finished or skipped");
REXCVAR_DEFINE_INT32(mk9_first_run_test_cycle_s, 0, "MK9",
                     "Tests: the first start's steps go on by themselves every this many seconds (a capture of each, "
                     "mk9_snapshot_s); 0: off");

namespace mk9::first_run_ui {
namespace {

using mk9::i18n::T;
using namespace mk9::ui;

enum Step { kWelcome, kLanguage, kName, kQuality, kController, kDone };

// The game's languages (user_language), each named in itself, and the online screens' language that goes with it.
struct Language {
  const char* code;
  const char* name;
  const char* online;
};
const Language kLanguages[] = {{"5", "Español", "es"},  {"1", "English", "en"}, {"9", "Português", "pt"},
                               {"4", "Français", "en"}, {"3", "Deutsch", "en"}, {"6", "Italiano", "en"}};

const char* const kPresets[] = {"Muy baja", "Baja", "Consola", "Alta", "Ultra"};

// What each preset is, for the players (the options window's texts, shorter).
const char* PresetHelp(const std::string& name) {
#if defined(__ANDROID__)
  return T(options_ui::PresetHelp(name));
#endif
  if (name == "Muy baja") return T("Para equipos muy modestos o con 4 GB de RAM: 480p, y si no llega a 60 se dibuja uno de cada dos "
                                   "cuadros.");
  if (name == "Baja") return T("Para equipos con poca placa de video: 480p, como en la consola.");
  if (name == "Consola") return T("Como en la Xbox 360: 720p.");
  if (name == "Alta") return T("1080p, sombras nítidas, texturas filtradas.");
  return T("1440p y todo al máximo: para placas de video potentes.");
}

std::atomic<bool> g_active{false};

// The steps show on a player's own start: never in a session's game (a room's restart, a spectator, a replay: its
// input must reach the game) nor in a scripted test.
bool Wanted() {
  if (REXCVAR_GET(mk9_first_run_done) || netplay::SessionGame()) return false;
  return rex::cvar::GetFlagByName("mk9_input_script").empty() &&
         rex::cvar::GetFlagByName("mk9_input_script_file").empty();
}

std::string Trim(const char* text) {
  std::string s(text);
  while (!s.empty() && s.front() == ' ') s.erase(s.begin());
  while (!s.empty() && s.back() == ' ') s.pop_back();
  return s;
}

class FirstRunWindow : public renut::gpu::overlay::Dialog {
 public:
  void Draw() override {
    const bool show = Wanted();
    g_active.store(show, std::memory_order_relaxed);
    overlay_input::SetOpen(overlay_input::kWizard, show);
    if (!show) return;
    if (!started_) Prepare();
    if (const int cycle = REXCVAR_GET(mk9_first_run_test_cycle_s); cycle > 0) {
      const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - since_);
      const Step step = Step(std::min<int64_t>(seconds.count() / cycle, kDone));
      if (step != step_) Go(step);
    }
    ApplyStyle();
    PadInUse();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;  // (the menu turns it off again: ui/hub.cpp)
    ImGui::GetStyle().FontScaleMain = Units();
    ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
    ImGui::SetNextWindowSize(io.DisplaySize, ImGuiCond_Always);
    if (focus_window_) {
      ImGui::SetNextWindowFocus();
      focus_window_ = false;
    }
    // the controller's step: its buttons are tested, not used to move (START goes on, the mouse too)
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse;
    if (step_ == kController) flags |= ImGuiWindowFlags_NoNavInputs;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    const bool open = ImGui::Begin("##first_run", nullptr, flags);
    ImGui::PopStyleVar(2);
    if (open) {
      if (step_ != kController && step_ > kWelcome && !io.WantTextInput &&
          (overlay_input::ClosePressed() || ImGui::IsKeyPressed(ImGuiKey_Escape, false))) {
        Go(Step(step_ - 1));
      }
      // (the game's own menu may be up already: darker than behind the menu, its words would read through)
      ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(4, 2, 2, 200));
      Backdrop(ImGui::GetWindowDrawList(), io.DisplaySize, !NarrowScreen(io.DisplaySize));
      if (NarrowScreen(io.DisplaySize)) Small(io.DisplaySize);
      else Whole(io.DisplaySize);
    }
    ImGui::End();
  }

 private:
  void Prepare() {
    started_ = true;
    REXLOG_INFO("[first run] the first start's steps");
    language_ = rex::cvar::GetFlagByName("user_language");
    started_language_ = language_;
    preset_ = rex::cvar::GetFlagByName("mk9_preset_detected");
    detected_ = preset_;
    const hardware::Info info = hardware::Detect();
    pc_ = info.gpu.empty() ? std::string(T("placa de video desconocida")) : info.gpu;
    // a card's own memory; an integrated one's is what the firmware set aside (411 MB on a Radeon 760M): left out
    if (info.vram >= (1ull << 30)) pc_ += " (" + std::to_string((info.vram + (1ull << 29)) >> 30) + " GB)";
    if (info.ram) pc_ += std::string(", ") + std::to_string((info.ram + (1ull << 29)) >> 30) + T(" GB de RAM");
  }

  void Go(Step step) {
    step_ = step;
    focus_main_ = step != kName;  // the name's step: its box, to type at once
    focus_name_ = step == kName;
    note_.clear();
  }

  // --- the screen ----------------------------------------------------------------------------------------------------------

  const char* Title() const {
    switch (step_) {
      case kWelcome: return T("¡Bienvenido!");
      case kLanguage: return T("Idioma");
      case kName: return T("Tu nombre online");
      case kQuality: return T("Calidad de los gráficos");
      case kController: return T("El mando");
      default: return T("¡Listo!");
    }
  }

  // As the menu is (ui/hub.cpp): the logo and the steps at the left, the step at the right.
  void Whole(const ImVec2& size) {
    const bool tall = size.y >= U(880.0f);
    const float side = std::round(U(48.0f)), span = std::min(size.x - side * 2.0f, U(1330.0f)), left = std::round((size.x - span) * 0.5f);
    const float nav = std::round(std::min(U(300.0f), span * 0.27f));
    const float height = std::min(size.y - U(tall ? 190.0f : 130.0f), U(620.0f)), top = std::round((size.y - height) * 0.5f + U(tall ? 26.0f : 20.0f));
    const ImVec2 page(left + nav + std::round(U(36.0f)), top), page_end(left + span, std::round(top + height));
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float logo = nav * 0.90f;
    brand::LogoAt(list, ImVec2(left, page.y - U(66.0f)), logo);

    const float item = std::round(U(54.0f));
    ImGui::SetCursorScreenPos(ImVec2(left, page.y - U(66.0f) + brand::LogoHeight(logo) + U(34.0f)));
    ImGui::BeginGroup();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);  // the controller goes by the buttons below
    for (int i = kLanguage; i <= kController; ++i) {
      const ImVec2 at = ImGui::GetCursorScreenPos();
      if (MenuItem(kStepNames[i - 1], T(kStepNames[i - 1]), step_ == i, nav, item)) Go(Step(i));
      if (step_ > i) {  // done
        const float mark = item * 0.46f;
        const ImVec2 m(at.x + item * 0.26f, at.y + (item - mark) * 0.5f);
        ui::Draw(list, Art::kCheck, m, ImVec2(m.x + mark, m.y + mark), IM_COL32(255, 255, 255, 220));
      }
    }
    if (step_ < kDone) {
      const float small = std::round(U(36.0f));
      const char* skip = T("Saltar los pasos");
      ImGui::SetCursorScreenPos(ImVec2(left + item * 0.62f, page_end.y - small));
      if (Button("##skip", skip, ImVec2(ButtonWidth(skip, small, ButtonKind::kQuiet), small), ButtonKind::kQuiet)) Finish(false);
    }
    ImGui::PopItemFlag();
    ImGui::PopStyleVar();
    ImGui::EndGroup();

    const float cap = std::round(U(36.0f));
    Words(list, ImVec2(page.x, page.y - U(24.0f) - cap), Upper(Title()), cap, kInkTitle);
    Panel(list, page, page_end);
    Content(page, page_end, ImVec2(U(30.0f), U(26.0f)));
  }

  // A phone or a small window: the steps in a row, the step to the edges.
  void Small(const ImVec2& size) {
    float side = std::round(U(14.0f)), end = side;
    ScreenEdges(size, &side, &end);
    ImGui::SetCursorScreenPos(ImVec2(side, std::round(U(6.0f))));
    std::vector<std::string> labels;
    for (const char* name : kStepNames) labels.push_back(T(name));
    int chosen = step_ >= kLanguage && step_ <= kController ? step_ - 1 : -1;
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    const char* skip = T("Saltar");
    const float h = std::round(U(40.0f)), skip_w = step_ < kDone ? ButtonWidth(skip, h, ButtonKind::kQuiet) : 0.0f;
    if (Tabs("##steps", labels, &chosen, size.x - side - end - skip_w)) Go(Step(chosen + 1));
    if (step_ < kDone) {
      ImGui::SetCursorScreenPos(ImVec2(size.x - end - skip_w, std::round(U(6.0f))));
      if (Button("##skip", skip, ImVec2(skip_w, h), ButtonKind::kQuiet)) Finish(false);
    }
    ImGui::PopItemFlag();
    const ImVec2 page(side, std::round(U(56.0f))), page_end(size.x - end, size.y - std::round(U(10.0f)));
    Panel(ImGui::GetWindowDrawList(), page, page_end, false);
    Content(page, page_end, ImVec2(U(18.0f), U(14.0f)));
  }

  // The step between its panel's edges, its buttons always at the bottom.
  void Content(const ImVec2& page, const ImVec2& page_end, const ImVec2& padding) {
    const float row = std::round(U(48.0f)), foot = row + padding.y * 1.6f;
    if (step_ != drawn_) {  // from the top
      drawn_ = step_;
      ImGui::SetNextWindowScroll(ImVec2(0, 0));
    }
    ImGui::SetCursorScreenPos(page);
    const bool to_name = step_ == kName && focus_name_;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(U(10.0f), U(10.0f)));
    if (ImGui::BeginChild("##step", ImVec2(page_end.x - page.x, page_end.y - page.y - foot),
                          ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground)) {
      switch (step_) {
        case kWelcome: DrawWelcome(); break;
        case kLanguage: DrawLanguage(); break;
        case kName: DrawName(); break;
        case kQuality: DrawQuality(); break;
        case kController: DrawController(); break;
        case kDone: DrawDone(); break;
      }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    GoldRule(ImGui::GetWindowDrawList(), ImVec2(page.x + padding.x, page_end.y - foot), page_end.x - page.x - padding.x * 2.0f, 0.5f);
    // (the button that had the focus, drawn after the name's box asked for it, would take it back)
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, to_name);
    Buttons(ImVec2(page.x + padding.x, page_end.y - padding.y * 0.8f - row), page_end.x - page.x - padding.x * 2.0f, row);
    ImGui::PopItemFlag();
  }

  // Back at the left, on at the right: the one the controller's A and Enter get first.
  void Buttons(const ImVec2& at, float width, float h) {
    const bool restart = step_ == kDone && language_ != started_language_;
    const char* main = step_ == kWelcome ? T("Empezar") : step_ == kDone ? T("Jugar") : T("Siguiente");
    const float main_w = std::round(std::max(U(210.0f), ButtonWidth(main, h, ButtonKind::kPrimary)));
    if (step_ > kWelcome) {
      ImGui::SetCursorScreenPos(at);
      const char* back = T("Atrás");
      if (Button("##back", back, ImVec2(ButtonWidth(back, h), h))) Go(Step(step_ - 1));
    }
    if (restart) {
      const char* label = T("Reiniciar ahora");
      const float w = ButtonWidth(label, h);
      ImGui::SetCursorScreenPos(ImVec2(at.x + width - main_w - U(12.0f) - w, at.y));
      if (Button("##restart", label, ImVec2(w, h))) {
        Finish(true);
        updater::Restart();
      }
    }
    ImGui::SetCursorScreenPos(ImVec2(at.x + width - main_w, at.y));
    bool on = Button("##main", main, ImVec2(main_w, h), ButtonKind::kPrimary);
    if (focus_main_) {
      ImGui::SetFocusID(ImGui::GetItemID(), ImGui::GetCurrentWindow());
      ImGui::SetNavCursorVisible(PadInUse());
      focus_main_ = false;
    }
    // with nothing lit by the keys or the controller, Enter and A are this button's (START in the controller's step)
    if (!GImGui->NavCursorVisible && !ImGui::GetIO().WantTextInput) {
      on |= ImGui::IsKeyPressed(ImGuiKey_Enter, false) || (step_ != kController && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false));
    }
    if (step_ == kController) on |= ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false);
    if (on || enter_) Next();
    enter_ = false;
  }

  void Next() {
    if (step_ == kName && !TakeName()) return;
    if (step_ == kDone) Finish(true);
    else Go(Step(step_ + 1));
  }

  // --- the steps -----------------------------------------------------------------------------------------------------------

  void Say(const char* text, ImU32 color = color::kMuted, float size = 18.0f, Face face = Face::kRegular) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float w = std::min(ImGui::GetContentRegionAvail().x, U(860.0f));
    ImGui::Dummy(ImVec2(w, Paragraph(ImGui::GetWindowDrawList(), face, U(size), at, w, color, text)));
  }
  void Space(float units) { ImGui::Dummy(ImVec2(0, U(units))); }

  // mk9-lauta (2026-11-11): the release's welcome, what comes, and Lauta's networks.
  void DrawWelcome() {
    const float w = ImGui::GetContentRegionAvail().x;
    if (NarrowScreen(ImGui::GetIO().DisplaySize)) brand::Logo(std::min(w * 0.42f, U(300.0f)));
    Say(T("Disfrutá la experiencia de MK9 con online. Hecho por y para la comunidad."), color::kText, 21.0f);
    Say(T("ATT: Lauta"), color::kGold, 18.0f, Face::kStrong);
    Space(4.0f);
#if defined(__ANDROID__)
    Say(T("Son cuatro pasos: el idioma, tu nombre para el online, la calidad de los gráficos y una prueba del mando. Todo "
          "se cambia después: el botón de arriba a la izquierda abre el menú, y ONLINE en el menú del juego, el online."));
#else
    Say(T("Son cuatro pasos: el idioma, tu nombre para el online, la calidad de los gráficos y una prueba del mando. Todo "
          "se cambia después: F1 abre el online y F2 las opciones (con el mando, BACK + Y y BACK + START)."));
#endif
    Space(10.0f);
    Heading(T("Sumate a la comunidad"), w);
    brand::SocialButtons(w, 3, std::round(U(42.0f)));
  }

  // Choices as buttons in rows, the one in use lit. The one pressed (-1: none); *lit: the one under the cursor.
  int Choices(const std::vector<std::string>& labels, int current, int columns, float h, int* lit = nullptr) {
    const float w = ImGui::GetContentRegionAvail().x, gap = U(10.0f), each = std::floor((w - gap * float(columns - 1)) / float(columns));
    int pressed = -1;
    for (int i = 0; i < int(labels.size()); ++i) {
      if (i % columns) ImGui::SameLine(0, gap);
      ImGui::PushID(i);
      if (Button("##choice", labels[size_t(i)].c_str(), ImVec2(each, h), i == current ? ButtonKind::kPrimary : ButtonKind::kNormal)) pressed = i;
      if (i == current) {
        const ImVec2 a = ImGui::GetItemRectMin();
        const float mark = h * 0.44f;
        ui::Draw(ImGui::GetWindowDrawList(), Art::kCheck, ImVec2(a.x + U(12.0f), a.y + (h - mark) * 0.5f), ImVec2(a.x + U(12.0f) + mark, a.y + (h + mark) * 0.5f));
      }
      if (lit && ItemLit()) *lit = i;
      ImGui::PopID();
    }
    return pressed;
  }

  void DrawLanguage() {
    Say(T("El idioma de los textos del juego (en español el Modo Historia está doblado). Las pantallas del online van en "
          "español, inglés o portugués."));
    Space(8.0f);
    std::vector<std::string> names;
    int current = -1;
    for (const Language& l : kLanguages) {
      if (language_ == l.code) current = int(names.size());
      names.push_back(l.name);
    }
    if (const int chosen = Choices(names, current, 3, std::round(U(64.0f))); chosen >= 0 && chosen != current) {
      const Language& l = kLanguages[chosen];
      language_ = l.code;
      options_ui::SaveToConfig({{"user_language", language_}});
      rex::cvar::SetFlagByName("user_language", language_);  // the game reads it at its start: the next one
      i18n::SetLanguage(l.online);
      REXLOG_INFO("[first run] the game's language: {}", l.name);
    }
    if (language_ != started_language_) {
      Space(4.0f);
      Say(T("El juego cambia de idioma al volver a abrirlo: al final podés reiniciarlo."), color::kGold);
    }
  }

  // The name in the box: taken (empty: chosen later). False with too short a one.
  bool TakeName() {
    const std::string name = Trim(name_buf_);
    if (!name.empty() && name.size() < 2) {
      note_ = T("El nombre tiene que tener por lo menos 2 letras.");
      return false;
    }
    if (!name.empty()) {
      online_ui::UseName(name);
      REXLOG_INFO("[first run] the online name chosen");
    }
    return true;
  }

  void DrawName() {
    Say(T("Es el que ven los demás en las salas y en el chat (de 2 a 20 letras). Si lo dejás vacío, lo elegís después en "
          "tu perfil."));
    Space(8.0f);
    if (focus_name_) {
      ImGui::SetKeyboardFocusHere();
      focus_name_ = false;
    }
    if (Field("##first_run_name", T("Tu nombre"), name_buf_, sizeof(name_buf_), U(380.0f), ImGuiInputTextFlags_EnterReturnsTrue)) enter_ = true;
    if (!note_.empty()) Say(note_.c_str(), color::kWarn);
    // how a fight shows it, on a piece of a stage
    Space(10.0f);
    Say(T("Así te ven en la pelea:"));
    const float w = ImGui::GetContentRegionAvail().x, h = std::round(U(120.0f)), plate = std::round(U(48.0f));
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    ImDrawList* list = ImGui::GetWindowDrawList();
    list->AddRectFilledMultiColor(a, b, IM_COL32(74, 58, 52, 255), IM_COL32(44, 44, 58, 255), IM_COL32(24, 26, 36, 255), IM_COL32(48, 34, 32, 255));
    list->PushClipRect(a, b, true);
    DrawStage(list, "pit", ImVec2(b.x - w * 0.52f, a.y - w * 0.18f), ImVec2(b.x + w * 0.02f, a.y + w * 0.36f), IM_COL32(255, 255, 255, 200));
    list->PopClipRect();
    list->AddRect(a, b, IM_COL32(126, 86, 44, 150));
    const std::string name = Trim(name_buf_);
    online_hud::DrawPlate(list, name.empty() ? std::string(T("Tu nombre")) : name, flags::Mine(), "", "", a.x + U(24.0f), a.y + (h - plate) * 0.5f, plate, false);
    ImGui::Dummy(ImVec2(w, h));
  }

  void DrawQuality() {
    char line[320];
#if defined(__ANDROID__)
    std::snprintf(line, sizeof(line), T("Tu celular: %s."), pc_.c_str());
#else
    std::snprintf(line, sizeof(line), T("Tu PC: %s."), pc_.c_str());
#endif
    Say(line, color::kText);
    if (!detected_.empty()) {
      std::snprintf(line, sizeof(line), T("Elegimos «%s». Si el juego no va fluido, probá una más baja."), T(detected_.c_str()));
      Say(line);
    }
    Space(8.0f);
    std::vector<std::string> names;
    int current = -1, lit = -1;
    for (const char* name : kPresets) {
      if (preset_ == name) current = int(names.size());
      names.push_back(T(name));
    }
    const int columns = ImGui::GetContentRegionAvail().x < U(620.0f) ? 3 : 5;
    if (const int chosen = Choices(names, current, columns, std::round(U(64.0f)), &lit); chosen >= 0 && chosen != current) Choose(kPresets[chosen]);
    Space(4.0f);
    // the one under the mouse or the controller's focus, else the chosen one
    if (const int about = lit >= 0 ? lit : current; about >= 0) Say(PresetHelp(kPresets[about]));
  }

  void Choose(const char* name) {
    const auto* values = options_ui::PresetValues(name);
    if (!values) return;
    std::vector<std::pair<std::string, std::string>> saved;
    for (const auto& [key, value] : *values) {
      rex::cvar::SetFlagByName(key, value);
      saved.emplace_back(key, value);
    }
    options_ui::SaveToConfig(saved);
    preset_ = name;
    REXLOG_INFO("[first run] quality preset \"{}\"", name);
  }

  void DrawController() {
    std::string found;
    for (const controls::Device& d : controls::Devices()) {
      if (d.keyboard) continue;
      if (!found.empty()) found += "\n";
      if (d.player > 0) {
        char line[160];
        std::snprintf(line, sizeof(line), T("Jugador %d: %s"), d.player, d.name.c_str());
        found += line;
      } else {
        found += d.name;
      }
    }
    if (found.empty()) {
#if defined(__ANDROID__)
      Say(T("Ningún mando conectado. Los de Xbox, PlayStation y Switch Pro andan apenas se conectan, por Bluetooth o USB. Sin "
            "mando jugás con los botones de la pantalla: en Opciones > Controles se mueven y se agrandan."));
#else
      Say(T("Ningún mando conectado. Los de Xbox, PlayStation y Switch Pro andan apenas se conectan. Sin mando jugás con el "
            "teclado: Opciones > Controles muestra y cambia las teclas."));
#endif
    } else {
      Say(found.c_str(), color::kGood, 18.0f, Face::kStrong);
    }
    if (found.empty() && REXCVAR_GET(mk9_first_run_test_cycle_s) <= 0) return;
    Say(T("Apretá los botones: se encienden los que el juego recibe. START sigue."));
    Space(8.0f);
    DrawPadTest();
    Space(8.0f);
    Say(T("Qué golpe hace cada botón se cambia en el menú del juego: OPCIONES > MANDO."), color::kFaint, 16.0f);
  }

  // The controller's buttons as the game draws them, lit while held (the overlay's ImGui gets the pads as its gamepad
  // keys).
  void DrawPadTest() {
    struct Pad {
      ImGuiKey key;
      Art art;
      const char* label;  // where the art has none
    };
    static constexpr Pad rows[2][8] = {
        {{ImGuiKey_GamepadFaceDown, Art::kPadA, "A"}, {ImGuiKey_GamepadFaceRight, Art::kPadB, "B"},
         {ImGuiKey_GamepadFaceLeft, Art::kPadX, "X"}, {ImGuiKey_GamepadFaceUp, Art::kPadY, "Y"},
         {ImGuiKey_GamepadL1, Art::kPadLB, "LB"}, {ImGuiKey_GamepadR1, Art::kPadRB, "RB"},
         {ImGuiKey_GamepadL2, Art::kPadLT, "LT"}, {ImGuiKey_GamepadR2, Art::kPadRT, "RT"}},
        {{ImGuiKey_GamepadDpadLeft, Art::kPadLeft, "<"}, {ImGuiKey_GamepadDpadRight, Art::kPadRight, ">"},
         {ImGuiKey_GamepadDpadUp, Art::kPadUp, "^"}, {ImGuiKey_GamepadDpadDown, Art::kPadDown, "v"},
         {ImGuiKey_GamepadLStickUp, Art::kPadLS, "L"}, {ImGuiKey_GamepadBack, Art::kPadBack, "BACK"},
         {ImGuiKey_GamepadStart, Art::kPadStart, "START"}, {ImGuiKey_GamepadL3, Art::kCount, "L3"}},
    };
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float w = ImGui::GetContentRegionAvail().x, cell = std::floor(std::min(w / 8.0f, U(104.0f))), h = std::round(U(66.0f)), size = std::round(U(44.0f));
    for (const auto& row : rows) {
      const ImVec2 at = ImGui::GetCursorScreenPos();
      for (int i = 0; i < 8; ++i) {
        const Pad& pad = row[i];
        bool down = ImGui::IsKeyDown(pad.key);
        if (pad.key == ImGuiKey_GamepadLStickUp) {
          for (ImGuiKey k : {ImGuiKey_GamepadLStickDown, ImGuiKey_GamepadLStickLeft, ImGuiKey_GamepadLStickRight}) down |= ImGui::IsKeyDown(k);
        }
        const ImVec2 a(at.x + float(i) * cell, at.y), b(a.x + cell - U(6.0f), a.y + h - U(6.0f)), c((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
        list->AddRectFilled(a, b, down ? IM_COL32(150, 52, 16, 230) : IM_COL32(26, 13, 11, 220));
        list->AddRect(a, b, down ? color::kGold : IM_COL32(104, 72, 38, 150), 0, 0, std::max(1.0f, std::round(Units())));
        const float alpha = down ? 1.0f : 0.42f, art = pad.art == Art::kCount ? 0.0f : PadButton(nullptr, c, size, pad.art);
        if (art > 0.0f) {
          PadButton(list, ImVec2(c.x - art * 0.5f, c.y - size * 0.5f), size, pad.art, alpha);
        } else {
          const float text = U(20.0f);
          Text(list, Face::kStrong, text, ImVec2(c.x - TextWidth(Face::kStrong, text, pad.label) * 0.5f, c.y - text * 0.62f), Fade(color::kText, alpha), pad.label);
        }
      }
      ImGui::Dummy(ImVec2(cell * 8.0f, h));
    }
  }

  // What each key does: the keyboard's and the controller's.
  void KeyRow(std::initializer_list<const char*> keys, std::initializer_list<Art> pads, const char* what) {
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float w = ImGui::GetContentRegionAvail().x, h = std::round(U(44.0f)), size = std::round(U(29.0f)), middle = U(330.0f);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (key_row_++ % 2 == 0) list->AddRectFilled(at, ImVec2(at.x + w, at.y + h), IM_COL32(255, 214, 170, 9));
    const float y = at.y + (h - size) * 0.5f, small = U(15.0f);
    float x = at.x + U(12.0f);
    int n = 0;
    for (const char* key : keys) {
      if (n++) x += U(5.0f);
      x += KeyCap(list, ImVec2(x, y), size, key);
    }
    if (pads.size() && Get(*pads.begin(), size)) {
      if (keys.size()) x += U(9.0f) + Text(list, Face::kRegular, small, ImVec2(x + U(9.0f), at.y + (h - small * 1.24f) * 0.5f), color::kFaint, "/") + U(9.0f);
      n = 0;
      for (const Art pad : pads) {
        if (n++) x += U(3.0f);
        x += PadButton(list, ImVec2(x, y), size, pad);
      }
    }
    const float text = U(17.5f);
    const float from = std::max(at.x + middle, x + U(18.0f));
    Text(list, Face::kRegular, text, ImVec2(from, at.y + (h - text * 1.24f) * 0.5f), color::kText, what, at.x + w - from - U(8.0f));
    ImGui::Dummy(ImVec2(w, h));
  }

  void DrawDone() {
    Say(T("Para tener a mano:"));
    key_row_ = 0;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
#if defined(__ANDROID__)
    // mk9-lauta (2026-12-15): a phone: the touch controls' menu button and the game's ONLINE item
    KeyRow({T("Arriba a la izquierda")}, {Art::kPadBack, Art::kPadStart}, T("El menú: las opciones, el online, el chat y tu perfil"));
    KeyRow({"ONLINE"}, {Art::kPadBack, Art::kPadY}, T("El online, desde el menú del juego"));
    KeyRow({T("Arriba a la derecha")}, {Art::kPadStart}, T("La pausa"));
    KeyRow({T("Deslizar el dedo")}, {}, T("Ver más en una ventana"));
#else
    KeyRow({"F1"}, {Art::kPadBack, Art::kPadY}, T("El online: las salas, el chat, tu perfil y los replays"));
    KeyRow({"F2"}, {Art::kPadBack, Art::kPadStart}, T("Las opciones: gráficos, controles, interfaz e idioma"));
    if (const std::string key = online_ui::ChatKeyName(); !key.empty()) {
      KeyRow({key.c_str()}, {Art::kPadBack, Art::kPadUp}, T("En una pelea online: escribirle a la sala sin abrir el menú"));
    }
    KeyRow({"F11"}, {}, T("Pantalla completa o ventana"));
    KeyRow({}, {Art::kPadLB, Art::kPadRB}, T("En el menú: cambiar de página"));
#endif
    ImGui::PopStyleVar();
    if (language_ != started_language_) {
      Space(8.0f);
      Say(T("El idioma nuevo se ve al volver a abrir el juego."), color::kGold);
    }
  }

  void Finish(bool done) {
    options_ui::SaveToConfig({{"mk9_first_run_done", "true"}});
    rex::cvar::SetFlagByName("mk9_first_run_done", "true");
    overlay_input::SetOpen(overlay_input::kWizard, false);
    g_active.store(false, std::memory_order_relaxed);
    REXLOG_INFO("[first run] {}", done ? "done" : "skipped");
  }

  static constexpr const char* kStepNames[4] = {"Idioma", "Tu nombre", "Calidad", "Mando"};

  const std::chrono::steady_clock::time_point since_ = std::chrono::steady_clock::now();
  bool started_ = false, focus_window_ = true, focus_main_ = true, focus_name_ = true, enter_ = false;
  Step step_ = kWelcome, drawn_ = kWelcome;
  int key_row_ = 0;
  std::string language_, started_language_, preset_, detected_, pc_, note_;
  char name_buf_[24] = {};
};

}  // namespace

void Install() {
  static std::once_flag once;
  std::call_once(once, [] {
    // before its first frame: the online window, which opens by itself with no name yet, waits from the start
    g_active.store(Wanted(), std::memory_order_relaxed);
    static FirstRunWindow window;
    renut::gpu::overlay::AddDialog(&window);
  });
}

bool Active() { return g_active.load(std::memory_order_relaxed); }

}  // namespace mk9::first_run_ui
