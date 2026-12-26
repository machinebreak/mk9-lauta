// The preview's stand-ins for what the overlay's screens ask the game (mocks.h): made up players, rooms and matches, set
// by the scene. The screens' own code is the game's.

#include "mocks.h"
#include "preview.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <ctime>
#include <memory>

#include "imgui.h"
#include "imgui_internal.h"

#include <SDL3/SDL.h>

#include <rex/cvar.h>

#include "mk9_controls.h"
#include "mk9_frame_data.h"
#include "mk9_hardware.h"
#include "mk9_input_display.h"
#include "mk9_kratos.h"
#include "mk9_overlay_input.h"
#include "mk9_plugins.h"
#include "mk9_practice_record.h"
#include "mk9_last_exit.h"
#include "mk9_renderer_start.h"
#include "mk9_vita_costumes.h"
#include "online/avatars.h"
#include "online/discord.h"
#include "online/fight_state.h"
#include "online/notify.h"
#include "online/session.h"
#include "options_ui.h"
#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/overlay/overlay_ui.h"
#include "ui/hub.h"
#include "ui/mk_art.h"

// --- the cvars the options show, whose own modules are not built here ---

REXCVAR_DEFINE_STRING(renut_resolution, "1080p", "Preview", "");
REXCVAR_DEFINE_STRING(renut_shadow_resolution, "2x", "Preview", "");
REXCVAR_DEFINE_STRING(renut_ambient_occlusion, "Full", "Preview", "");
REXCVAR_DEFINE_STRING(renut_anisotropic_filtering, "8x", "Preview", "");
REXCVAR_DEFINE_STRING(renut_post_process_precision, "High", "Preview", "");
REXCVAR_DEFINE_STRING(mk9_draw_mode, "all", "Preview", "");
REXCVAR_DEFINE_BOOL(renut_vsync, true, "Preview", "");
REXCVAR_DEFINE_BOOL(mk9_dynamic_resolution, true, "Preview", "");
REXCVAR_DEFINE_BOOL(banjo_renut_memory_policy, false, "Preview", "");
REXCVAR_DEFINE_INT32(sa2_renut_msaa, 0, "Preview", "");
REXCVAR_DEFINE_STRING(renut_gpu_backend, "d3d12", "Preview", "");
REXCVAR_DEFINE_STRING(renut_gpu_adapter, "", "Preview", "");
REXCVAR_DEFINE_BOOL(mk9_skip_logos, false, "Preview", "");
REXCVAR_DEFINE_BOOL(mk9_movie_hq, true, "Preview", "");
REXCVAR_DEFINE_BOOL(mk9_skip_cutscenes, true, "Preview", "");
REXCVAR_DEFINE_STRING(mk9_button_icons, "auto", "Preview", "");
REXCVAR_DEFINE_INT32(mk9_net_rollback_delay, -1, "Preview", "");
REXCVAR_DEFINE_BOOL(mk9_avatars_others, true, "Preview", "");
REXCVAR_DEFINE_BOOL(mk9_net_record, false, "Preview", "");
REXCVAR_DEFINE_BOOL(mk9_net_afk, false, "Preview", "");
REXCVAR_DEFINE_BOOL(mk9_online_notify, true, "Preview", "");
REXCVAR_DEFINE_BOOL(mk9_select_preview, true, "Preview", "");
REXCVAR_DEFINE_BOOL(mk9_vita_costumes, true, "Preview", "");
REXCVAR_DEFINE_BOOL(mk9_update_check, true, "Preview", "");
REXCVAR_DEFINE_STRING(mk9_preset_detected, "Alta", "Preview", "");
REXCVAR_DEFINE_INT32(mk9_keyboard_player, 1, "Preview", "");
REXCVAR_DEFINE_STRING(mk9_lobby_url, "wss://lobby", "Preview", "");

std::atomic<uint32_t> g_mk9_fps_game{60}, g_mk9_fps_shown{60};

