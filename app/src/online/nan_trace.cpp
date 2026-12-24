// MK9 online: where the game's thread makes a NaN (nan_trace.h).

#include "online/nan_trace.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#include <cstdint>
#include <cstdio>
#include <map>
#include <string>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>

#include "online/fight_state.h"
#include "online/host_stack.h"
#include "online/netplay.h"

REXCVAR_DEFINE_BOOL(mk9_nan_trace, false, "MK9 Online",
                    "Diagnostic: log every place where the game's thread makes a NaN out of numbers (nan_trace.h; "
                    "slower; Windows only)");

namespace mk9::nan_trace {

#if defined(_WIN32)
namespace {

constexpr uint32_t kInvalidMask = 0x80;  // MXCSR: the invalid operation's exception masked
constexpr uint32_t kFlags = 0x3F;        // and the sticky flags
constexpr int kPlaces = 1024;
constexpr int kPerFrame = 4000;          // more in a frame: the rest of it runs untrapped

struct Place {
  uintptr_t pc = 0;
  uint64_t caller = 0;
  uint64_t count = 0;
  uint64_t kept = 0;  // times the NaN was in the number the instruction is for, not in a lane nobody reads (Kept)
};

// Only the game's thread touches these.
Place g_places[kPlaces];
int g_place_count = 0;
uint64_t g_frames = 0, g_total = 0, g_said = 0;
int g_in_frame = 0;
Place* g_stepping = nullptr;  // the place whose instruction runs by itself now
thread_local bool t_traps = false;
thread_local bool t_step = false;

// The operation of an SSE instruction, for the log.
const char* Name(const uint8_t* p) {
  for (int i = 0; i < 4 && (*p == 0xF2 || *p == 0xF3 || *p == 0x66 || (*p & 0xF0) == 0x40); ++i) ++p;
  if (*p == 0xC4 || *p == 0xC5) return "vex";  // the C runtime's fma
  if (p[0] != 0x0F) return "?";
  switch (p[1]) {
    case 0x51: return "sqrt";
    case 0x58: return "add";
    case 0x59: return "mul";
    case 0x5A: return "convert";
    case 0x5C: return "sub";
    case 0x5D: return "min";
    case 0x5E: return "div";
    case 0x5F: return "max";
    case 0x2C: case 0x2D: case 0x5B: case 0xE6: return "to integer";
    case 0x2E: case 0x2F: case 0xC2: return "compare";
    case 0x3A: return p[2] == 0x40 ? "dot product" : "round";
    default: return "?";
  }
}

// Did the instruction at p leave a NaN in a lane that counts? The compiler pairs two scalar operations in one of four
// lanes and leaves the other two at 0: 0/0 there on every call, read by nobody.
bool Kept(const uint8_t* p, const CONTEXT& c) {
  bool doubles = false, scalar = false;
  int rex = 0;
  for (int i = 0; i < 4 && (*p == 0xF2 || *p == 0xF3 || *p == 0x66 || (*p & 0xF0) == 0x40); ++i, ++p) {
    if (*p == 0xF2) doubles = scalar = true;
    else if (*p == 0xF3) scalar = true;
    else if (*p == 0x66) doubles = true;
    else rex = *p;
  }
  if (p[0] != 0x0F) return true;  // not one of these: say so
  const uint8_t op = p[1];
  if (op == 0x2C || op == 0x2D || op == 0x2E || op == 0x2F || op == 0xC2 || op == 0x5B || op == 0xE6) return false;  // no NaN comes out
  if (op == 0x5A) doubles = !doubles;  // the result's size
  const uint8_t modrm = op == 0x3A || op == 0x38 ? p[3] : p[2];
  const int reg = ((modrm >> 3) & 7) | ((rex & 4) << 1);
  const M128A& x = (&c.Xmm0)[reg];
  if (doubles) {
    const auto nan = [](uint64_t v) { return (v & 0x7FFFFFFFFFFFFFFFull) > 0x7FF0000000000000ull; };
    return nan(x.Low) || (!scalar && nan(uint64_t(x.High)));
  }
  const auto nan = [](uint32_t v) { return (v & 0x7FFFFFFFu) > 0x7F800000u; };
  if (nan(uint32_t(x.Low)) || (!scalar && nan(uint32_t(x.Low >> 32)))) return true;
  return !scalar && op != 0x5E && (nan(uint32_t(uint64_t(x.High))) || nan(uint32_t(uint64_t(x.High) >> 32)));
}

LONG CALLBACK OnTrap(EXCEPTION_POINTERS* info) {
  CONTEXT& c = *info->ContextRecord;
  const DWORD code = info->ExceptionRecord->ExceptionCode;
  if (code == EXCEPTION_SINGLE_STEP && t_step) {
    t_step = false;
    if (g_stepping && Kept(reinterpret_cast<const uint8_t*>(g_stepping->pc), c)) ++g_stepping->kept;
    c.EFlags &= ~0x100u;
    const bool more = ++g_in_frame < kPerFrame;
    c.MxCsr &= ~kFlags;
    if (more) c.MxCsr &= ~kInvalidMask;
    c.FltSave.MxCsr = c.MxCsr;
    return EXCEPTION_CONTINUE_EXECUTION;
  }
  if (!t_traps || (code != EXCEPTION_FLT_INVALID_OPERATION && code != DWORD(STATUS_FLOAT_MULTIPLE_FAULTS) &&
                   code != DWORD(STATUS_FLOAT_MULTIPLE_TRAPS)))
    return EXCEPTION_CONTINUE_SEARCH;
  const uintptr_t pc = uintptr_t(c.Rip);
  // the C runtime's fma is one place for the whole game: its caller tells them apart
  static const auto module = uintptr_t(GetModuleHandleW(nullptr));
  uint64_t stack[24];
  const int depth = host_stack::Capture(stack, 24, 0);
  uint64_t caller = 0;
  const uint64_t offset = uint64_t(pc - module);
  if (offset > 0x40000000u) {
    bool passed = false;
    for (int i = 0; i < depth && !caller; ++i) {
      if (stack[i] == ~0ull) passed = true;           // the runtime's own frames
      else if (passed) caller = stack[i];
    }
  }
  ++g_total;
  Place* place = nullptr;
  for (int i = 0; i < g_place_count && !place; ++i) {
    if (g_places[i].pc == pc && g_places[i].caller == caller) place = &g_places[i];
  }
  if (!place && g_place_count < kPlaces) {
    place = &g_places[g_place_count++];
    place->pc = pc;
    place->caller = caller;
    std::string text;
    char buf[24];
    for (int i = 0; i < depth; ++i) {
      std::snprintf(buf, sizeof(buf), " %llx", static_cast<unsigned long long>(stack[i]));
      text += buf;
    }
    REXLOG_WARN("[nan_trace] place {} at {:x} ({}), frame {} of the trace; stack{}", g_place_count, offset,
                Name(reinterpret_cast<const uint8_t*>(pc)), g_frames, text);
  }
  if (place) ++place->count;
  g_stepping = place;
  c.MxCsr |= kInvalidMask;
  c.FltSave.MxCsr = c.MxCsr;
  c.EFlags |= 0x100u;  // back to trapping after this one instruction
  t_step = true;
  return EXCEPTION_CONTINUE_EXECUTION;
}

}  // namespace
#endif

void OnCompared(uint32_t player, uint32_t kind, uint32_t offset, const uint8_t* bytes, uint32_t size) {
  static const bool on = REXCVAR_GET(mk9_nan_trace);
  if (!on) return;
  static std::map<uint64_t, uint64_t> seen;  // the game thread's only
  for (uint32_t i = 0; i + 4 <= size; i += 4) {
    const uint32_t word = uint32_t(bytes[i]) << 24 | uint32_t(bytes[i + 1]) << 16 | uint32_t(bytes[i + 2]) << 8 | bytes[i + 3];
    // (a small negative integer looks like one)
    if ((word & 0x7FFFFFFFu) <= 0x7F800000u || word >= 0xFFFF0000u) continue;
    if (seen[uint64_t(player) << 40 | uint64_t(kind) << 32 | (offset + i)]++ == 0) {
      REXLOG_WARN("[nan_trace] what both machines compare holds a NaN: player {} kind {} +0x{:X} = {:08X}", player + 1, kind,
                  offset + i, word);
    }
  }
}

void OnFrame([[maybe_unused]] PPCContext& ctx, [[maybe_unused]] uint8_t* base) {
  static const bool on = REXCVAR_GET(mk9_nan_trace);
  if (!on) return;
  // outside a session nobody hashes the fighters: here, for OnCompared
  static uint64_t frame = 0;
  if (!netplay::Active()) fight_state::HashFighters(base, 0, ++frame);
#if defined(_WIN32)
  if (!t_traps) {
    t_traps = true;
    AddVectoredExceptionHandler(1, OnTrap);
    REXLOG_INFO("[nan_trace] on, thread {}", GetCurrentThreadId());
  }
  ++g_frames;
  g_in_frame = 0;
  if (g_frames % 1800 == 0 && g_total != g_said) {
    g_said = g_total;
    static const auto module = uintptr_t(GetModuleHandleW(nullptr));
    std::string text;
    for (int i = 0; i < g_place_count; ++i) {
      const Place& p = g_places[i];
      text += fmt::format(" {:x}{} x{}{}", uint64_t(p.pc - module), p.caller ? fmt::format("<{:x}", p.caller) : "", p.count,
                          p.kept ? fmt::format(" ({} kept)", p.kept) : "");
    }
    REXLOG_INFO("[nan_trace] {} in {} frames, {} places:{}", g_total, g_frames, g_place_count, text);
  }
  ctx.fpscr.csr = _mm_getcsr() & ~(kInvalidMask | kFlags);
  _mm_setcsr(ctx.fpscr.csr);
#endif
}

}  // namespace mk9::nan_trace
