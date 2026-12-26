// mk9-lauta (2026-12-25): a phone's start, watched (mk9_start_guard.h).

#include "mk9_start_guard.h"

#if defined(__ANDROID__)

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iterator>
#include <mutex>
#include <string_view>
#include <thread>

#include <SDL3/SDL_system.h>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "mk9_crash_log.h"
#include "mk9_gpu_driver_android.h"
#include "mk9_platform.h"
#include "online/i18n.h"
#include "options_ui.h"

REXCVAR_DEFINE_STRING(mk9_graphics_config, "auto", "MK9/Renderer",
                      "Android, the way the renderer uses the phone's GPU: auto (the first one; after a start that closes "
                      "by itself, the next one that works) or its number in the log's list (\"[guard]\"). Takes effect "
                      "after a restart")
    .allowed({"auto", "1", "2", "3", "4"})
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_STRING(mk9_test_guard, "", "MK9",
                      "Tests (Android): this start fails: \"device\" (making the device), "
                      "\"pictures\" (at the 30th frame), \"pipeline\" (making its 40th pipeline), \"stuck\" (no frame "
                      "comes), \"lost\" (the device, 20 s into the game), \"black\" (the picture), \"play\" (40 s into "
                      "the game), \"shadows\" (at the 30th frame, with F2's shadows at 4x); with \":1,2\", only with those "
                      "graphics settings");
REXCVAR_DEFINE_BOOL(mk9_reset_graphics, false, "MK9",
                    "Android, on the command line (\"MK9 logs\"): this start puts F2's graphics options back as the first "
                    "one chose them for this phone, and forgets what the starts before learned of its driver");

REXCVAR_DECLARE(std::string, mk9_net_room);
REXCVAR_DECLARE(std::string, mk9_net_role);
REXCVAR_DECLARE(std::string, mk9_preset_detected);  // mk9_hardware.cpp