namespace preview {

World g_world;
renut::gpu::overlay::FingerHandler g_finger = nullptr;

void Finger(uint32_t type, uint64_t finger, float x, float y) {
  SDL_Event event{};
  event.type = type;
  event.tfinger.fingerID = finger;
  event.tfinger.x = x;
  event.tfinger.y = y;
  if (g_finger) g_finger(event);
}

void Set(const char* key, const char* value) { rex::cvar::SetFlagByName(key, value); }

namespace {
int64_t Now() { return int64_t(std::time(nullptr)); }

mk9::profiles::Card CardOf(const char* name, const char* country, const char* face, int won, int lost,
                           std::vector<std::pair<std::string, int>> characters) {
  mk9::profiles::Card c;
  c.name = name;
  c.country = country;
  c.version = MK9_LAUTA_VERSION;
  c.avatar = std::string("face:") + face;
  c.won = won;
  c.lost = lost;
  c.played = won + lost + 2;
  c.characters = std::move(characters);
  const char* rivals[] = {"Tremor", "Lauta", "ReptileMain", "Kharon", "Zafiro", "MasterBR"};
  const char* countries[] = {"CL", "AR", "MX", "UY", "PE", "BR"};
  for (int i = 0; i < 6; ++i) {
    c.recent.push_back({Now() - 3600 * (i * 5 + 1), rivals[i], countries[i], c.characters[size_t(i) % c.characters.size()].first,
                        i % 2 ? "Kitana" : "Raiden", i % 3 == 1 ? -1 : 1});
  }
  return c;
}
}  // namespace

void Usual() {
  World& w = g_world;
  w = World{};
  w.lobby.link = mk9::lobby::Link::kOnline;
  w.lobby.name = w.name;
  w.lobby.named = true;
  w.lobby.online = 48;
  const int64_t now = Now() * 1000;
  w.lobby.rooms = {{"K7QF", "", "SubZeroMX", "MX", false, now - 60000 * 2},
                   {"9XTR", mk9::room::kKothTitle, "Tremor", "CL", false, now - 60000 * 5},
                   {"PLM4", "", "Kharon", "UY", false, now - 20000},
                   {"HH2W", mk9::room::kFourTitle, "MasterBR", "BR", true, now - 60000 * 12},
                   {"D3VQ", "", "ZafiroPeru", "PE", true, now - 60000 * 31},
                   {"AA81", "", "NoobSaibotES", "ES", true, now - 60000 * 8},
                   {"QQ10", "", "Johnny C.", "US", false, now - 60000 * 1}};
  struct Said {
    const char *name, *country, *text;
    bool staff;
  };
  const Said said[] = {{"SubZeroMX", "MX", "Buenas, ¿alguien para unas FT5?", false},
                       {"Kharon", "UY", "Yo, armo sala", false},
                       {"Tremor", "CL", "Rey de la colina en 9XTR, faltan dos", false},
                       {"MasterBR", "BR", "boa noite! alguém do Brasil?", false},
                       {"Lauta", "AR", "El torneo arranca a las 21, inscripciones en el Discord", true},
                       {"ZafiroPeru", "PE", "Qué buena quedó la última versión, ya no se me corta nada en los X-Ray y el "
                                            "rollback se siente mucho mejor que antes", false},
                       {"NoobSaibotES", "ES", "¿Alguien con buen ping desde España?", false},
                       {"Johnny C.", "US", "gg wp", false}};
  int64_t id = 100;
  for (const Said& s : said) w.lobby.chat.push_back({id++, s.name, s.country, s.text, now - 60000 * (108 - id), s.staff});
  w.totals.won = 24;
  w.totals.lost = 13;
  w.totals.played = 39;
  w.totals.streak = 4;
  w.totals.characters = {{"Scorpion", 17}, {"Kung Lao", 9}, {"Smoke", 6}, {"Kitana", 4}, {"Raiden", 3}};
  const char* rivals[] = {"SubZeroMX", "Kharon", "Tremor", "MasterBR", "ZafiroPeru", "NoobSaibotES", "Johnny C.", "SubZeroMX", "Kharon"};
  const char* countries[] = {"MX", "UY", "CL", "BR", "PE", "ES", "US", "MX", "UY"};
  const char* theirs[] = {"Sub-Zero", "Reptile", "Kano", "Mileena", "Liu Kang", "Noob Saibot", "Johnny Cage", "Sub-Zero", "Reptile"};
  for (int i = 0; i < 9; ++i) {
    w.matches.push_back({Now() - 2700 * (i + 1), rivals[i], countries[i], w.totals.characters[size_t(i) % 3].first, theirs[i],
                         i == 4 || i == 6 ? -1 : i == 8 ? 0 : 1});
  }
  w.profiles["SubZeroMX"] = CardOf("SubZeroMX", "MX", "Sub-Zero", 61, 22, {{"Sub-Zero", 52}, {"Smoke", 18}, {"Cyrax", 9}, {"Jade", 4}});
  w.profiles["Kharon"] = CardOf("Kharon", "UY", "Reptile", 18, 20, {{"Reptile", 30}, {"Ermac", 8}});
  w.profiles["Tremor"] = CardOf("Tremor", "CL", "Kano", 104, 71, {{"Kano", 120}, {"Kabal", 41}, {"Sonya", 14}});
  w.updater.current = MK9_LAUTA_VERSION;
  w.updater.phase = mk9::updater::Phase::kUpToDate;
  w.updater.message = "Tenés la última versión.";
}

void Together() {
  mk9::room::State& r = g_world.room;
  r = {};
  r.phase = mk9::room::Phase::kTogether;
  r.code = "K7QF";
  r.open = true;
  r.host = true;
  r.me = g_world.name;
  r.other = "SubZeroMX";
  r.other_country = "MX";
  r.other_won = 61;
  r.other_lost = 22;
  r.other_streak = 5;
  r.other_avatar = "face:Sub-Zero";
  r.other_ready = true;
  r.chat = {{"", "Creaste la sala K7QF.", true},
            {"", "SubZeroMX entró a la sala.", true},
            {"SubZeroMX", "buenas! FT5?"},
            {"Lauta", "dale, vamos"},
            {"SubZeroMX", "dame un segundo que cambio de mando"}};
}

void Four(bool koth) {
  mk9::room::State& r = g_world.room;
  r = {};
  r.phase = mk9::room::Phase::kTogether;
  r.code = "9XTR";
  r.open = true;
  r.host = false;
  r.capacity = 4;
  r.koth = koth;
  r.me = g_world.name;
  const auto member = [](const char* id, const char* name, const char* country, const char* face, bool ready, bool me) {
    mk9::room::Member m;
    m.id = id;
    m.name = name;
    m.country = country;
    m.avatar = std::string("face:") + face;
    m.won = 20;
    m.lost = 11;
    m.streak = 2;
    m.ready = ready;
    m.me = me;
    return m;
  };
  r.members = {member("a", "Tremor", "CL", "Kano", true, false), member("b", "Lauta", "AR", "Scorpion", true, true),
               member("c", "SubZeroMX", "MX", "Sub-Zero", false, false)};
  r.chat = {{"", "SubZeroMX entró a la sala.", true}, {"Tremor", "esperamos uno más y arrancamos"}};
}

void Session(bool fight) {
  g_world.room.in_session = true;
  mk9::netplay::SessionInfo& s = g_world.session;
  s = {};
  s.active = true;
  s.rtt_ms = 78;
  s.delay = 2;
  s.rollback = fight;
  s.speculating = fight;
  s.jitter_ms = 4;
  s.in_fight = s.fight_on = fight;
  s.game_state = fight ? 8 : 7;
  if (g_world.room.capacity == 4) {
    s.machines = int(g_world.room.members.size());
    s.koth = g_world.room.koth;
    for (const mk9::room::Member& m : g_world.room.members) s.machine_ids.push_back(m.id);
    s.player = 1;
    s.koth_seat[0] = s.koth_match_seat[0] = 0;
    s.koth_seat[1] = s.koth_match_seat[1] = 2;
    s.koth_king = 0;
    s.koth_streak = 3;
    s.koth_line = {1};
  }
}

void Frames(int frames, uint16_t buttons, uint8_t right_trigger) {
  static uint8_t memory[4096] = {};
  for (int i = 0; i < frames; ++i) {
    for (auto& f : g_world.fighters) f.animation += 1.0f;
    mk9::frame_data::OnFrame(memory);
    mk9::practice_record::OnFrame(memory);
    for (uint32_t user = 0; user < 2; ++user) {
      uint8_t* pad = memory + 0x100 + user * 0x40;
      std::fill(pad, pad + 16, uint8_t(0));
      if (!user) {
        pad[4] = uint8_t(buttons >> 8);
        pad[5] = uint8_t(buttons);
        pad[7] = right_trigger;
      }
      mk9::practice_record::OnPadBlock(memory, 0x00FF0002, 0x100 + user * 0x40, 16, user, 0);
      mk9::input_display::NoteBlock(memory, 0x00FF0002, 0x100 + user * 0x40, 16, user);
    }
  }
}

void Practice() {
  g_world.room = {};
  g_world.session = {};
  g_world.mode = 2;
  g_world.game_state = 8;
  for (auto& f : g_world.fighters) f.health = 1.0f;
  Frames(4);
}

void Attack(int startup, bool blocked, int advantage, int recovery) {
  auto& a = g_world.fighters[0];
  auto& o = g_world.fighters[1];
  static uint32_t move = 10;
  a.move = ++move;
  a.action = 0x5200;
  a.attack = 1;
  if (blocked) {
    o.action = 0x0A00;
    o.animation = 6.0f;
  }
  Frames(startup - 1, 0x4000);
  a.attack = 3;
  if (!blocked) o.action = 0x4600;
  o.animation = -1.0f - 1.0f;  // (Frames adds one before the panels see it)
  if (!blocked) o.health -= 0.05f;
  Frames(1);
  const int other = recovery + advantage;
  for (int f = 1; f <= std::max(recovery, other); ++f) {
    if (f == recovery) {
      a.action = 0;
      a.move = ~0u;
      a.attack = 0;
    }
    if (f == other) o.action = 0;
    Frames(1);
  }
}

}  // namespace preview

