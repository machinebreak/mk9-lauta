// mk9-lauta (2026-11-18): see mk9_practice_record.h.
#include "mk9_touch.h"
#include "mk9_practice_record.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "imgui.h"
#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "mk9_overlay_input.h"
#include "online/fight_state.h"
#include "online/i18n.h"
#include "online/netplay.h"
#include "options_ui.h"
#include "renut_engine/gpu/overlay/overlay_ui.h"
#include "ui/mk_art.h"
#include "ui/mk_style.h"

REXCVAR_DEFINE_BOOL(mk9_practice_record, true, "MK9",
                    "Practice: the opponent recorded (F5 or BACK + LB: the player's controller drives the dummy) and "
                    "played back on it (F6 or BACK + RB; F7 or BACK + X: in a loop). F2 > Juego");

// mk9-lauta (2026-11-23): a player asked for it: the opponent's strings go one way when they hit and another when they
// are blocked (pushback, what it can cancel into), so a pressure to escape from is recorded against a block
REXCVAR_DEFINE_STRING(mk9_practice_record_guard, "none", "MK9",
                      "Practice: player 1's fighter while the opponent is recorded: none (stands still), stand (blocks "
                      "standing) or crouch (blocks crouching); the block is the game's own button, RT");
// mk9-lauta (2026-11-23): a player asked for it: Practice's reset (the game's own, BACK) in a corner
REXCVAR_DEFINE_STRING(mk9_practice_reset, "middle", "MK9",
                      "Practice: where BACK's reset leaves the fighters: middle (the game's own), left (the left corner, "
                      "player 1 against the wall) or right (the right corner, the opponent against the wall). BACK + "
                      "left or right on the pad chooses for that reset");
// mk9-lauta (2026-12-22): how much of it is on the screen (F2 > Interfaz)
REXCVAR_DEFINE_STRING(mk9_practice_panel, "compact", "MK9",
                      "Practice: the recorder's line at the bottom: compact (while it records or plays), full (its keys "
                      "too) or off (nothing; the keys work all the same)")
    .allowed({"compact", "full", "off"});
