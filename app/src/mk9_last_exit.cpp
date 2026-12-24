// mk9-lauta (2026-12-22): how the game ended the last time (mk9_last_exit.h).

#include "mk9_last_exit.h"

#if defined(__ANDROID__)

#include <algorithm>
#include <mutex>
#include <string_view>
#include <thread>

#include <rex/logging.h>

#include "mk9_platform.h"
#include "online/i18n.h"

namespace mk9::last_exit {
namespace {

std::mutex g_mutex;
std::string g_text;

}  // namespace

void Start() {
  std::thread([] {
    // a line for each, the newest first: its kind (ok, memory, freeze, crash), then what there is to log
    const std::string ends = platform::LastExits();
    bool newest = true;
    for (size_t at = 0; at < ends.size();) {
      const size_t end = std::min(ends.find('\n', at), ends.size());
      const std::string_view line = std::string_view(ends).substr(at, end - at);
      at = end + 1;
      const size_t colon = line.find(": ");
      if (colon == std::string_view::npos) continue;
      const std::string_view kind = line.substr(0, colon), what = line.substr(colon + 2);
      if (kind == "ok") REXLOG_INFO("[exit] {}", what);
      else REXLOG_WARN("[exit] the game closed by itself: {}", what);
      if (newest && kind != "ok") {
        std::lock_guard lock(g_mutex);
        g_text = kind == "memory"
                     ? i18n::T("La última vez al celular le faltó memoria y Android cerró el juego. Cerrá las otras "
                               "aplicaciones antes de jugar; un preset más bajo en Opciones también usa menos.")
                     : i18n::T("Fue la última vez que jugaste. Si mandás los logs al Discord con el modelo del celular, "
                               "se puede ver qué pasó.");
      }
      newest = false;
    }
  }).detach();
}

std::string Text() {
  std::lock_guard lock(g_mutex);
  return g_text;
}

}  // namespace mk9::last_exit

#else

namespace mk9::last_exit {
void Start() {}
std::string Text() { return {}; }
}  // namespace mk9::last_exit

#endif