namespace mk9::start_guard {
namespace {

enum Phase : uint32_t { kEnded = 0, kStarted = 1, kDevice = 2, kPictures = 3, kPlays = 4 };
enum Cause : uint32_t { kUnknown = 0, kLost = 1, kBlack = 2, kNoDevice = 3, kStuck = 4 };

constexpr uint32_t kMagic = 0x33475453;  // "STG3"
constexpr uint32_t kWays = 4, kSlots = 8, kPipelines = 64;
constexpr uint32_t kGoodSeconds = 180;  // played for this long, the settings are good on this phone
constexpr uint32_t kDrewSeconds = 30;   // and the player's graphics options at least open the game and its menus
constexpr uint32_t kOptions = 640;      // the length of their text

// The page. StartGuard.java reads and writes the first words, by their offsets.
struct Page {
  uint32_t magic;
  uint32_t phase;     // 4: how far the run got; kEnded once it ends because it was asked to
  uint32_t away;      // 8: Java's: the game is out of the screen, where Android may end it
  uint32_t was_away;  // 12: Java's: what 'away' was when this process began
  uint32_t launched;  // 16: Java's: times StartActivity opened the game since a run got to its log
  uint32_t cause;     // 20: what the run knew of its own end
  uint32_t failures;  // 24: runs in a row that closed by themselves
  uint32_t memory;    // 28: MemorySaving
  uint32_t way;       // 32: the settings in use (an index in the GPU's list below)
  uint32_t alive;     // 36: this run's seconds
  uint32_t frames;    // 40: its frames with the game's picture
  uint32_t seconds;   // 44: its time playing
  uint32_t crashed;   // 48: the thread of its fault
  uint32_t settled;   // 52: every way failed: no more changes
  uint32_t driver;    // 56: the phone's own
  uint32_t addresses, chosen, adreno;
  uint32_t pid;       // 72: this run's process, by which Android knows how it ended
  uint32_t boot_now;  // 76: Java's: how many times the phone has been started, as this process began
  uint32_t boot;      // 80: and as this run did
  uint32_t testing;   // 84: this run is the GPU's test
  struct {
    uint64_t pipeline;
    uint32_t thread, reserved;
  } making[kSlots];
  struct {
    uint32_t failed, good, gave_up, best_seconds, pipelines, reserved;
  } tried[kWays];
  struct {
    uint64_t hash;
    uint32_t died, way;
  } pipelines[kPipelines];
  char version[32];
  char gpu[96];
  // F2 > Gráficos, "key=value;" for each option: as they were for kDrewSeconds of a game, and for kGoodSeconds of one
  char drew[kOptions], proven[kOptions];
};
static_assert(offsetof(Page, crashed) == 48 && offsetof(Page, pid) == 72 && offsetof(Page, testing) == 84 &&
              sizeof(Page) <= 4096);

// The ways to use a GPU. Turnip: Mesa's driver for the Adrenos, which the APK brings (mk9_gpu_driver_android.h).
// Careful: a set of textures for each draw instead of one table, the passes as on a PC, no cache of the driver's
// pipelines, one made at a time. By address: the vertices read through a buffer's address, as on a PC, instead of from
// the buffer itself.
struct Settings {
  const char* name;  // i18n
  bool turnip = false, careful = false, by_address = false;
};
constexpr Settings kAdreno[kWays] = {
    {"El driver del celular"},
    {"Turnip (Mesa)", true},
    {"El driver del celular, modo cuidadoso", false, true},
    {"Turnip (Mesa), modo cuidadoso", true, true},
};
constexpr Settings kOthers[kWays] = {
    {"Normal"},
    {"Modo cuidadoso", false, true},
    {"Modo cuidadoso, segunda forma", false, true, true},
    {nullptr},
};

std::mutex g_mutex;
Page g_own{};  // when the file cannot be mapped: this run alone
Page* g_page = &g_own;
std::string g_notice;
bool g_first = false;  // nothing is known yet of this version on this phone
std::atomic<bool> g_ended{false}, g_again{false};
std::atomic<uint32_t> g_presents{0}, g_pipelines_made{0};

const Settings& At(uint32_t way) { return (g_page->adreno ? kAdreno : kOthers)[std::min(way, kWays - 1)]; }

bool Has(uint32_t way) {
  const Settings& s = At(way);
  return s.name && (!s.turnip || gpu_driver::HasTurnip()) && (!s.by_address || g_page->addresses);
}

std::string Describe(uint32_t way) { return fmt::format("{} ({})", way + 1, At(way).name ? At(way).name : "?"); }

bool Session() { return !REXCVAR_GET(mk9_net_room).empty() || !REXCVAR_GET(mk9_net_role).empty(); }

// The settings to go on with after these failed: the next ones that never did; with none left, those that lasted
// longest, for good (until a new version of the game, or of the phone's driver).
void Next(const char* why) {
  Page& p = *g_page;
  const uint32_t from = p.way;
  if (p.settled) {
    REXLOG_WARN("[guard] {}: every way to use this GPU has failed: it stays on {}", why, Describe(from));
    return;
  }
  uint32_t to = kWays;
  for (uint32_t step = 1; step < kWays && to == kWays; ++step) {
    const uint32_t way = (from + step) % kWays;
    if (Has(way) && !p.tried[way].failed) to = way;
  }
  if (to == kWays) {
    p.settled = 1;
    to = from;
    for (uint32_t way = 0; way < kWays; ++way) {
      if (Has(way) && (p.tried[way].good > p.tried[to].good ||
                       (p.tried[way].good == p.tried[to].good && p.tried[way].best_seconds > p.tried[to].best_seconds)))
        to = way;
    }
  }
  p.way = to;
  REXLOG_WARN("[guard] {}: the renderer goes on with {}{}", why, Describe(to), p.settled ? ", the one that lasted longest" : "");
  if (to != from) {
    g_notice = fmt::format(fmt::runtime(i18n::T("El driver gráfico del celular falló y el juego se cerró solo. Ahora usa "
                                                "otra forma de dibujar: {}. Si anda bien, queda así; si no, prueba la "
                                                "que sigue.")),
                           i18n::T(At(to).name));
  }
}

// F2's graphics options as the game has them now. (One that waits for the next start still has its value of now.)
std::string Options() {
  std::string text;
  for (const auto& [key, name] : options_ui::GraphicsKeys()) text += key + "=" + rex::cvar::GetFlagByName(key) + ";";
  return text;
}

void Keep(char (&to)[kOptions], const std::string& text) {
  if (text.size() >= kOptions || text == std::string_view(to, strnlen(to, kOptions))) return;
  std::memset(to, 0, kOptions);
  text.copy(to, kOptions - 1);
}

// The options that differ from these ("key=value;...") put back to them, here and in mk9.toml. false: none did. Not the
// memory's: mk9_hardware.cpp puts it on by itself for a phone that has little, and does so later in this start.
bool PutBack(std::string_view good, const char* why) {
  const auto known = options_ui::GraphicsKeys();
  std::vector<std::pair<std::string, std::string>> back;
  std::string names, log;
  while (!good.empty()) {
    const std::string_view one = good.substr(0, good.find(';'));
    good.remove_prefix(std::min(good.size(), one.size() + 1));
    const size_t equals = one.find('=');
    if (equals == std::string_view::npos) continue;
    const std::string key(one.substr(0, equals)), value(one.substr(equals + 1)), now = rex::cvar::GetFlagByName(key);
    if (key == "banjo_renut_memory_policy") continue;
    const auto option = std::find_if(known.begin(), known.end(), [&](const auto& k) { return k.first == key; });
    if (option == known.end() || now == value || !rex::cvar::SetFlagByName(key, value)) continue;
    back.emplace_back(key, value);
    log += (log.empty() ? "" : ", ") + key + " " + now + " -> " + value;
    names += (names.empty() ? "" : ", ") + std::string(i18n::T(option->second.c_str()));
  }
  if (back.empty()) return false;
  const bool saved = options_ui::SaveToConfig(back);
  REXLOG_WARN("[guard] {}: the graphics options go back: {}{}", why, log, saved ? "" : " (not saved)");
  g_notice = fmt::format(
      fmt::runtime(i18n::T("El juego se cerró solo después de un cambio en los gráficos, que se deshizo: {}.")), names);
  return true;
}

// As the first start chose them for this phone ("": it has not yet).
std::string FirstOptions() {
  const std::string preset = REXCVAR_GET(mk9_preset_detected);
  return preset.empty() ? preset : options_ui::GraphicsOf(preset);
}

// After a start that failed: whether the player's options were not those this phone is known to draw with. They go back,
// and the driver is not to blame yet. With none known (this version has not drawn here), the first start's.
bool OptionsBack() {
  Page& p = *g_page;
  const std::string drew(p.drew, strnlen(p.drew, kOptions)), proven(p.proven, strnlen(p.proven, kOptions));
  if (drew.empty() && proven.empty()) return PutBack(FirstOptions(), "nothing has been drawn with them");
  if (PutBack(drew, "they had not drawn for half a minute")) return true;
  if (!PutBack(proven, "they had drawn, for less than three minutes")) return false;
  Keep(p.drew, proven);  // (or the next failure would go back to the ones that have just failed)
  return true;
}

// The driver died making a pipeline, with those settings. known: the fault was the thread's that made it.
void Suspect(uint64_t hash, uint32_t way, bool known) {
  for (auto& e : g_page->pipelines) {
    if (e.hash && (e.hash != hash || e.way != way)) continue;
    e.hash = hash;
    e.way = way;
    e.died += known ? 2 : 1;
    REXLOG_WARN("[guard] it was making the pipeline {:016x}{}", hash,
                e.died >= 2 ? ": left out from now on" : ", perhaps not the cause: made again");
    return;
  }
}

// What the last run left. kind: how Android says it ended ("ok", "crash", "freeze", "memory"; empty: it does not say),
// or "off": the phone was turned off, or started again, with the game open.
void Learn(const Page& last, std::string kind) {
  Page& p = *g_page;
  auto& tried = p.tried[last.way % kWays];
  tried.best_seconds = std::max(tried.best_seconds, last.seconds);
  const bool own = last.cause != kUnknown;  // it asked for this start itself
  const bool blind = last.phase >= kDevice && last.phase < kPlays;
  // (a run that dies in front goes out of the screen before it is gone: Android's word counts first, and its fault's)
  const bool away = last.was_away && !last.crashed && (kind.empty() || kind == "ok");
  if (last.phase == kEnded ? last.launched < 2 : (away && !own)) {
    p.failures = 0;
    // a game that showed nothing, closed by its player: twice, and it is a failure too
    if (last.phase != kEnded && blind && last.alive >= 25 && ++tried.gave_up >= 2) {
      ++tried.failed;
      Next("closed twice before a picture came");
    }
    return;
  }
  if (!own && kind == "ok") {
    p.failures = 0;
    return;
  }
  if (!own && kind == "off") {
    // nobody's fault, once; before a picture came and twice, a driver that hangs the phone
    REXLOG_INFO("[guard] the phone was turned off with the game open, {} s after it began", last.alive);
    p.failures = 0;
    if (blind && ++tried.gave_up >= 2) {
      ++tried.failed;
      Next("the phone stopped twice before a picture came");
    }
    return;
  }
  if (!own && kind.empty() && !last.crashed && last.phase != kEnded) {
    // Android 10 does not say; no fault of the game's: something else ended it, on a small phone its memory
    struct sysinfo memory {};
    if (sysinfo(&memory) == 0 && uint64_t(memory.totalram) * memory.mem_unit < (uint64_t(13) << 29)) kind = "memory";
  }
  ++p.failures;
  static const char* const kPhases[] = {"before its log", "before the renderer", "making the renderer's device",
                                        "before 120 frames", "playing"};
  static const char* const kCauses[] = {"", ", the device lost", ", the picture black", ", no driver could draw",
                                        ", no frame came"};
  REXLOG_WARN("[guard] the last run closed by itself {} ({}{}), after {} s, {} frames, {} s played, with {}: {} in a row",
              kPhases[std::min<uint32_t>(last.phase, kPlays)], kind.empty() ? "Android does not say why" : kind,
              kCauses[std::min<uint32_t>(last.cause, kStuck)], last.alive, last.frames, last.seconds, Describe(last.way),
              p.failures);
  if (!own && kind == "memory") {
    p.memory = std::min(p.memory + 1, 2u);
    REXLOG_WARN("[guard] the phone ran out of memory: the game saves more of it from now on (level {})", p.memory);
    g_notice = i18n::T("Al celular le faltó memoria y Android cerró el juego: desde ahora usa menos. También ayuda cerrar "
                       "las otras aplicaciones antes de jugar.");
    return;
  }
  if (last.phase < kDevice && !own) return;  // it never got to the graphics
  if (last.cause != kNoDevice && OptionsBack()) return;
  bool pipeline = false;
  for (const auto& m : last.making) {
    if (!m.pipeline || own) continue;
    const bool known = last.crashed && last.crashed == m.thread;
    pipeline |= known;
    Suspect(m.pipeline, last.way, known);
  }
  // one pipeline the driver cannot make is only left out; a driver that dies on many is not to be used so
  if (pipeline && ++tried.pipelines <= 4) return;
  ++tried.failed;
  if (tried.good && tried.failed < 3) return;  // these played well before: once is not the driver's fault
  Next(own ? "the renderer failed" : "it closed by itself");
}


void OpenPage() {
  const char* folder = SDL_GetAndroidInternalStoragePath();
  if (!folder) return;
  const std::string path = std::string(folder) + "/start_guard";
  const int file = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (file < 0) return;
  struct stat status {};
  if ((fstat(file, &status) == 0 && status.st_size >= 4096) || ftruncate(file, 4096) == 0) {
    void* memory = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
    if (memory != MAP_FAILED) g_page = static_cast<Page*>(memory);
  }
  close(file);
}

bool Tests(std::string_view what) {
  static const std::string test = REXCVAR_GET(mk9_test_guard);
  if (test.empty()) return false;
  const size_t colon = test.find(':');
  if (std::string_view(test).substr(0, colon) != what) return false;
  return colon == std::string::npos ||
         ("," + test.substr(colon + 1) + ",").find("," + std::to_string(g_page->way + 1) + ",") != std::string::npos;
}

[[noreturn]] void Die(const char* what) {
  REXLOG_WARN("[guard] mk9_test_guard: this start dies here ({})", what);
  rex::FlushLogging();
  std::abort();
}

// The game starts again as it was started, with this left for the next start to read. An online fight's process starts
// the game itself: its rival is gone by then.
void Again(Cause cause) {
  if (g_again.exchange(true)) return;
  g_page->cause = cause;
  std::vector<std::string> args;
  if (!Session()) args = platform::OwnArguments();
  REXLOG_WARN("[guard] the game starts again by itself");
  rex::FlushLogging();
  if (!platform::StartAgain(args)) REXLOG_ERROR("[guard] it could not");
}

// The seconds of processor this process has used, and the bytes it has read.
double UsedCpu() {
  timespec t{};
  clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
  return double(t.tv_sec) + double(t.tv_nsec) * 1e-9;
}

uint64_t BytesRead() {
  unsigned long long bytes = 0;
  if (std::FILE* f = std::fopen("/proc/self/io", "re")) {
    if (std::fscanf(f, "rchar: %llu", &bytes) != 1) bytes = 0;
    std::fclose(f);
  }
  return bytes;
}

std::atomic<bool> g_working{false};

// Once a second for the process's life.
void Watch() {
  constexpr uint32_t kStill = 60, kWorked = 180;  // the seconds without a frame it may be, at rest or at work
  uint32_t seen = 0, seen_made = 0, still = 0, worked = 0;
  double cpu = UsedCpu();
  uint64_t read = BytesRead();
  std::string options;
  uint32_t options_since = 0;  // in seconds played
  for (;;) {
    std::this_thread::sleep_for(std::chrono::seconds(1));
    Page& p = *g_page;
    ++p.alive;
    if (p.phase == kPlays && !p.testing) {
      if (std::string now = Options(); now != options) {
        options = std::move(now);
        options_since = p.seconds;
      }
      if (p.seconds >= options_since + kDrewSeconds) Keep(p.drew, options);
      if (p.seconds >= options_since + kGoodSeconds) Keep(p.proven, options);
    }
    const double cpu_now = UsedCpu();
    const uint64_t read_now = BytesRead();
    const bool working = cpu_now - cpu > 0.7 || read_now - read > (256u << 10);
    g_working.store(working, std::memory_order_relaxed);
    cpu = cpu_now;
    read = read_now;
    // a driver that never answers: no frame of any kind, nor another pipeline begun, with the game in front
    const uint32_t presents = g_presents.load(std::memory_order_relaxed), made = PipelinesMade();
    const bool nothing = presents == seen && made == seen_made;
    seen = presents;
    seen_made = made;
    if (!(p.phase == kDevice || p.phase == kPictures) || p.away || !nothing) {
      still = worked = 0;
      continue;
    }
    ++(working ? worked : still);
    if (still == 20 && !working) {
      std::string path;
      const bool written = crash_log::WriteHangDump(&path);
      REXLOG_WARN("[guard] no frame has come for {} s with {}: {}", still, Describe(p.way),
                  written ? "every thread's stack in " + path : std::string("(nothing written)"));
      rex::FlushLogging();
    }
    if (still >= kStill || worked >= kWorked) {
      REXLOG_ERROR("[guard] no frame has come for {} s with {} ({} s at work)", still + worked, Describe(p.way), worked);
      Again(kStuck);
    }
  }
}

}  // namespace

void Started() {
  std::lock_guard lock(g_mutex);
  OpenPage();
  Page& p = *g_page;
  const std::string version = fmt::format("{} android {}", MK9_LAUTA_VERSION, MK9_ANDROID_BUILD);
  const bool reset = REXCVAR_GET(mk9_reset_graphics);
  const bool known =
      p.magic == kMagic && version == std::string(p.version, strnlen(p.version, sizeof(p.version))) && !reset;
  if (!known) {
    // the first start of this version: what failed before may not now
    Page fresh{};
    fresh.magic = kMagic;
    fresh.boot_now = p.boot_now;
    if (p.magic == kMagic) {
      fresh.away = p.away;
      std::memcpy(fresh.drew, p.drew, sizeof(p.drew));  // (what the version before drew with is still what is known)
      std::memcpy(fresh.proven, p.proven, sizeof(p.proven));
    }
    version.copy(fresh.version, sizeof(fresh.version) - 1);
    fresh.adreno = gpu_driver::IsAdreno();
    p = fresh;
    g_first = true;
    REXLOG_INFO("[guard] the first start of {}{}", version, reset ? ", as asked for (mk9_reset_graphics)" : "");
  }
  if (reset) {
    PutBack(FirstOptions(), "mk9_reset_graphics");
    g_notice.clear();
    const std::vector<std::pair<std::string, std::string>> first = {{"mk9_graphics_config", "auto"},
                                                                    {"mk9_quality_learned", ""}};
    for (const auto& [key, value] : first) rex::cvar::SetFlagByName(key, value);
    options_ui::SaveToConfig(first);
  }
  // a way chosen by hand (F2) is where to start from: one that fails goes on to the next as the first one does
  static constexpr std::string_view kNames[] = {"auto", "1", "2", "3", "4"};
  const std::string asked = REXCVAR_GET(mk9_graphics_config);
  const uint32_t chosen = uint32_t(std::find(std::begin(kNames), std::end(kNames), asked) - std::begin(kNames)) %
                          uint32_t(std::size(kNames));
  if (chosen != p.chosen) {
    REXLOG_INFO("[guard] mk9_graphics_config is {} now", asked);
    p.chosen = chosen;
    std::memset(p.tried, 0, sizeof(p.tried));
    p.settled = 0;
    p.way = chosen && Has(chosen - 1) ? chosen - 1 : 0;
  } else if (known) {
    const Page last = p;
    const bool ask = (last.phase != kEnded || last.launched > 1) && last.cause == kUnknown;
    std::string kind = ask ? platform::LastExitKind() : std::string();
    if (ask && kind.empty() && last.phase != kEnded && last.boot != last.boot_now) kind = "off";
    Learn(last, kind);
  }
  if (!Has(p.way)) p.way = 0;
  if (p.chosen && p.way != p.chosen - 1) rex::cvar::SetFlagByName("mk9_graphics_config", "auto");  // (F2 shows it so)
  p.phase = kStarted;
  p.launched = p.was_away = p.cause = p.alive = p.frames = p.seconds = p.crashed = p.testing = 0;
  p.pid = uint32_t(getpid());
  p.boot = p.boot_now;
  std::memset(p.making, 0, sizeof(p.making));
  REXLOG_INFO("[guard] graphics settings {}{}{}", Describe(p.way), p.tried[p.way].good ? ", good on this phone" : "",
              p.memory ? fmt::format("; saving memory ({})", p.memory) : std::string());
  std::atexit(EndedWell);  // (what ends by exit() was asked to: the game's own way out, Android's with its activity)
  std::thread(Watch).detach();
}

void BeforeDevice() {
  std::lock_guard lock(g_mutex);
  const Settings& s = At(g_page->way);
  if (!g_page->testing) g_page->phase = kDevice;
  if (s.careful) {
    for (const char* name : {"renut_vulkan_descriptor_indexing", "renut_vulkan_tile_passes", "banjo_renut_pipeline_cache"})
      rex::cvar::SetFlagByName(name, "false");
    rex::cvar::SetFlagByName("renut_vulkan_scissor_passes", "false");
    rex::cvar::SetFlagByName("mk9_pipeline_workers", "1");
    rex::cvar::SetFlagByName("mk9_output_turned", "false");
    rex::cvar::SetFlagByName("mk9_output_lines", "0");
  }
  if (s.by_address) rex::cvar::SetFlagByName("renut_vulkan_fetch_buffer", "false");
  gpu_driver::Prefer(s.turnip);
  if (Tests("device")) Die("device");
}

void Found(const std::string& gpu, uint32_t driver) {
  const size_t at = gpu.find("Adreno (TM) ");
  const int model = at == std::string::npos ? 0 : std::atoi(gpu.c_str() + at + 12);
  gpu_driver::Found(model);
  std::lock_guard lock(g_mutex);
  Page& p = *g_page;
  const std::string known(p.gpu, strnlen(p.gpu, sizeof(p.gpu)));
  if (p.driver && (known != gpu || p.driver != driver)) {
    // the phone's system was updated, and its driver with it: nothing is known against this one
    REXLOG_INFO("[guard] the phone has another driver now ({:08X}, it was {:08X})", driver, p.driver);
    std::memset(p.tried, 0, sizeof(p.tried));
    std::memset(p.pipelines, 0, sizeof(p.pipelines));
    p.settled = 0;
    p.way = p.chosen && Has(p.chosen - 1) ? p.chosen - 1 : 0;
    g_first = true;
  }
  std::memset(p.gpu, 0, sizeof(p.gpu));
  gpu.copy(p.gpu, sizeof(p.gpu) - 1);
  p.driver = driver;
  if (!g_first || p.chosen) return;
  // Qualcomm's driver of the Adreno 710, 720, 722 and 725 died as another game's port with this renderer made its first
  // pictures, on every start, and Turnip plays it there: no need to die once to find out
  if (model >= 700 && model < 730 && Has(1)) {
    p.way = 1;
    REXLOG_INFO("[guard] an Adreno {}: it starts with {}", model, Describe(p.way));
  }
}

void DeviceReady(bool addresses) {
  std::lock_guard lock(g_mutex);
  g_page->addresses = addresses;
  if (!g_page->testing) g_page->phase = kPictures;
}

void Presented(bool game) {
  Page& p = *g_page;
  g_presents.fetch_add(1, std::memory_order_relaxed);
  if (!game || p.testing) return;
  if (p.frames >= 10 && Tests("stuck")) std::this_thread::sleep_for(std::chrono::hours(1));
  const uint32_t frames = ++p.frames;
  using Clock = std::chrono::steady_clock;
  static Clock::time_point last;
  static double played = 0.0;
  const auto now = Clock::now();
  const double step = std::chrono::duration<double>(now - last).count();
  last = now;
  if (step < 1.0) played += step;  // (not the time out of the screen)
  p.seconds = uint32_t(played);
  if (frames == 30 && Tests("pictures")) Die("pictures");
  if (frames == 30 && Tests("shadows") && rex::cvar::GetFlagByName("renut_shadow_resolution") == "4x") Die("shadows");
  if (frames == 120) p.phase = kPlays;
  static bool tested = false;
  if (!tested && played > 20.0 && Tests("lost")) {
    tested = true;
    DeviceLost();
  }
  if (played > 40.0 && Tests("play")) Die("play");
  static bool good = false;
  if (!good && played >= kGoodSeconds) {
    good = true;
    std::lock_guard lock(g_mutex);
    auto& tried = p.tried[p.way % kWays];
    ++tried.good;
    tried.failed = tried.gave_up = 0;
    p.failures = 0;
    REXLOG_INFO("[guard] {} minutes played with {}: good on this phone", kGoodSeconds / 60, Describe(p.way));
  }
}

bool Looks() {
  static const bool off = Session();  // (a fight against somebody is never started again)
  return !off && !g_page->testing && !g_page->tried[g_page->way % kWays].good;
}

void Looked(bool black, uint32_t draws) {
  static uint32_t seconds = 0;
  black |= Tests("black");
  // a black screen of the game's own (a fade, a load) draws next to nothing
  seconds = black && draws >= 30 ? seconds + 1 : 0;
  if (seconds == 45) {
    REXLOG_ERROR("[guard] the game draws ({} draws a frame) and its picture has been black for {} s with {}", draws, seconds,
                 Describe(g_page->way));
    Again(kBlack);
  }
}

void EndedWell() {
  if (g_ended.exchange(true) || g_again.load()) return;
  if (g_page == &g_own) OpenPage();  // (the installer closed: no run has begun)
  g_page->phase = kEnded;
  g_page->launched = 0;
  g_page->testing = 0;
}

void Testing() {
  std::lock_guard lock(g_mutex);
  g_page->phase = kEnded;
  g_page->launched = 0;
  g_page->testing = 1;
}

void Crashed() {
  uint32_t none = 0;
  __atomic_compare_exchange_n(&g_page->crashed, &none, uint32_t(gettid()), false, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
}

void DeviceLost() {
  if (g_page->testing) return;
  REXLOG_ERROR("[guard] the driver lost the device with {}, {} s into the game", Describe(g_page->way), g_page->seconds);
  Again(kLost);
}

bool TryOthers(const std::string& why) {
  REXLOG_ERROR("[guard] {} cannot draw: {}", Describe(g_page->way), why);
  if (g_page->settled || g_page->testing) return false;
  bool left = false;
  for (uint32_t way = 0; way < kWays; ++way) left |= way != g_page->way && Has(way) && !g_page->tried[way].failed;
  if (left) Again(kNoDevice);
  return left;
}

Making::Making(uint64_t pipeline) {
  Page& p = *g_page;
  for (const auto& e : p.pipelines) {
    if (!e.hash || p.testing) break;
    if (e.hash == pipeline && e.way == p.way && e.died >= 2) {
      allowed_ = false;
      REXLOG_WARN("[guard] the pipeline {:016x} is left out: this phone's driver died making it", pipeline);
      return;
    }
  }
  for (uint32_t i = 0; i < kSlots; ++i) {
    uint64_t none = 0;
    if (__atomic_compare_exchange_n(&p.making[i].pipeline, &none, pipeline, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
      p.making[i].thread = uint32_t(gettid());
      slot_ = int(i);
      break;
    }
  }
  if (g_pipelines_made.fetch_add(1, std::memory_order_relaxed) + 1 == 40 && Tests("pipeline")) Die("pipeline");
}

Making::~Making() {
  if (slot_ < 0) return;
  g_page->making[slot_].thread = 0;
  __atomic_store_n(&g_page->making[slot_].pipeline, uint64_t(0), __ATOMIC_RELAXED);
}

uint32_t PipelinesMade() { return g_pipelines_made.load(std::memory_order_relaxed); }

bool Working() { return g_working.load(std::memory_order_relaxed); }

int MemorySaving() { return int(g_page->memory); }

std::string Notice() {
  std::lock_guard lock(g_mutex);
  return g_notice;
}

std::vector<std::pair<std::string, std::string>> Ways() {
  std::vector<std::pair<std::string, std::string>> ways = {{"auto", "Automática"}};
  for (uint32_t way = 0; way < kWays; ++way) {
    if (Has(way)) ways.emplace_back(std::to_string(way + 1), At(way).name);
  }
  return ways;
}

std::string Way() { return At(g_page->way).name; }

}  // namespace mk9::start_guard

#endif