REXCVAR_DEFINE_STRING(mk9_practice_record_test, "", "MK9",
                      "Tests: the keys pressed at these seconds of the game, \"82:record,88:record,90:play,95:loop\"")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mk9::practice_record {
namespace {

using i18n::T;

constexpr int kModePractice = 2;  // the game object's +8 (fight_state::Mode)
// X_INPUT_GAMEPAD's buttons
constexpr uint16_t kDown = 0x0002, kLeft = 0x0004, kRight = 0x0008, kStart = 0x0010, kBack = 0x0020;
constexpr size_t kMaxFrames = 60 * 60;  // 60 s at the game's 60 frames a second

enum class Mode : int { kIdle = 0, kRecording = 1, kPlaying = 2 };
enum Request : int { kNone = 0, kRecord = 1, kPlay = 2, kLoop = 3 };

struct Frame {
  uint8_t pad[12];   // X_INPUT_GAMEPAD as the guest has it (big-endian)
  bool dummy_right;  // the dummy to the right of player 1 when it was recorded
};

// The game thread's.
Mode g_mode = Mode::kIdle;
std::vector<Frame> g_frames;
size_t g_pos = 0;
uint8_t g_live[12] = {};      // player 1's pad this frame (recording: the dummy's)
uint8_t g_given[12] = {};     // the last pad given to player 2
uint32_t g_packet = 1;        // player 2's packet number: a new one at each change, as XInput counts
uint16_t g_prev_buttons = 0;  // player 1's buttons the frame before (START's press)
bool g_practice = false;      // a Practice fight's frame (the feature on, no online session)
bool g_dummy_right = true;    // the dummy (player 2) to the right of player 1, this frame
// The fight's side to side: the actors' location's axis on which the fighters stand apart at the fight's start, and its
// sign toward the screen's right (player 1 starts on the left). MK9's: y, -125 and 125 (the log's "[practice] side").
int g_axis = 1;
float g_sign = 1.0f;
bool g_oriented = false;

// The keys' requests (UI thread) and what the panel shows.
// mk9-lauta (2026-11-23): the reset in a corner (the game's own reset first, then the pair carried to the wall). The
// game stops a fighter at the stage's wall (±1300 on the Courtyard; each stage its own), so the pair goes 200 units a
// frame toward the corner, the same distance apart, until the one in front stops short of where it was put: that is
// the wall. Then the one in front at the wall and the other the reset's 250 away. Two at the wall in one frame would
// end one on the other and change sides. Game thread.
enum Corner : int { kCornerMiddle = 0, kCornerLeft = 1, kCornerRight = 2 };
bool g_practice_fight = false;  // a Practice fight's frame (the recording on or not)
// mk9-lauta (2026-12-09): the dummy's controller, once the recording or a playback made it there, stays there (neutral)
// for the rest of Practice: START's pause stopped the playback and so took it away the same frame, and the game paused
// on "controller disconnected" for player 2, which no one could answer
bool g_dummy_kept = false;
bool g_dummy_real = false;  // this frame, player 2's own controller answered (its XInputGetState came back 0)
int g_corner_request = -1;     // a reset was asked (BACK): its corner, -1 none
int g_corner = kCornerMiddle;  // the reset under way
int g_corner_frames = 0;       // frames since the BACK
int g_corner_steps = 0;        // steps toward the wall
float g_corner_put = 0.0f;     // where the one in front was put the frame before (on the axis)
constexpr float kCornerStep = 200.0f, kResetApart = 250.0f;

std::atomic<int> g_request{kNone};
std::atomic<bool> g_loop{false};
std::atomic<int> g_view_mode{0};
std::atomic<uint32_t> g_view_frames{0}, g_view_pos{0};
std::atomic<bool> g_view_practice{false};
// mk9-lauta (2026-12-22): whether the dummy follows the controller while it is recorded: it stands as it was after half
// a second of buttons (not HUMANA in the game's pause menu): the panel says what to change
std::atomic<bool> g_view_stuck{false};
bool g_followed = false;     // it moved since the recording began
int g_pressed_frames = 0;    // frames with something pressed since then
uint32_t g_rest_action = 0;  // what it was doing then, and where
float g_rest_at[3] = {};

uint16_t Be16(const uint8_t* p) { return uint16_t(uint16_t(p[0]) << 8 | p[1]); }
void PutBe16(uint8_t* p, uint16_t v) {
  p[0] = uint8_t(v >> 8);
  p[1] = uint8_t(v);
}
uint32_t Be32(const uint8_t* p) {
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
void PutBe32(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v >> 24);
  p[1] = uint8_t(v >> 16);
  p[2] = uint8_t(v >> 8);
  p[3] = uint8_t(v);
}

// mk9-lauta (2026-11-23): the corner a BACK asks for (X_INPUT_GAMEPAD as the guest has it): left or right held on the
// d-pad or the stick, else mk9_practice_reset's
int CornerAsked(const uint8_t* pad) {
  const uint16_t buttons = Be16(pad);
  const int16_t lx = int16_t(Be16(pad + 4));
  const bool left = (buttons & kLeft) || lx < -16000, right = (buttons & kRight) || lx > 16000;
  if (left != right) return left ? kCornerLeft : kCornerRight;
  const std::string chosen = REXCVAR_GET(mk9_practice_reset);
  return chosen == "left" ? kCornerLeft : chosen == "right" ? kCornerRight : kCornerMiddle;
}

void SetMode(Mode mode, const char* why) {
  if (g_mode == mode) return;
  g_mode = mode;
  if (mode != Mode::kIdle) g_dummy_kept = true;
  g_pos = 0;
  REXLOG_INFO("[practice] {} ({} frames recorded)", why, g_frames.size());
}

// A recorded pad as it plays now: left and right swapped (the d-pad and the left stick) when the dummy is on the other
// side of player 1 than when it was recorded, so forward stays forward.
void Mirror(uint8_t* pad) {
  uint16_t buttons = Be16(pad);
  const bool left = (buttons & kLeft) != 0, right = (buttons & kRight) != 0;
  buttons = uint16_t((buttons & ~(kLeft | kRight)) | (left ? kRight : 0) | (right ? kLeft : 0));
  PutBe16(pad, buttons);
  const int16_t lx = int16_t(Be16(pad + 4));
  PutBe16(pad + 4, uint16_t(lx == INT16_MIN ? INT16_MAX : int16_t(-lx)));
}

// Player 2's X_INPUT_STATE: the pad, its packet number new when the pad changed.
void Give(uint8_t* out, const uint8_t* pad) {
  if (std::memcmp(pad, g_given, sizeof(g_given)) != 0) {
    std::memcpy(g_given, pad, sizeof(g_given));
    ++g_packet;
  }
  PutBe32(out, g_packet);
  std::memcpy(out + 4, pad, 12);
}

std::string Seconds(uint32_t frames) { return fmt::format("{:.1f} s", double(frames) / 60.0); }

// mk9-lauta (2026-11-23): player 1's fighter while recording (mk9_practice_record_guard), as the panel says it
const char* GuardLabel(const std::string& guard) {
  return guard == "stand" ? "Tu luchador: se cubre de pie" : guard == "crouch" ? "Tu luchador: se cubre agachado"
                                                                                : "Tu luchador: quieto";
}

// mk9-lauta (2026-12-22): one line at the bottom, between the two super meters, with the game's own recorder's art (it
// was a box of seven lines at the right, over the fighters, for the whole fight). mk9_practice_panel: compact (while
// something is recorded or played, a moment after it, and the keys once as Practice starts), full (the keys stay) or
// off; the keys work all the same. The touch controls get buttons of their own: a phone has neither the keys nor BACK.
class Panel : public renut::gpu::overlay::Dialog {
 public:
  void Draw() override {
    if (!REXCVAR_GET(mk9_practice_record) || !g_view_practice.load(std::memory_order_relaxed)) {
      in_practice_ = false;
      return;
    }
    const double now = ImGui::GetTime();
    if (!in_practice_) {
      in_practice_ = true;
      if (!told_keys_) keys_until_ = now + 9.0;  // the first Practice fight: which keys there are
      told_keys_ = true;
      note_.clear();
    }
    Keys(now);
    const Mode mode = Mode(g_view_mode.load(std::memory_order_relaxed));
    if (mode == Mode::kIdle && was_ != Mode::kIdle && g_view_frames.load(std::memory_order_relaxed)) keys_until_ = now + 7.0;
    was_ = mode;
    const std::string how = REXCVAR_GET(mk9_practice_panel);
    if (how == "off" || fight_state::Paused() || overlay_input::AnyOpen()) return;
    if (touch::Visible()) Buttons(mode);
    Line(mode, how == "full", now);
  }

 private:
  // The keys: F5 / F6 / F7, or BACK + LB / RB / X on a controller (overlay_input keeps those from the game).
  void Keys(double now) {
    if (ImGui::GetIO().WantTextInput) return;
    if (ImGui::IsKeyPressed(ImGuiKey_F5, false) || overlay_input::PracticeRecordPressed()) g_request = kRecord;
    if (ImGui::IsKeyPressed(ImGuiKey_F6, false) || overlay_input::PracticePlayPressed()) Play(now);
    if (ImGui::IsKeyPressed(ImGuiKey_F7, false) || overlay_input::PracticeLoopPressed()) Loop(now);
    // F8: player 1's fighter while recording, the next of the three (kept in mk9.toml, as F2 does)
    if (ImGui::IsKeyPressed(ImGuiKey_F8, false)) {
      const std::string guard = REXCVAR_GET(mk9_practice_record_guard);
      const char* next = guard == "stand" ? "crouch" : guard == "crouch" ? "none" : "stand";
      rex::cvar::SetFlagByName("mk9_practice_record_guard", next);
      options_ui::SaveToConfig({{"mk9_practice_record_guard", next}});
      Say(T(GuardLabel(next)), now);
    }
  }
  void Play(double now) {
    if (g_view_frames.load(std::memory_order_relaxed)) g_request = kPlay;
    else Say(T("Todavía no grabaste nada"), now);
  }
  void Loop(double now) {
    g_request = kLoop;
    Say(T(g_loop.load(std::memory_order_relaxed) ? "Reproducir una vez" : "Reproducir en bucle"), now);  // (as it will be)
  }
  void Say(const char* text, double now) {
    note_ = text;
    note_until_ = now + 2.5;
  }

  void Line(Mode mode, bool full, double now) {
    using namespace ui;
    const uint32_t frames = g_view_frames.load(std::memory_order_relaxed), pos = g_view_pos.load(std::memory_order_relaxed);
    const bool loop = g_loop.load(std::memory_order_relaxed), finger = touch::Visible();
    const float h = std::round(U(34.0f)), cap = std::round(U(15.0f)), size = U(17.0f), key = std::round(U(27.0f));
    ImDrawList* list = ImGui::GetBackgroundDrawList();
    const ImVec2 at = InFrame(0.5f, finger ? 0.865f : 0.984f);
    float y = std::round(at.y - h);
    std::vector<Bit> bits;
    if (mode != Mode::kIdle) {
      const bool recording = mode == Mode::kRecording;
      bits.push_back(Mark(recording ? Art::kRecordDot : Art::kPlayMark, h, recording ? 0.55f + 0.45f * std::cos(float(now) * 6.0f) : 1.0f));
      bits.push_back(WordsBit(Upper(T(recording ? "Grabando" : "Reproduciendo")), recording ? kInkBad : kInkGood, cap, h));
      bits.push_back(Bar(recording ? float(frames) / float(kMaxFrames) : frames ? float(pos) / float(frames) : 0.0f, h, recording));
      bits.push_back(TextBit(recording ? Seconds(frames) : Seconds(pos) + " / " + Seconds(frames), color::kText, size, h));
      if (!recording && loop) bits.push_back(TextBit(T("En bucle"), color::kGold, size, h));
      if (!finger) {
        bits.push_back(recording ? PromptBit({Art::kPadBack, Art::kPadLB}, "F5", T("Terminar"), key, h)
                                 : PromptBit({Art::kPadBack, Art::kPadRB}, "F6", T("Parar"), key, h));
      }
      DrawLine(list, at.x, y, h, bits, false, 1.0f, U(14.0f));
      y -= h + U(4.0f);
      if (recording && g_view_stuck.load(std::memory_order_relaxed)) {  // its controller does not drive it
        DrawLine(list, at.x, y, h, {TextBit(T("¿El rival no se mueve? Ponelo en HUMANA: Pausa > Opciones de IA > Tipo de enemigo"), color::kWarn, size, h)});
        y -= h + U(4.0f);
      }
    } else if (!finger && (full || now < keys_until_)) {
      const float alpha = full ? 1.0f : std::clamp(float(keys_until_ - now) / 0.6f, 0.0f, 1.0f);
      bits.push_back(PromptBit({Art::kPadBack, Art::kPadLB}, "F5", T(frames ? "Grabar de nuevo" : "Grabar al rival"), key, h, alpha));
      if (frames) {
        bits.push_back(PromptBit({Art::kPadBack, Art::kPadRB}, "F6", T("Reproducir"), key, h, alpha));
        bits.push_back(PromptBit({Art::kPadBack, Art::kPadX}, "F7", T(loop ? "En bucle" : "Una vez"), key, h, alpha));
      }
      if (full && !PadInUse()) bits.push_back(PromptBit({}, "F8", T(GuardLabel(REXCVAR_GET(mk9_practice_record_guard))), key, h, alpha));
      DrawLine(list, at.x, y, h, bits, false, alpha, U(26.0f));
      y -= h + U(4.0f);
    }
    if (!note_.empty() && now < note_until_) {
      const float alpha = std::clamp(float(note_until_ - now) / 0.4f, 0.0f, 1.0f);
      DrawLine(list, at.x, y, h, {TextBit(note_, Fade(color::kGold, alpha), size, h)}, false, alpha);
    }
  }

  // The recorder's red dot or green triangle.
  static ui::Bit Mark(ui::Art art, float h, float alpha) {
    const float s = std::round(h * 0.92f);
    return {s * 0.62f, [=](ImDrawList* list, float x, float y) {
              const ImVec2 a(x - s * 0.19f, y + (h - s) * 0.5f), b(a.x + s, a.y + s);
              if (ui::Draw(list, art, a, b, ui::Fade(IM_COL32_WHITE, alpha))) return;
              const ImVec2 c((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
              if (art == ui::Art::kRecordDot) list->AddCircleFilled(c, s * 0.26f, ui::Fade(IM_COL32(232, 40, 28, 255), alpha));
              else list->AddTriangleFilled(ImVec2(c.x - s * 0.2f, c.y - s * 0.26f), ImVec2(c.x - s * 0.2f, c.y + s * 0.26f), ImVec2(c.x + s * 0.28f, c.y), ui::color::kGood);
            }};
  }

  // Its bar, slanted at the right end, filled so far.
  static ui::Bit Bar(float t, float h, bool recording) {
    const float w = std::round(ui::U(168.0f)), bar = std::round(w * 36.0f / 256.0f);
    return {w, [=](ImDrawList* list, float x, float y) {
              const float top = std::round(y + (h - bar) * 0.5f);
              const bool art = ui::Draw(list, ui::Art::kRecordFrame, ImVec2(x, top - w * 2.0f / 256.0f), ImVec2(x + w, top + w * 38.0f / 256.0f));
              if (!art) list->AddRectFilled(ImVec2(x, top), ImVec2(x + w, top + bar), IM_COL32(16, 14, 14, 220));
              // inside the frame's lines, its right end as slanted as the frame's
              const float k = w / 256.0f, x0 = x + 6.0f * k, y0 = top + 5.0f * k, y1 = top + 28.0f * k, slant = 13.0f * k;
              const float x1 = x0 + (244.0f * k - (x0 - x)) * std::clamp(t, 0.0f, 1.0f);
              const ImU32 light = recording ? IM_COL32(236, 66, 40, 235) : IM_COL32(120, 206, 70, 235);
              const ImU32 deep = recording ? IM_COL32(128, 16, 10, 235) : IM_COL32(40, 104, 22, 235);
              if (x1 <= x0 + 1.0f) return;
              list->PushClipRect(ImVec2(x0, y0), ImVec2(x1 + 1.0f, y1), true);
              const int from = list->VtxBuffer.Size;
              list->AddQuadFilled(ImVec2(x0, y0), ImVec2(x1, y0), ImVec2(x1 - slant, y1), ImVec2(x0, y1), IM_COL32_WHITE);
              for (int i = from; i < list->VtxBuffer.Size; ++i) {
                ImDrawVert& v = list->VtxBuffer[i];
                v.col = (v.col & IM_COL32_A_MASK) ? ui::Blend(light, deep, (v.pos.y - y0) / (y1 - y0)) : v.col;
              }
              list->PopClipRect();
            }};
  }

  // The touch controls on the screen: record, play and loop as three small buttons at the bottom, out of the thumbs' way.
  // Always the three, so that none moves under the finger (play and loop are faint until something is recorded).
  void Buttons(Mode mode) {
    using namespace ui;
    const uint32_t frames = g_view_frames.load(std::memory_order_relaxed);
    const float unit = std::max(renut::gpu::overlay::FrameHeightInOutput(), 360.0f) / 1080.0f;  // the touch controls' unit
    const float size = std::round(92.0f * unit), gap = std::round(14.0f * unit);
    constexpr int count = 3;
    const ImVec2 at = InFrame(0.5f, 0.985f);
    const float width = size * float(count) + gap * float(count - 1);
    ImGui::SetNextWindowPos(ImVec2(std::round(at.x - width * 0.5f), std::round(at.y - size)), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(width, size), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
    const bool open = ImGui::Begin("##practice_touch", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                                                                    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                                                                    ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    ImGui::PopStyleVar(3);
    if (open) {
      ImDrawList* list = ImGui::GetWindowDrawList();
      const bool loop = g_loop.load(std::memory_order_relaxed);
      for (int i = 0; i < count; ++i) {
        const ImVec2 a(ImGui::GetWindowPos().x + float(i) * (size + gap), ImGui::GetWindowPos().y), b(a.x + size, a.y + size);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(i);
        const bool pressed = ImGui::InvisibleButton("##do", ImVec2(size, size));
        ImGui::PopID();
        const bool ready = i == 0 || frames || mode != Mode::kIdle;
        const bool on = i == 0 ? mode == Mode::kRecording : i == 1 ? mode == Mode::kPlaying : loop && ready;
        const float alpha = ready ? 1.0f : 0.4f;
        const ImVec2 c((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
        list->AddRectFilled(a, b, IM_COL32(8, 4, 4, 150));
        list->AddRect(a, b, on ? color::kGold : Fade(color::kGoldDim, 0.8f * alpha), 0, 0, std::max(1.0f, 2.0f * unit));
        const float in = size * 0.14f;
        if (i < 2) {
          if (!ui::Draw(list, i ? Art::kPlayMark : Art::kRecordDot, ImVec2(a.x + in, a.y + in), ImVec2(b.x - in, b.y - in), Fade(IM_COL32_WHITE, alpha))) {
            const float s = size * 0.2f;  // (without the game's art)
            if (i) list->AddTriangleFilled(ImVec2(c.x - s * 0.8f, c.y - s), ImVec2(c.x - s * 0.8f, c.y + s), ImVec2(c.x + s, c.y), Fade(color::kGood, alpha));
            else list->AddCircleFilled(c, s, IM_COL32(232, 40, 28, 255));
          }
        } else {  // two arrows going round
          const float r = size * 0.22f, t = std::max(2.0f, 5.0f * unit);
          const ImU32 ink = loop && ready ? color::kGold : Fade(color::kFaint, alpha);
          for (const float from : {0.5f, 3.64f}) {
            list->PathArcTo(c, r, from, from + 2.3f, 16);
            list->PathStroke(ink, 0, t);
            const float end = from + 2.3f;
            const ImVec2 tip(c.x + std::cos(end) * r, c.y + std::sin(end) * r), way(-std::sin(end), std::cos(end)), out(std::cos(end), std::sin(end));
            const float k = size * 0.11f;
            list->AddTriangleFilled(ImVec2(tip.x + way.x * k * 1.3f, tip.y + way.y * k * 1.3f), ImVec2(tip.x + out.x * k, tip.y + out.y * k),
                                    ImVec2(tip.x - out.x * k, tip.y - out.y * k), ink);
          }
        }
        if (!pressed) continue;
        const double now = ImGui::GetTime();
        if (i == 0) g_request = kRecord;
        else if (i == 1) Play(now);
        else Loop(now);
      }
    }
    ImGui::End();
  }

  bool in_practice_ = false, told_keys_ = false;
  Mode was_ = Mode::kIdle;
  double keys_until_ = 0.0, note_until_ = 0.0;
  std::string note_;
};

}  // namespace

void OnFrame(uint8_t* base) {
  const bool practice_mode = !netplay::SessionGame() && fight_state::Mode(base) == kModePractice;
  if (!practice_mode && g_dummy_kept) {
    g_dummy_kept = false;
    REXLOG_INFO("[practice] out of Practice: the dummy's controller goes");
  }
  const bool fight = practice_mode && fight_state::State(base) == fight_state::kStatePlay;
  const bool practice = fight && REXCVAR_GET(mk9_practice_record);
  overlay_input::SetPracticeCombos(practice);
  // the fighters' places (the fight's sides taken at its start, the feature on or not: it can be turned on in a fight)
  float p1[3] = {}, p2[3] = {};
  const bool placed = fight && fight_state::Position(base, 0, p1) && fight_state::Position(base, 1, p2);
  if (!fight) g_oriented = false;
  if (placed && !g_oriented) {
    const float dx = p2[0] - p1[0], dy = p2[1] - p1[1];
    if (std::fabs(dx) + std::fabs(dy) > 10.0f) {
      g_axis = std::fabs(dx) > std::fabs(dy) ? 0 : 1;
      g_sign = (g_axis == 0 ? dx : dy) < 0.0f ? -1.0f : 1.0f;
      g_oriented = true;
      g_dummy_right = true;
      REXLOG_INFO("[practice] side: the fighters at ({:.1f}, {:.1f}, {:.1f}) and ({:.1f}, {:.1f}, {:.1f}): axis {}{}", p1[0],
                  p1[1], p1[2], p2[0], p2[1], p2[2], g_sign < 0.0f ? "-" : "+", g_axis == 0 ? "x" : "y");
    }
  }
  if (placed && g_oriented) {
    const float apart = g_sign * (p2[g_axis] - p1[g_axis]);
    if (std::fabs(apart) > 1.0f && (apart > 0.0f) != g_dummy_right) {  // (one over the other: the side kept)
      g_dummy_right = apart > 0.0f;
      if (g_mode != Mode::kIdle) {
        REXLOG_INFO("[practice] the dummy now on the {} of player 1", g_dummy_right ? "right" : "left");
      }
    }
  }
  // (tests: MK9_TEST_LOG_POSITIONS: the fighters' places in the log four times a second)
  static const bool log_positions = std::getenv("MK9_TEST_LOG_POSITIONS") != nullptr;
  static uint32_t log_count = 0;
  // mk9-lauta (2026-11-23): the reset in a corner, a step a frame (see g_corner)
  g_practice_fight = fight;
  if (!fight) {
    g_corner_request = -1;
    g_corner = kCornerMiddle;
  }
  if (g_corner_request >= 0) {
    g_corner = g_corner_request;
    g_corner_request = -1;
    g_corner_frames = 0;
    g_corner_steps = 0;
  }
  if (g_corner != kCornerMiddle && placed && g_oriented) {
    ++g_corner_frames;
    // the one in front (player 1 toward its own side, the opponent toward the other) and the way there
    const bool p1_front = g_corner == kCornerLeft;
    const float way = (p1_front ? -1.0f : 1.0f) * g_sign;
    float* front = p1_front ? p1 : p2;
    float* back = p1_front ? p2 : p1;
    if (g_corner_frames > 2) {  // the game's reset done (it puts them back the frame after BACK)
      const bool stopped = g_corner_steps > 0 && way * (g_corner_put - front[g_axis]) > 20.0f;
      if (stopped || g_corner_steps >= 30) {
        const float wall = front[g_axis];
        front[g_axis] = wall;
        back[g_axis] = wall - way * kResetApart;
        fight_state::SetPosition(base, p1_front ? 0 : 1, front);
        fight_state::SetPosition(base, p1_front ? 1 : 0, back);
        REXLOG_INFO("[practice] reset in the {} corner: the wall at {:.1f} ({} steps)", p1_front ? "left" : "right", wall,
                    g_corner_steps);
        g_corner = kCornerMiddle;
      } else {
        front[g_axis] += way * kCornerStep;
        back[g_axis] = front[g_axis] - way * kResetApart;
        g_corner_put = front[g_axis];
        fight_state::SetPosition(base, p1_front ? 0 : 1, front);
        fight_state::SetPosition(base, p1_front ? 1 : 0, back);
        ++g_corner_steps;
      }
    }
  }
  if (log_positions && placed && (++log_count % 15) == 0) {
    REXLOG_INFO("[practice] pos p1 ({:.1f}, {:.1f}, {:.1f}) p2 ({:.1f}, {:.1f}, {:.1f})", p1[0], p1[1], p1[2], p2[0], p2[1],
                p2[2]);
  }
  if (!practice) {
    if (g_practice) SetMode(Mode::kIdle, "out of a Practice fight: the recording kept, stopped");
    g_practice = false;
    g_request = kNone;
    g_view_practice = false;
    return;
  }
  g_practice = true;
  // tests: the keys at given seconds (mk9_practice_record_test)
  static const std::string test = REXCVAR_GET(mk9_practice_record_test);
  if (!test.empty()) {
    static const auto started = std::chrono::steady_clock::now();
    static size_t next = 0;
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    while (next < test.size()) {
      const size_t colon = test.find(':', next), comma = test.find(',', next);
      if (colon == std::string::npos) break;
      const double at = std::atof(test.substr(next, colon - next).c_str());
      if (at > now) break;
      const std::string what = test.substr(colon + 1, comma == std::string::npos ? std::string::npos : comma - colon - 1);
      g_request = what == "record" ? kRecord : what == "play" ? kPlay : what == "loop" ? kLoop : kNone;
      next = comma == std::string::npos ? test.size() : comma + 1;
      break;
    }
  }
  switch (g_request.exchange(kNone)) {
    case kRecord:
      if (g_mode == Mode::kRecording) {
        SetMode(Mode::kIdle, "recording ended (F5)");
      } else {
        g_frames.clear();
        g_followed = false;
        g_pressed_frames = 0;
        fight_state::FighterFrame dummy;
        g_rest_action = fight_state::ReadFighter(base, 1, &dummy) ? dummy.action : 0;
        std::memcpy(g_rest_at, p2, sizeof(g_rest_at));
        SetMode(Mode::kRecording, g_dummy_right ? "recording the dummy (F5), on the right: player 1's controller drives it"
                                                : "recording the dummy (F5), on the left: player 1's controller drives it");
      }
      break;
    case kPlay:
      if (g_mode == Mode::kPlaying) {
        SetMode(Mode::kIdle, "playback stopped (F6)");
      } else if (!g_frames.empty()) {
        SetMode(Mode::kPlaying, g_dummy_right ? (g_loop ? "the recording plays on the dummy, on the right, in a loop (F6)"
                                                        : "the recording plays on the dummy, on the right (F6)")
                                              : (g_loop ? "the recording plays on the dummy, on the left, in a loop (F6)"
                                                        : "the recording plays on the dummy, on the left (F6)"));
      }
      break;
    case kLoop: g_loop = !g_loop; break;
    default: break;
  }
  if (g_mode == Mode::kRecording && !g_followed) {
    const auto pushed = [](int16_t v) { return v > 16000 || v < -16000; };
    const bool pressing = (Be16(g_live) & ~(kStart | kBack)) || g_live[2] > 60 || g_live[3] > 60 ||
                          pushed(int16_t(Be16(g_live + 4))) || pushed(int16_t(Be16(g_live + 6)));
    if (pressing) ++g_pressed_frames;
    fight_state::FighterFrame dummy;
    g_followed = (fight_state::ReadFighter(base, 1, &dummy) && dummy.action != g_rest_action) ||
                 (placed && std::fabs(p2[0] - g_rest_at[0]) + std::fabs(p2[1] - g_rest_at[1]) > 4.0f);
  }
  g_view_stuck = g_mode == Mode::kRecording && !g_followed && g_pressed_frames > 30;
  g_view_mode = int(g_mode);
  g_view_frames = uint32_t(g_frames.size());
  g_view_pos = uint32_t(g_pos);
  g_view_practice = true;
}

// Player 2's blocks while the dummy's controller is kept and nothing plays on it: there, idle, unless player 2's own
// controller answers (the result comes first, then the capabilities and the state).
void KeepDummy(uint8_t* base, uint32_t tag, uint32_t data, uint32_t size, uint32_t r1) {
  uint8_t* out = base + data;
  if (tag == 0x00FF0003 && size == 4 && data - r1 < 0x400) {
    g_dummy_real = Be32(out) == 0;
    if (!g_dummy_real) PutBe32(out, 0);
  } else if (g_dummy_real) {
    return;
  } else if (tag == 0x00FF0002 && size == 20) {
    static const uint8_t caps[20] = {1,    1,    0,    0,    0xF3, 0xFF, 0xFF, 0xFF, 0xFF, 0xC0,
                                     0xFF, 0xC0, 0xFF, 0xC0, 0xFF, 0xC0, 0xFF, 0xFF, 0xFF, 0xFF};
    std::memcpy(out, caps, sizeof(caps));
  } else if (tag == 0x00FF0002 && size == 16) {
    static const uint8_t idle[12] = {};
    Give(out, idle);
  }
}

void OnPadBlock(uint8_t* base, uint32_t tag, uint32_t data, uint32_t size, uint32_t user, uint32_t r1) {
  if (!data) return;
  if (!g_practice_fight) {
    if (g_dummy_kept && user == 1) KeepDummy(base, tag, data, size, r1);
    return;
  }
  if (!g_practice) {
    // the recording off: only BACK's reset in a corner
    if (tag == 0x00FF0002 && size == 16 && user == 0) {
      const uint8_t* pad = base + data + 4;
      const uint16_t buttons = Be16(pad);
      if ((buttons & kBack) && !(g_prev_buttons & kBack)) g_corner_request = CornerAsked(pad);
      g_prev_buttons = buttons;
    }
    return;
  }
  uint8_t* out = base + data;
  if (tag == 0x00FF0002 && size == 16 && user == 0) {
    // player 1: START's press ends a recording or a playback (and goes on to the game: the pause is the player's)
    const uint16_t buttons = Be16(out + 4);
    const bool start = (buttons & kStart) && !(g_prev_buttons & kStart);
    // mk9-lauta (2026-11-23): BACK resets the fight's places (the game's own); with left or right held, in that corner
    if ((buttons & kBack) && !(g_prev_buttons & kBack) && g_mode != Mode::kRecording) {
      g_corner_request = CornerAsked(out + 4);
    }
    g_prev_buttons = buttons;
    if (g_mode == Mode::kIdle) return;
    if (start) {
      SetMode(Mode::kIdle, g_mode == Mode::kRecording ? "recording ended (START)" : "playback stopped (START)");
      return;
    }
    if (g_mode == Mode::kRecording) {
      std::memcpy(g_live, out + 4, 12);
      std::memset(out + 4, 0, 12);  // player 1's own fighter stands still
      // mk9-lauta (2026-11-23): or blocks, standing or crouching (mk9_practice_record_guard): the game's block (RT)
      const std::string guard = REXCVAR_GET(mk9_practice_record_guard);
      if (guard == "stand" || guard == "crouch") {
        out[4 + 3] = 0xFF;  // X_INPUT_GAMEPAD's right trigger
        if (guard == "crouch") PutBe16(out + 4, kDown);
      }
    }
    return;
  }
  if (user != 1) return;
  if (g_mode == Mode::kIdle) {
    if (g_dummy_kept) KeepDummy(base, tag, data, size, r1);
    return;
  }
  if (tag == 0x00FF0003 && size == 4 && data - r1 < 0x400) {
    PutBe32(out, 0);  // XInputGetState's result: player 2's controller is there
    return;
  }
  if (tag == 0x00FF0002 && size == 20) {
    // X_INPUT_CAPABILITIES of a standard gamepad (netplay::OverrideBlock's)
    static const uint8_t caps[20] = {1,    1,    0,    0,    0xF3, 0xFF, 0xFF, 0xFF, 0xFF, 0xC0,
                                     0xFF, 0xC0, 0xFF, 0xC0, 0xFF, 0xC0, 0xFF, 0xFF, 0xFF, 0xFF};
    std::memcpy(out, caps, sizeof(caps));
    return;
  }
  if (tag != 0x00FF0002 || size != 16) return;
  uint8_t pad[12];
  if (g_mode == Mode::kRecording) {
    std::memcpy(pad, g_live, sizeof(pad));
    PutBe16(pad, uint16_t(Be16(pad) & ~(kStart | kBack)));  // the dummy never pauses
    Frame f;
    std::memcpy(f.pad, pad, sizeof(pad));
    f.dummy_right = g_dummy_right;
    g_frames.push_back(f);
    if (g_frames.size() >= kMaxFrames) SetMode(Mode::kIdle, "recording ended (60 s)");
  } else {
    if (g_frames.empty()) {
      SetMode(Mode::kIdle, "nothing to play");
      return;
    }
    const Frame& f = g_frames[std::min(g_pos, g_frames.size() - 1)];
    std::memcpy(pad, f.pad, sizeof(pad));
    if (f.dummy_right != g_dummy_right) Mirror(pad);
    if (++g_pos >= g_frames.size()) {
      if (g_loop) {
        g_pos = 0;
      } else {
        SetMode(Mode::kIdle, "playback ended");
      }
    }
  }
  Give(out, pad);
}

void Install() {
  static std::once_flag once;
  std::call_once(once, [] {
    static Panel panel;
    renut::gpu::overlay::AddDialog(&panel);
  });
}

}  // namespace mk9::practice_record
