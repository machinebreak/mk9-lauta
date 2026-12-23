// Does the recompiled game compute the same on ARM as on x86? (run.sh)
//
// ops.inc (make_ops.py) holds the C++ of every distinct instruction of the recompiled game. This runs each of them on
// the same pseudo-random registers and memory and writes the result, one hash per instruction, input class and block of
// inputs. The same program is built for x86-64 and for arm64; compare.py lines up both outputs, asks both programs for
// the first input that differs of each instruction (--show) and tells what differs.
#include <algorithm>
#include <bit>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include <rex/ppc/context.h>
#include <rex/ppc/intrinsics.h>

#include "inputs.h"

using i8 = int8_t;
using i16 = int16_t;
using i32 = int32_t;
using i64 = int64_t;

namespace {

constexpr uint32_t kMemory = 1024;  // the guest memory of a test: every address wraps in it

uint64_t RandomInteger(Rng& r) {
  switch (r.below(6)) {
    case 0: return r.below(65);
    case 1: return uint64_t(int64_t(int32_t(r.below(257)) - 128));
    case 2: {
      static const uint64_t edge[] = {0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFFFFFFF80000000ull, 0x7FFFFFFFFFFFFFFFull,
                                      0x8000000000000000ull, 0xFFFFFFFFFFFFFFFFull, 0x100000000ull};
      return edge[r.below(8)];
    }
    case 3: return r.next() >> 32;
    default: return r.next();
  }
}

struct alignas(64) State {
  PPCContext ctx;
  alignas(64) uint8_t memory[kMemory + 64];
};

constexpr int kRegisters = 12;

void Fill(State& s, Rng& r, int cls, bool memory) {
  PPCRegister* gpr[] = {&s.ctx.r3, &s.ctx.r4, &s.ctx.r5, &s.ctx.r6, &s.ctx.r7, &s.ctx.r8, &s.ctx.r9, &s.ctx.r10,
                        &s.ctx.r11, &s.ctx.r12, &s.ctx.r13, &s.ctx.r14, &s.ctx.ctr, &s.ctx.reserved};
  for (PPCRegister* g : gpr) g->u64 = RandomInteger(r);
  s.ctx.lr = r.next();
  PPCRegister* f = &s.ctx.f0;
  for (int i = 0; i < kRegisters; ++i) f[i].u64 = RandomDouble(r, cls);
  PPCVRegister* v = &s.ctx.v0;
  // most vectors hold singles; some, integers of every size
  for (int i = 0; i < kRegisters; ++i) {
    if (r.below(4)) {
      for (int k = 0; k < 4; ++k) v[i].u32[k] = RandomSingle(r, cls);
    } else if (cls == 5) {
      v[i].u64[0] = r.next();
      v[i].u64[1] = r.next();
    } else {
      const uint32_t limit = r.below(2) ? 0x40u : 0x10000u;
      for (int k = 0; k < 4; ++k) v[i].u32[k] = r.below(limit) | (r.below(limit) << 16);
    }
  }
  PPCCRRegister* cr = &s.ctx.cr0;
  for (int i = 0; i < 8; ++i) cr[i].set_raw(1u << r.below(4));
  s.ctx.xer.so = uint8_t(r.below(2));
  s.ctx.xer.ov = uint8_t(r.below(2));
  s.ctx.xer.ca = uint8_t(r.below(2));
  s.ctx.vscr_sat = 0;
  if (memory) {
    for (uint32_t i = 0; i < kMemory + 64; i += 4) {
      const uint32_t word = __builtin_bswap32(RandomSingle(r, cls));
      std::memcpy(s.memory + i, &word, 4);
    }
  }
}

}  // namespace

