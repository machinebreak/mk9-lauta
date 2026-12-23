// mk9-lauta (2026-12-23): mk9_background.h.

#include "mk9_background.h"

#include "mk9_platform.h"

#if MK9_PC

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <list>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>
#include <utility>

#include <SDL3/SDL_events.h>

#include <fmt/format.h>
#include <rex/audio/sdl/sdl_audio_driver.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/system/guest_park.h>
#include <rex/thread/timer_queue.h>

#include "mk9_guest_call.h"
#include "online/fight_state.h"
#include "online/i18n.h"
#include "online/netplay.h"
#include "online/profiles.h"
#include "online/room.h"

REXCVAR_DEFINE_STRING(mk9_test_away, "", "MK9",
                      "Tests, on a PC: \"<seconds after the first frame>,<seconds>\": the game is taken for one out of "
                      "a phone's screen from then on for that long (mk9_background.h)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DECLARE(bool, mk9_online_notify);  // online/notify.cpp

extern std::atomic<uint32_t> g_mk9_times_away;  // src/mk9_frame_counter.cpp

namespace mk9::background {
namespace {

using Clock = std::chrono::steady_clock;
using mk9::i18n::T;
using rex::audio::sdl::SDLAudioDriver;

template <typename... Args>
std::string Tf(const char* es, Args&&... args) {
  return fmt::format(fmt::runtime(T(es)), std::forward<Args>(args)...);
}

struct WorkItem {
  const void* owner = nullptr;
  std::string title;
  std::function<std::string()> text;
};

// One time out of the screen with something that goes on: the thread that looks after it.
struct Keeper {
  bool over = false;      // the game is back
  bool finished = false;  // its thread did its last round
};

struct State {
  std::mutex mutex;
  std::condition_variable changed;
  bool away = false;
  std::list<WorkItem> works;
  std::shared_ptr<Keeper> keeper;
};
State& g = *new State;  // (never destroyed: threads that outlive main use it)
std::atomic<bool> g_away{false}, g_holding{false};
std::atomic<uint32_t> g_times{0};  // how many times it left the screen

// An online fight (or one watched live) that has not ended: the others in it do not wait for this game.
bool SessionRuns() {
  if (!netplay::SessionGame()) return false;
  const netplay::SessionInfo info = netplay::Info();
  return !info.ended && !info.replay;
}

#if defined(__ANDROID__)
constexpr int kRoomMinutes = 15;  // a room whose player does not come back is no use to anybody
constexpr int kWorkMinutes = 60;  // the copy of the disc from a slow card

struct Words {
  std::string title, text;
  bool operator==(const Words&) const = default;
};

// What goes on out of the screen, for the notification that lets it (no title: nothing does).
Words GoesOn() {
  {
    std::lock_guard lock(g.mutex);
    if (!g.works.empty()) {
      const std::string text = g.works.back().text();
      return text.empty() ? Words{} : Words{g.works.back().title, text};
    }
  }
  const room::State room = room::Snapshot();
  const char* const back = T("Tocá para volver al juego.");
  if (SessionRuns()) return {T("Tu pelea online sigue"), back};
  if (room.in_session || room.phase == room::Phase::kNone || room.phase == room::Phase::kWatching) return {};
  if (room.code.empty()) return {T("Buscando rival..."), back};
  return {Tf("La sala {} sigue abierta", room.code), back};
}

int LongestMinutes() {
  std::lock_guard lock(g.mutex);
  return g.works.empty() ? kRoomMinutes : kWorkMinutes;
}

bool ShowGoesOn(const Words& words) {
  return platform::KeepRunning(T("Lo que sigue en segundo plano"), words.title, words.text, LongestMinutes());
}

// The room's news since the last look, each in a notification.
class RoomNews {
 public:
  explicit RoomNews(const room::State& s) { Take(s); }

  void Look() {
    const room::State s = room::Snapshot();
    if (s.version == version_) return;
    if (REXCVAR_GET(mk9_online_notify)) Say(s);
    Take(s);
  }

 private:
  void Say(const room::State& s) const {
    if (s.phase == room::Phase::kNone) {
      if (phase_ != room::Phase::kNone && !s.status.empty()) Tell(T("Se cerró la sala"), s.status);
      return;
    }
    const std::string title = s.code.empty() ? std::string("MK9 by Lauta") : Tf("Sala {}", s.code);
    for (size_t i = s.chat.size() < lines_ ? 0 : lines_; i < s.chat.size(); ++i) {
      const room::Line& line = s.chat[i];
      Tell(title, line.system || line.name.empty() ? line.text : line.name + ": " + line.text);
    }
    if (s.phase == room::Phase::kStarting && phase_ != room::Phase::kStarting) {
      Tell(T("¡Empieza la pelea!"), T("Tocá para volver al juego."));
    } else if (s.other_ready && !ready_ && !s.other.empty()) {
      Tell(title, Tf("{} está listo", s.other));
    }
  }
  void Take(const room::State& s) {
    version_ = s.version;
    phase_ = s.phase;
    lines_ = s.chat.size();
    ready_ = s.other_ready;
  }

  uint64_t version_ = 0;
  room::Phase phase_ = room::Phase::kNone;
  size_t lines_ = 0;
  bool ready_ = false;
};

// The window's thread stops while the game is out of the screen, and the room with it: its rival got no answer. Here it
// goes on.
void Keep(std::shared_ptr<Keeper> self, Words shown) {
  const auto start = Clock::now();
  auto look = start + std::chrono::seconds(1);
  RoomNews news(room::Snapshot());
  bool going = true;
  for (;;) {
    {
      std::unique_lock lock(g.mutex);
      if (g.changed.wait_for(lock, std::chrono::milliseconds(100), [&] { return self->over; })) break;
    }
    if (room::Snapshot().phase != room::Phase::kNone) {
      room::Pump();
      profiles::Pump();
      news.Look();
    }
    const auto now = Clock::now();
    if (now < look) continue;
    look = now + std::chrono::seconds(1);
    if (!going) continue;
    if (now - start > std::chrono::minutes(kRoomMinutes) && !SessionRuns() && LongestMinutes() == kRoomMinutes) {
      REXLOG_INFO("[background] {} minutes out of the screen: the room is closed", kRoomMinutes);
      room::Leave();
      news = RoomNews(room::Snapshot());
      Tell(T("Se cerró la sala"), Tf("Pasaron {} minutos con el juego en segundo plano.", kRoomMinutes));
    }
    const Words words = GoesOn();
    if (words.title.empty()) {
      REXLOG_INFO("[background] nothing goes on any more");
      going = false;
      platform::StopRunning();
    } else if (words != shown) {
      shown = words;
      ShowGoesOn(words);
    }
  }
  std::lock_guard lock(g.mutex);
  self->finished = true;
  g.changed.notify_all();
}
#endif

void Left() {
  {
    std::lock_guard lock(g.mutex);
    if (g.away) return;
    g.away = true;
  }
  const bool session = SessionRuns();
  g_times.fetch_add(1, std::memory_order_relaxed);
  g_away.store(true, std::memory_order_release);
  SDLAudioDriver::SetBackground(session ? SDLAudioDriver::Background::kNowhere : SDLAudioDriver::Background::kHold);
  std::string on;
#if defined(__ANDROID__)
  if (const Words words = GoesOn(); !words.title.empty()) {
    on = words.title;
    if (ShowGoesOn(words)) {
      auto keeper = std::make_shared<Keeper>();
      {
        std::lock_guard lock(g.mutex);
        g.keeper = keeper;
      }
      std::thread(Keep, keeper, words).detach();
    }
  }
#endif
  REXLOG_INFO("[background] the game is out of the screen: {}{}",
              session ? "its fight goes on, without its sound" : "it waits",
              on.empty() ? std::string() : " (goes on: " + on + ")");
  rex::FlushLogging();  // Android may end the process there
}

void Back(bool closing = false) {
  std::shared_ptr<Keeper> keeper;
  {
    std::lock_guard lock(g.mutex);
    if (!g.away) return;
    g.away = false;
    keeper = std::exchange(g.keeper, nullptr);
    if (keeper) keeper->over = true;
  }
  g_mk9_times_away.fetch_add(1, std::memory_order_relaxed);
  g_away.store(false, std::memory_order_release);
  g.changed.notify_all();
  SDLAudioDriver::SetBackground(SDLAudioDriver::Background::kNo);
  if (keeper) {
    // its last round first: the room is this thread's again. (One that starts the fight never ends: session::Launch
    // waits there for the game to be back, and Android starts it again.)
    std::unique_lock lock(g.mutex);
    g.changed.wait_for(lock, std::chrono::milliseconds(300), [&] { return keeper->finished; });
  }
#if defined(__ANDROID__)
  platform::StopRunning();
#endif
  REXLOG_INFO("[background] {}", closing ? "Android closes the game" : "the game is back in the screen");
}

bool SDLCALL WatchEvents(void*, SDL_Event* event) {
  // (SDL queues none of these: only a watch gets them, on the window's thread, which stops right after the first)
  switch (event->type) {
    case SDL_EVENT_WILL_ENTER_BACKGROUND: Left(); break;
    case SDL_EVENT_DID_ENTER_FOREGROUND: Back(); break;
    case SDL_EVENT_TERMINATING: Back(true); break;  // nobody waits any more
    default: break;
  }
  return true;
}

// --- the game's own pause menu ----------------------------------------------------------------------------------------
constexpr uint32_t kGame = 0x833848D4;          // the game's object: +92 the player's controller, +96 the one that paused
constexpr uint32_t kFirstController = 0x83426F70;
constexpr uint32_t kSince = 0x833936C8, kSinceLeast = 0x82001058;  // floats: START waits for it too
constexpr uint32_t kOpenPause = 0x829B0F48;     // opens the pause menu when the fight can be paused; 1: it did
constexpr uint32_t kStopRumble = 0x829DA5E8;    // the four controllers'

// (the game's object is part of its image: there from the first frame on)
uint32_t Load(const uint8_t* base, uint32_t address) {
  const uint8_t* p = base + address;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
float LoadFloat(const uint8_t* base, uint32_t address) {
  const uint32_t word = Load(base, address);
  float value;
  std::memcpy(&value, &word, 4);
  return value;
}

// As the game does when a controller goes off (sub_829D7748), before the frame's logic.
bool OpenPauseMenu(guest_call::Caller& call, uint8_t* base) {
  const int state = fight_state::State(base);  // (-1: no game object yet)
  if (state != fight_state::kStatePlay && state != fight_state::kStateFinish) return false;
  if (LoadFloat(base, kSince) < LoadFloat(base, kSinceLeast)) return false;
  const uint32_t game = Load(base, kGame), player = Load(base, game + 92);
  const bool nobody = Load(base, game + 96) == 0;
  if (nobody) call.Store32(game + 96, player ? player : kFirstController);
  const bool open = call.Call(kOpenPause, {0}) != 0;
  if (!open && nobody) call.Store32(game + 96, 0);
  return open;
}

void Wait() {
  SDLAudioDriver::SetBackground(SDLAudioDriver::Background::kHold);  // (an online fight that ended out of the screen too)
  const auto from = Clock::now();
  // The game's other threads too: waiting, they look for work every 1 or 2 ms (4,000 wake-ups a second in all). Parked
  // as for an online fight's rollback (guest_park.h), once each has ended what it was doing.
  bool parked = false;
  {
    std::unique_lock lock(g.mutex);
    if (!g.away) {
      SDLAudioDriver::SetBackground(SDLAudioDriver::Background::kNo);
      return;
    }
    g_holding.store(true, std::memory_order_relaxed);
    while (g.away) {
      if (parked) {
        g.changed.wait(lock);
        continue;
      }
      lock.unlock();
      parked = rex::system::park::Begin(std::chrono::milliseconds(100), nullptr, true);
      if (parked) rex::thread::HoldTimers(true);
      lock.lock();
      if (!parked && g.away) g.changed.wait_for(lock, std::chrono::seconds(1));
    }
    g_holding.store(false, std::memory_order_relaxed);
  }
  if (parked) {
    rex::thread::HoldTimers(false);
    rex::system::park::End();
  }
  REXLOG_INFO("[background] the game waited {:.1f} s{}", std::chrono::duration<double>(Clock::now() - from).count(),
              parked ? "" : " (its other threads never stopped)");
}

}  // namespace

void Install() {
  SDL_RemoveEventWatch(WatchEvents, nullptr);
  SDL_AddEventWatch(WatchEvents, nullptr);
}

bool Away() { return g_away.load(std::memory_order_acquire); }
bool Holding() { return g_holding.load(std::memory_order_relaxed); }

void OnFrame(PPCContext& ctx, uint8_t* base) {
  if (static bool first = true; first) {
    first = false;
    std::string words = REXCVAR_GET(mk9_test_away);
    std::replace(words.begin(), words.end(), ',', ' ');
    std::istringstream test(words);
    if (double after = 0, lasts = 0; test >> after >> lasts) {
      std::thread([after, lasts] {
        std::this_thread::sleep_for(std::chrono::duration<double>(after));
        Left();
        std::this_thread::sleep_for(std::chrono::duration<double>(lasts));
        Back();
      }).detach();
    }
  }
  if (!Away()) return;
  // the time it is out of the screen for, and the frames left until the game stops: with its pause menu open, enough
  // for it to be drawn whole
  static uint32_t time = 0;
  static int frames = 0;
  if (SessionRuns()) return;
  if (const uint32_t now = g_times.load(std::memory_order_relaxed); now != time) {
    time = now;
    guest_call::Caller call(ctx, base);
    const bool paused = OpenPauseMenu(call, base);
    call.Call(kStopRumble, {});  // a controller left shaking would shake until the player is back
    frames = paused ? 30 : 0;
    REXLOG_INFO("[background] state {}: {}", fight_state::State(base),
                paused ? "the game's pause menu opened" : "nothing to pause");
  }
  if (frames-- > 0) return;
  Wait();
}

Work::Work(std::string title, std::function<std::string()> text) {
  std::lock_guard lock(g.mutex);
  g.works.push_back({this, std::move(title), std::move(text)});
}

Work::~Work() {
  std::lock_guard lock(g.mutex);
  g.works.remove_if([this](const WorkItem& w) { return w.owner == this; });
}

void Tell(const std::string& title, const std::string& text) {
#if defined(__ANDROID__)
  if (Away()) platform::Notify(T("Avisos del juego"), title, text);
#else
  (void)title, (void)text;
#endif
}

void EnteredRoom() {
#if defined(__ANDROID__)
  platform::AskToNotify();
#endif
}

#if defined(__ANDROID__)
void StartsAgain(const std::string& room) {
  for (bool told = false;;) {
    std::this_thread::sleep_for(std::chrono::seconds(1));
    if (told || !platform::RestartWaits()) continue;
    told = true;
    // (when the window's thread is the one here, SDL's events do not come any more)
    {
      std::lock_guard lock(g.mutex);
      if (g.away) continue;  // it had left before: Keep's notifications say it
      g.away = true;
    }
    g_times.fetch_add(1, std::memory_order_relaxed);
    g_away.store(true, std::memory_order_release);
    SDLAudioDriver::SetBackground(SDLAudioDriver::Background::kHold);
    REXLOG_INFO("[background] the game was left as it was about to start again: it does when the player is back");
    rex::FlushLogging();
    if (room.empty()) continue;
    const char* const back = T("Tocá para volver al juego.");
    ShowGoesOn({Tf("La sala {} sigue abierta", room), back});
    if (REXCVAR_GET(mk9_online_notify)) Tell(T("¡Empieza la pelea!"), back);
  }
}
#endif

}  // namespace mk9::background

#else  // the Switch: its system stops the game by itself

namespace mk9::background {
void Install() {}
void OnFrame(PPCContext&, uint8_t*) {}
bool Away() { return false; }
bool Holding() { return false; }
Work::Work(std::string, std::function<std::string()>) {}
Work::~Work() = default;
void Tell(const std::string&, const std::string&) {}
void EnteredRoom() {}
}  // namespace mk9::background

#endif
