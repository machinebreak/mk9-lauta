// MK9 online: loads that end at the same frame on every machine (loading.h).

#include "online/loading.h"

#include <chrono>
#include <string>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>
#include <rex/hook.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include "mk9_script_input.h"
#include "online/netplay.h"
#include "online/snapshot.h"

REXCVAR_DEFINE_BOOL(mk9_flush_loads, false, "MK9 Online",
                    "Finish the game's pending package loads at the start of each frame, so they end at the same frame "
                    "on every machine (on by itself in an online session)");
REXCVAR_DEFINE_BOOL(mk9_log_loads, false, "MK9 Online",
                    "Log every package the game asks to load, with its frame (test)");

extern "C" REX_FUNC(__imp__sub_8272EC30);  // UObject::FlushAsyncLoading

namespace mk9::online {
uint64_t CurrentFrame();  // mk9_capture.cpp
}

namespace mk9::loading {
namespace {

constexpr uint32_t kAsyncPackagesNum = 0x834162A4 + 4;  // GObjAsyncPackages.Num

uint64_t g_flushes = 0, g_packages = 0;
double g_ms = 0, g_longest_ms = 0;
thread_local int g_flush_depth = 0;  // UObject::FlushAsyncLoading under way on this thread (InFlush)

uint32_t Load32(const uint8_t* base, uint32_t addr) {
  const uint8_t* p = base + addr;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

void Store32(uint8_t* base, uint32_t addr, uint32_t v) {
  uint8_t* p = base + addr;
  p[0] = uint8_t(v >> 24);
  p[1] = uint8_t(v >> 16);
  p[2] = uint8_t(v >> 8);
  p[3] = uint8_t(v);
}

bool Readable(uint32_t a, uint32_t n) {
  if (a < 0x40000000u || a > 0xFFFFFFFFu - n) return false;
  auto* memory = rex::system::kernel_memory();
  auto* heap = memory ? memory->LookupHeap(a) : nullptr;
  return heap && heap->QueryRangeAccess(a, a + n - 1) != rex::memory::PageAccess::kNoAccess;
}

bool InImage(uint32_t a) { return a >= 0x82000000u && a < 0x84000000u; }

// The engine's objects (UE3; mk9_select_preview.cpp): UObject +0 vtable, +4 index in GObjObjects, +8 the flags (a
// QWORD), +28 the linker, +32 the index in its export map, +36 outer, +40 name (FName: index, number), +48 class.
constexpr uint32_t kObjects = 0x83416274;  // UObject::GObjObjects (TArray<UObject*>)
constexpr uint32_t kNames = 0x834161DC;    // FName::Names (TArray<FNameEntry*>): the text at +16
constexpr uint32_t kNeedLoadHigh = 1u << 9;  // RF_NeedLoad (1 << 41): the flags' high word, bit 9
constexpr uint32_t kLinkerArchive = 392;    // ULinkerLoad's FArchive part

std::string NameText(const uint8_t* base, uint32_t index) {
  if (index >= Load32(base, kNames + 4)) return "?";
  const uint32_t entry = Load32(base, Load32(base, kNames) + 4 * index);
  if (!entry || !Readable(entry + 16, 64)) return "?";
  std::string s;
  for (uint32_t i = 0; i < 96; ++i) {
    const char c = char(base[entry + 16 + i]);
    if (!c) break;
    s += (c >= 32 && c < 127) ? c : '?';
  }
  return s;
}
std::string ObjName(const uint8_t* base, uint32_t o) {
  if (!Readable(o, 56)) return "?";
  std::string n = NameText(base, Load32(base, o + 40));
  const uint32_t number = Load32(base, o + 44);
  if (number) n += "_" + std::to_string(number - 1);
  return n;
}
std::string Path(const uint8_t* base, uint32_t o) {
  std::string p;
  for (int d = 0; o && d < 8 && Readable(o, 56); ++d, o = Load32(base, o + 36)) {
    p = p.empty() ? ObjName(base, o) : ObjName(base, o) + "." + p;
  }
  return p;
}

uint64_t g_dead_linkers = 0;

}  // namespace

// ULinkerLoad::Preload(Object) (r3 the linker's FArchive part, r4 the object): an object that still needs loading and
// names another linker is sent to that one (its FArchive part's Preload, slot 4). A King of the Hill session
// (2026-12-12) found that other linker destroyed and its bytes reused ("Call to invalid or unregistered function at
// guest address 0x430157E0 (from sub_827070D8 + 0x23B)", a package's load right after a rotation): the object kept a
// linker that was gone. A live linker's two vtables are in the image; when they are not, the object is logged and let
// go of the way ULinkerLoad::DetachExport leaves it (no linker, no load pending), so the load goes on.
bool DeadLinker(uint8_t* base, uint32_t archive, uint32_t object) {
  if (!object || !archive || archive < kLinkerArchive) return false;
  if (!(Load32(base, object + 8) & kNeedLoadHigh)) return false;
  const uint32_t linker = Load32(base, object + 28);
  if (!linker || linker == archive - kLinkerArchive) return false;
  if (Readable(linker, kLinkerArchive + 4)) {
    const uint32_t vt_object = Load32(base, linker), vt_archive = Load32(base, linker + kLinkerArchive);
    if (InImage(vt_object) && InImage(vt_archive) && Readable(vt_archive + 16, 4) &&
        InImage(Load32(base, vt_archive + 16))) {
      return false;  // alive
    }
  }
  const uint32_t index = Load32(base, object + 4);
  const bool listed = index < Load32(base, kObjects + 4) && Load32(base, Load32(base, kObjects) + 4 * index) == object;
  const uint32_t cls = Load32(base, object + 48);
  ++g_dead_linkers;
  REXLOG_ERROR("[loading] frame {}: object {:08X} '{}' (class {}, {} in the object list, export {}) still needs loading "
               "from linker {:08X}, which is gone (its words: {:08X} {:08X}, this linker's {:08X} {:08X}): {}",
               mk9::online::CurrentFrame(), object, Path(base, object), cls ? ObjName(base, cls) : std::string("?"),
               listed ? "listed" : "NOT", int32_t(Load32(base, object + 32)), linker,
               Readable(linker, 4) ? Load32(base, linker) : 0u,
               Readable(linker, kLinkerArchive + 4) ? Load32(base, linker + kLinkerArchive) : 0u,
               Load32(base, archive - kLinkerArchive), Load32(base, archive),
               listed ? "let go of" : "not touched (no live object there), its load skipped");
  if (listed) {  // a live object: what DetachExport leaves; a dead one's bytes are the heap's now, left as they are
    Store32(base, object + 28, 0);            // _Linker
    Store32(base, object + 32, 0xFFFFFFFFu);  // _LinkerIndex: INDEX_NONE
    Store32(base, object + 8, Load32(base, object + 8) & ~kNeedLoadHigh);
  }
  return true;
}

uint64_t DeadLinkers() { return g_dead_linkers; }

uint32_t Pending(const uint8_t* base) { return Load32(base, kAsyncPackagesNum); }

bool InFlush() { return g_flush_depth > 0; }

bool Enabled() { return REXCVAR_GET(mk9_flush_loads); }

// A package's name as LoadPackageAsync gets it: an FString (TCHAR* data, num with the terminator, max), one byte a
// character in MK9's build ("ui_s_legal").
std::string PackageName(const uint8_t* base, uint32_t fstring) {
  std::string out;
  if (fstring < 0x10000 || fstring >= 0xF0000000u) return out;
  const uint32_t data = Load32(base, fstring);
  const uint32_t num = Load32(base, fstring + 4);
  if (data < 0x10000 || data >= 0xF0000000u || num > 260) return out;
  for (uint32_t i = 0; i + 1 < num; ++i) {
    const uint8_t c = base[data + i];
    if (c == 0) break;
    out += (c >= 32 && c < 127) ? char(c) : '?';
  }
  return out;
}

void FlushPending(PPCContext& ctx, uint8_t* base) {
  const uint32_t pending = Load32(base, kAsyncPackagesNum);
  if (pending == 0 || pending > 100000) return;
  const auto start = std::chrono::steady_clock::now();
  const PPCContext saved = ctx;
  ++g_flush_depth;
  __imp__sub_8272EC30(ctx, base);
  --g_flush_depth;
  ctx = saved;
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  ++g_flushes;
  g_packages += pending;
  g_ms += ms;
  if (ms > g_longest_ms) g_longest_ms = ms;
  REXLOG_INFO("[loading] {} package(s) finished at the frame's start in {:.1f} ms ({} flushes, {} packages, "
              "{:.0f} ms so far; longest {:.1f} ms)", pending, ms, g_flushes, g_packages, g_ms, g_longest_ms);
  if (g_flush_depth == 0) mk9::netplay::PackagesIn();
}

}  // namespace mk9::loading

// UObject::LoadPackageAsync (r3 the package's name, an FString; r4 the completion callback, r5 its data, r6 a GUID
// or null): in a fight with rollback a load means the fight is decided, and the rest of the epoch goes on in lockstep
// (netplay.h, AboutToLoad); a frame that will be run again leaves the load to its corrected run.
// UObject::FlushAsyncLoading, whoever calls it (the game, FlushPending, a collection's flush): counted, so a collection
// started from inside a load (a package's completion callback) does not flush again from inside it (InFlush).
REX_HOOK_RAW(sub_8272EC30) {
  const uint32_t pending = mk9::loading::Pending(base);
  ++mk9::loading::g_flush_depth;
  __imp__sub_8272EC30(ctx, base);
  if (--mk9::loading::g_flush_depth == 0 && pending) mk9::netplay::PackagesIn();
}

extern "C" REX_FUNC(__imp__sub_827070D8);
REX_HOOK_RAW(sub_827070D8) {
  if (mk9::loading::DeadLinker(base, ctx.r3.u32, ctx.r4.u32)) return;
  __imp__sub_827070D8(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_82730F70);
REX_HOOK_RAW(sub_82730F70) {
  const std::string name = mk9::loading::PackageName(base, ctx.r3.u32);
  mk9::script_input::NotePackage(name);  // tests: the scripted gamepad's "@<package>" anchors
  if (REXCVAR_GET(mk9_log_loads)) {
    REXLOG_INFO("[loading] package '{}' asked for at frame {}", name, mk9::online::CurrentFrame());
  }
  if (!mk9::netplay::AboutToLoad(name.c_str())) return;
  mk9::netplay::PackageAsked(base, name);
  mk9::snapshot::SyncTestStop(("a package load (" + name + ")").c_str());
  __imp__sub_82730F70(ctx, base);
}