// The memory of the generated code (mk9_pch.h), with every address wrapped into the test's.
#define REX_RAW_ADDR(x) (base + ((u32)(x) & (kMemory - 1)))
#define REX_ADDR_D(r, d) REX_RAW_ADDR((u32)(r) + (d))
#define REX_CARD(ea) ((void)0)
#define REX_LOAD_U8(x) (*(u8*)REX_RAW_ADDR(x))
#define REX_LOAD_U16(x) __builtin_bswap16(*(u16*)REX_RAW_ADDR(x))
#define REX_LOAD_U32(x) __builtin_bswap32(*(u32*)REX_RAW_ADDR(x))
#define REX_LOAD_U64(x) __builtin_bswap64(*(u64*)REX_RAW_ADDR(x))
#define REX_STORE_U8(x, y) (*(u8*)REX_RAW_ADDR(x) = (y))
#define REX_STORE_U16(x, y) (*(u16*)REX_RAW_ADDR(x) = __builtin_bswap16(y))
#define REX_STORE_U32(x, y) (*(u32*)REX_RAW_ADDR(x) = __builtin_bswap32(y))
#define REX_STORE_U64(x, y) (*(u64*)REX_RAW_ADDR(x) = __builtin_bswap64(y))
#define REX_LOAD_D_U8(r, d) REX_LOAD_U8((u32)(r) + (d))
#define REX_LOAD_D_U16(r, d) REX_LOAD_U16((u32)(r) + (d))
#define REX_LOAD_D_U32(r, d) REX_LOAD_U32((u32)(r) + (d))
#define REX_LOAD_D_U64(r, d) REX_LOAD_U64((u32)(r) + (d))
#define REX_STORE_D_U8(r, d, y) REX_STORE_U8((u32)(r) + (d), y)
#define REX_STORE_D_U16(r, d, y) REX_STORE_U16((u32)(r) + (d), y)
#define REX_STORE_D_U32(r, d, y) REX_STORE_U32((u32)(r) + (d), y)
#define REX_STORE_D_U64(r, d, y) REX_STORE_U64((u32)(r) + (d), y)
#define REX_STORE_U8_C REX_STORE_U8
#define REX_STORE_U16_C REX_STORE_U16
#define REX_STORE_U32_C REX_STORE_U32
#define REX_STORE_U64_C REX_STORE_U64
#define REX_STORE_D_U8_C REX_STORE_D_U8
#define REX_STORE_D_U16_C REX_STORE_D_U16
#define REX_STORE_D_U32_C REX_STORE_D_U32
#define REX_STORE_D_U64_C REX_STORE_D_U64
#if defined(__aarch64__)
[[gnu::always_inline]] static inline float RexFloatFromBigEndian(const void* p) noexcept {
  float f;
  __builtin_memcpy(&f, p, 4);
  const float32x2_t v = vset_lane_f32(f, vdup_n_f32(0.0f), 0);
  return vget_lane_f32(vreinterpret_f32_u8(vrev32_u8(vreinterpret_u8_f32(v))), 0);
}
#define REX_LOAD_F32(x) RexFloatFromBigEndian(REX_RAW_ADDR(x))
#define REX_LOAD_D_F32(r, d) RexFloatFromBigEndian(REX_ADDR_D(r, d))
#else
#define REX_LOAD_F32(x) std::bit_cast<float>(u32(REX_LOAD_U32(x)))
#define REX_LOAD_D_F32(r, d) std::bit_cast<float>(u32(REX_LOAD_D_U32(r, d)))
#endif

enum Mode { kAnyMode, kFlushOn, kFlushOff };  // the flush mode an instruction may find (make_ops.py)
using Run = void (*)(PPCContext& __restrict, uint8_t*);
template <int N> struct Op;

#define OP(n, mnemonic, uses, where, memory, mode)                                                      \
  template <> struct Op<n> {                                                                            \
    static constexpr const char* kName = mnemonic;                                                      \
    static constexpr const char* kWhere = where;                                                        \
    static constexpr int kUses = uses;                                                                  \
    static constexpr bool kMemoryOp = memory;                                                           \
    static constexpr Mode kMode = mode;                                                                 \
    [[gnu::noinline]] static void Do(PPCContext& __restrict ctx, [[maybe_unused]] uint8_t* base) {      \
      [[maybe_unused]] PPCRegister temp{};                                                              \
      [[maybe_unused]] PPCVRegister vTemp{};                                                            \
      [[maybe_unused]] uint32_t ea{};
#define OP_END \
  }            \
  }            \
  ;
#include "ops.inc"

#ifndef OP_COUNT
#error "OP_COUNT: how many instructions ops.inc has"
#endif

struct Entry {
  Run run;
  const char* name;
  const char* where;
  int uses;
  bool memory;
  Mode mode;
};

template <int... N>
static const Entry* Table(std::integer_sequence<int, N...>) {
  static const Entry table[] = {{&Op<N>::Do, Op<N>::kName, Op<N>::kWhere, Op<N>::kUses, Op<N>::kMemoryOp, Op<N>::kMode}...};
  return table;
}

// What the instruction left, without the host's own float mode word. canonical: every lane that is a NaN of a single
// (or a double, for the float registers) written as the same one.
static uint64_t Hash(State& s, bool memory, bool canonical) {
  uint64_t h = 0xCBF29CE484222325ull;
  const auto add = [&h](uint64_t v) {
    h = (h ^ v) * 0x9E3779B97F4A7C15ull;
    h ^= h >> 29;
  };
  PPCRegister* gpr[] = {&s.ctx.r3, &s.ctx.r4, &s.ctx.r5, &s.ctx.r6, &s.ctx.r7, &s.ctx.r8, &s.ctx.r9, &s.ctx.r10,
                        &s.ctx.r11, &s.ctx.r12, &s.ctx.r13, &s.ctx.r14, &s.ctx.ctr, &s.ctx.reserved};
  for (PPCRegister* g : gpr) add(g->u64);
  add(s.ctx.lr);
  PPCRegister* f = &s.ctx.f0;
  for (int i = 0; i < kRegisters; ++i) {
    uint64_t bits = f[i].u64;
    if (canonical && (bits & 0x7FFFFFFFFFFFFFFFull) > 0x7FF0000000000000ull) bits = 0x7FF8000000000000ull;
    add(bits);
  }
  PPCVRegister* v = &s.ctx.v0;
  for (int i = 0; i < kRegisters; ++i) {
    for (int k = 0; k < 4; ++k) {
      uint32_t bits = v[i].u32[k];
      if (canonical && (bits & 0x7FFFFFFFu) > 0x7F800000u) bits = 0x7FC00000u;
      add(bits);
    }
  }
  PPCCRRegister* cr = &s.ctx.cr0;
  for (int i = 0; i < 8; ++i) add(cr[i].raw());
  add(s.ctx.xer.so | (s.ctx.xer.ov << 8) | (s.ctx.xer.ca << 16));
  add(s.ctx.vscr_sat);
  if (memory) {
    for (uint32_t i = 0; i < kMemory + 64; i += 4) {
      uint32_t word;
      std::memcpy(&word, s.memory + i, 4);
      word = __builtin_bswap32(word);
      if (canonical && (word & 0x7FFFFFFFu) > 0x7F800000u) word = 0x7FC00000u;
      add(word);
    }
  }
  return h;
}