using preview::g_options;
using preview::g_world;

namespace sa2::renut {
bool FrameHidden() { return false; }
}  // namespace sa2::renut

namespace renut::gpu {
std::vector<std::string> AdapterNames() { return {}; }
namespace overlay {
float FingerSlop() { return 20.0f; }
void KeepDrag() {}
ImFont* TitleFont() { return preview::g_title_font; }
ImFont* StrongFont() { return preview::g_strong_font; }
float DpiScale() { return g_options.scale; }
// The frame is 16:9 and centered, whatever the window; a narrower one (16:10) goes without its edges, up to a tenth of its
// width (backend/present.cpp FitFrame).
float FrameWidth() { return std::min(float(g_options.width) / 0.9f, float(g_options.height) * 16.0f / 9.0f); }
bool FramePointToOutput(float u, float v, float* x, float* y) {
  const float w = float(g_options.width), h = float(g_options.height), fw = FrameWidth(), fh = fw * 9.0f / 16.0f;
  *x = (w - fw) * 0.5f + u * fw;
  *y = (h - fh) * 0.5f + v * fh;
  return true;
}
float FrameHeightInOutput() { return FrameWidth() * 9.0f / 16.0f; }
void AddDialog(Dialog* dialog) { preview::Dialogs().push_back(dialog); }
void RemoveDialog(Dialog*) {}
void SetFingerHandler(FingerHandler handler) { preview::g_finger = handler; }
}  // namespace overlay
}  // namespace renut::gpu

namespace mk9 {

namespace lobby {
bool Configured() { return true; }
void Start(const std::string&) {}
void Stop() {}
State Snapshot() { return g_world.lobby; }
void SetName(const std::string&) {}
void SetCountry(const std::string&) {}
void Chat(const std::string&) {}
}  // namespace lobby

namespace room {
void CreateRoom(bool, int, bool) {}
void JoinRoom(const std::string&, int) {}
void QuickMatch() {}
void Start() {}
void Leave() {}
void SetReady(bool) {}
void SetPlayers(int) {}
void Say(const std::string&) {}
State Snapshot() { return g_world.room; }
void Pump() {}
void Watch(const std::string&) {}
std::string WatchModsWhy(const std::string&) { return "La sala usa otros mods."; }
}  // namespace room

namespace netplay {
SessionInfo Info() { return g_world.session; }
void Leave() {}
bool SessionGame() { return g_world.room.in_session; }
bool CanWatchProtocol(int) { return true; }
int GameState() { return g_world.game_state; }
bool Active() { return g_world.session.active; }
Preparing PreparingFight() { return g_world.preparing; }
int LocalPlayer() { return -1; }
}  // namespace netplay

namespace session {
void Watch(const std::string&, const std::string&) { std::abort(); }
void Replay(const std::string&) { std::abort(); }
void Back() { std::abort(); }
std::string LoadName() { return g_world.name; }
void SaveName(const std::string&) {}
bool IsBlocked(const std::string& name) {
  return std::find(g_world.blocked.begin(), g_world.blocked.end(), name) != g_world.blocked.end();
}
void SetBlocked(const std::string&, bool) {}
std::vector<std::string> Blocked() { return g_world.blocked; }
}  // namespace session

namespace stats {
void Add(const Match&) {}
std::vector<Match> Recent(size_t n) {
  std::vector<Match> out = g_world.matches;
  if (out.size() > n) out.resize(n);
  return out;
}
Summary Totals() { return g_world.totals; }
}  // namespace stats

namespace profiles {
void Ask(const std::string&) {}
Status Get(const std::string& name, Card* out) {
  const auto it = g_world.profiles.find(name);
  if (it == g_world.profiles.end()) return Status::kNoAnswer;
  *out = it->second;
  return Status::kHave;
}
void Pump() {}
}  // namespace profiles

namespace fight_state {
bool RoundStarted() { return true; }
bool Take(Result*) { return false; }
int State(uint8_t*) { return g_world.game_state; }
int Mode(uint8_t*) { return g_world.mode; }
bool ReadFighter(uint8_t*, int player, FighterFrame* out) {
  *out = g_world.fighters[player];
  return true;
}
bool Position(uint8_t*, int player, float out[3]) {
  out[0] = 0;
  out[1] = player ? 125.0f : -125.0f;
  out[2] = 0;
  return true;
}
bool SetPosition(uint8_t*, int, const float*) { return true; }
void DumpPlayers(uint8_t*) {}
void Watch(uint8_t*) {}
bool Paused() { return false; }
}  // namespace fight_state

namespace notify {
void Attention(bool) {}
bool InFront() { return g_world.in_front; }
void BringToFront() {}
}  // namespace notify

namespace discord {
void SetPresence(const std::string&, const std::string&, int64_t) {}
std::string FlagEmoji(const std::string&) { return {}; }
}  // namespace discord

// The pictures: a fighter's face of the game on a color of its own ("face:Scorpion").
namespace avatars {
std::string MineHash() { return g_world.name.empty() ? std::string() : "face:Scorpion"; }
void ChooseFile() {}
void UseFile(const std::string&) {}
void UseDiscord() {}
void Remove() {}
bool Busy() { return false; }
std::string Note() { return {}; }
bool ShowOthers() { return true; }
bool Draw(ImDrawList* list, const std::string& hash, const ImVec2& pos, float size, float, ImU32, float) {
  if (hash.rfind("face:", 0) != 0) return false;
  const std::string face = hash.substr(5);
  uint32_t h = 7;
  for (char c : face) h = h * 31 + uint8_t(c);
  ImVec4 a(0, 0, 0, 1), b(0, 0, 0, 1);
  ImGui::ColorConvertHSVtoRGB(float(h % 360) / 360.0f, 0.55f, 0.62f, a.x, a.y, a.z);
  ImGui::ColorConvertHSVtoRGB(float(h % 360) / 360.0f, 0.70f, 0.24f, b.x, b.y, b.z);
  const ImU32 top = ImGui::ColorConvertFloat4ToU32(a), bottom = ImGui::ColorConvertFloat4ToU32(b);
  const ImVec2 end(pos.x + size, pos.y + size);
  list->AddRectFilledMultiColor(pos, end, top, top, bottom, bottom);
  list->PushClipRect(pos, end, true);
  ui::DrawFace(list, face, pos, size);
  list->PopClipRect();
  return true;
}
}  // namespace avatars

namespace updater {
Status GetStatus() { return g_world.updater; }
void Dismiss() { g_world.updater.dismissed = true; }
void CheckNow() {}
void Download() {}
void InstallAndRestart() {}
void Restart() {}
void Open(const std::string&) {}
std::string LogsFolder() { return "logs"; }
}  // namespace updater

namespace hardware {
Info Detect(bool) {
  Info info;
  info.gpu = "NVIDIA GeForce RTX 3060";
  info.vram = 12ull << 30;
  info.ram = 16ull << 30;
  return info;
}
}  // namespace hardware

namespace renderer_start {
std::string SwappedText() { return g_world.swapped; }
}  // namespace renderer_start

namespace last_exit {
std::string Text() { return g_world.closed; }
}  // namespace last_exit

namespace kratos {
bool Installed() { return true; }
Fetch FetchStatus() { return g_world.fetch; }
}  // namespace kratos

namespace plugins {
std::vector<std::string> Loaded() { return {}; }
}  // namespace plugins

namespace vita_costumes {
bool Installed() { return true; }
std::string Summary() { return "16"; }
bool PackMissing() { return false; }
}  // namespace vita_costumes

namespace gpu_driver {
void ResetFailedStarts() {}
}  // namespace gpu_driver

namespace overlay_input {
void SetOpen(Window, bool) {}
bool AnyOpen() { return ui::hub::IsOpen(); }
bool IsOpen(Window) { return false; }
bool FromKeys() { return false; }
bool ToggleOptionsPressed() { return false; }
bool ToggleOnlinePressed() { return false; }
bool PracticeRecordPressed() { return false; }
bool PracticePlayPressed() { return false; }
bool PracticeLoopPressed() { return false; }
void SetPracticeCombos(bool) {}
void SetChatCombos(bool) {}
int TabStep() {  // (the preview's --press)
  return ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) ? -1 : ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) ? 1 : 0;
}
bool ClosePressed() { return false; }
void PageScroll() {}
}  // namespace overlay_input

namespace controls {
void CaptureNextKey(bool) {}
int TakeCapturedKey() { return -1; }
std::vector<Device> Devices() {
  return {{"Xbox Wireless Controller", 1, false, false}, {"DualSense Wireless Controller", 2, false, false}, {"Teclado", 1, true, false}};
}
const std::vector<Action>& Actions() {
  static const std::vector<Action> actions = {
      {"keybind_dpad_up", "Arriba", "D-pad"},     {"keybind_dpad_down", "Abajo", "D-pad"},
      {"keybind_dpad_left", "Izquierda", "D-pad"}, {"keybind_dpad_right", "Derecha", "D-pad"},
      {"keybind_x", "Golpe 1", "X"},               {"keybind_y", "Golpe 2", "Y"},
      {"keybind_a", "Golpe 3", "A"},               {"keybind_b", "Golpe 4", "B"},
      {"keybind_right_trigger", "Bloqueo", "RT"},  {"keybind_start", "Pausa", "START"}};
  return actions;
}
const std::vector<Action>& SecondPlayerActions() { return Actions(); }
std::string KeysLabel(const std::string& bind) { return bind.empty() ? "W" : bind; }
std::string KeyName(int) { return "W"; }
}  // namespace controls

}  // namespace mk9