// The host's float state a guest thread starts with (XThread::Execute), and the flush mode the instruction finds.
static bool FlushBefore(const Entry& e, int input) { return e.mode == kFlushOn || (e.mode == kAnyMode && (input & 1)); }
static void SetMode(State& s, bool flush) {
  s.ctx.fpscr.InitHost();
  s.ctx.fpscr.storeFromGuest(0);
  if (flush)
    s.ctx.fpscr.enableFlushModeUnconditional();
  else
    s.ctx.fpscr.disableFlushModeUnconditional();
}

static void Dump(const char* what, State& s, bool memory) {
  std::printf("%s", what);
  PPCRegister* gpr = &s.ctx.r3;
  (void)gpr;
  std::printf(" r3=%016llX r4=%016llX r5=%016llX", (unsigned long long)s.ctx.r3.u64, (unsigned long long)s.ctx.r4.u64,
              (unsigned long long)s.ctx.r5.u64);
  PPCRegister* f = &s.ctx.f0;
  for (int i = 0; i < 4; ++i) std::printf(" f%d=%016llX", i, (unsigned long long)f[i].u64);
  PPCVRegister* v = &s.ctx.v0;
  for (int i = 0; i < 4; ++i)
    std::printf(" v%d=%08X_%08X_%08X_%08X", i, v[i].u32[3], v[i].u32[2], v[i].u32[1], v[i].u32[0]);
  std::printf(" cr0=%X cr1=%X", s.ctx.cr0.raw(), s.ctx.cr1.raw());
  std::printf(" xer=%d%d%d", s.ctx.xer.so, s.ctx.xer.ov, s.ctx.xer.ca);
  if (memory) {
    uint64_t h = 0;
    for (uint32_t i = 0; i < kMemory + 64; ++i) h = (h ^ s.memory[i]) * 0x100000001B3ull;
    std::printf(" memory=%016llX", (unsigned long long)h);
  }
  std::printf("\n");
}

int main(int argc, char** argv) {
  const Entry* table = Table(std::make_integer_sequence<int, OP_COUNT>{});
  auto state = std::make_unique<State>();
  State& s = *state;
  if (argc == 5 && !std::strcmp(argv[1], "--show")) {
    const int op = std::atoi(argv[2]), cls = std::atoi(argv[3]), input = std::atoi(argv[4]);
    Rng r{Seed(op, cls, input)};
    std::memset(&s.ctx, 0, sizeof(s.ctx));
    Fill(s, r, cls, table[op].memory);
    Dump("in ", s, table[op].memory);
    SetMode(s, FlushBefore(table[op], input));
    table[op].run(s.ctx, s.memory);
    SetMode(s, false);
    Dump("out", s, table[op].memory);
    return 0;
  }
  if (argc < 3) {
    std::printf("fp_check <inputs per instruction and class> <output> | --show <instruction> <class> <input>\n");
    return 2;
  }
  // one record per instruction, class and input: two hashes of 32 bits (as it came out, and with the NaN made equal)
  const int inputs = std::atoi(argv[1]);
  std::FILE* out = std::fopen(argv[2], "wb");
  if (!out) return 1;
  const uint32_t head[4] = {0x46504331u, OP_COUNT, 6, uint32_t(inputs)};
  std::fwrite(head, 4, 4, out);
  auto block = std::make_unique<uint32_t[]>(size_t(inputs) * 2);
  for (int op = 0; op < OP_COUNT; ++op) {
    for (int cls = 0; cls < 6; ++cls) {
      for (int i = 0; i < inputs; ++i) {
        Rng r{Seed(op, cls, i)};
        Fill(s, r, cls, table[op].memory);
        SetMode(s, FlushBefore(table[op], i));
        table[op].run(s.ctx, s.memory);
        SetMode(s, false);
        block[size_t(i) * 2] = uint32_t(Hash(s, table[op].memory, false) >> 32);
        block[size_t(i) * 2 + 1] = uint32_t(Hash(s, table[op].memory, true) >> 32);
      }
      std::fwrite(block.get(), 8, size_t(inputs), out);
    }
  }
  std::fclose(out);
  std::printf("%d instructions, %d inputs of each of 6 classes\n", OP_COUNT, inputs);
  return 0;
}
