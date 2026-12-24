// Do the recompiled game's own functions, as each build compiled them, give the same on ARM as on x86?
// (tools/android/fp_check/functions.sh)
//
// fp_check runs every instruction by itself; this runs whole functions of the game, the very objects of the Linux and
// the Android builds, so what a compiler does across instructions counts too (an operation moved past a change of the
// float mode, two of them made one). Every function is called with the same registers and memory: pointers into a
// block of made-up floats, integers and pointers, numbers in the float registers, the game's own image where it goes.
// A function that calls the system, jumps out of the code or does not end is left out (the same input must end on both
// machines to count). What each one leaves in the registers, the block and its stack is hashed, as it came out and
// with every NaN made equal; functions.py lines up both machines' files.
//
// What is left between the two processors is the sign of a NaN made out of numbers (0 / 0, infinity - infinity), and
// what a function then does with it. So that no other difference hides behind that one, the x86 run also notes which
// calls made an invalid operation: a value that differs in a call without one has another cause.
//
//   fn_check run <first> <end> <inputs> <result> [<the other machine's result>]   functions [first, end) of the table
//   fn_check show <function> <input>                                              what it is given and what it leaves
#include <csetjmp>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include <bit>
#include <cfloat>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <sys/ucontext.h>
#include <unistd.h>

#include <rex/image_info.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>

#include "inputs.h"

extern const rex::PPCImageInfo PPCImageConfig;

namespace {

constexpr uint32_t kBlock = 0x40000000u, kBlockSize = 0x10000u;   // what the registers point into
constexpr uint32_t kStack = 0x70000000u, kStackTop = kStack + 0xF000u;
constexpr uint32_t kTls = 0x71000000u;
constexpr uint32_t kImage = 0x82000000u;

uint8_t* g_base = nullptr;
sigjmp_buf g_out;
volatile sig_atomic_t g_running = 0;
volatile int g_ticks = 0;
int g_tick_limit = 4;

enum Status : uint32_t { kEnded = 0, kFault = 1, kTooLong = 2, kSkipped = 3 };

volatile int g_signal = 0;             // the last fault: its signal, the address it was on and the code's
volatile uint64_t g_fault_at = 0, g_fault_pc = 0;
volatile int g_invalid = 0;            // the call made an invalid operation (x86 only), the first one at:
volatile uint64_t g_invalid_pc = 0;
PPCContext* g_ctx = nullptr;
#if !defined(__aarch64__)
constexpr uint32_t kInvalidMask = 0x80;  // MXCSR: the invalid operation's exception masked
#endif

void OnFault(int signal, siginfo_t* info, void* context) {
  g_signal = signal;
  g_fault_at = uint64_t(uintptr_t(info->si_addr));
#if defined(__aarch64__)
  g_fault_pc = static_cast<ucontext_t*>(context)->uc_mcontext.pc;
#else
  g_fault_pc = uint64_t(static_cast<ucontext_t*>(context)->uc_mcontext.gregs[REG_RIP]);
  if (signal == SIGFPE && info->si_code == FPE_FLTINV && g_running) {  // the first of the call: on, with the usual NaN
    if (!g_invalid) g_invalid_pc = g_fault_pc;
    g_invalid = 1;
    static_cast<ucontext_t*>(context)->uc_mcontext.fpregs->mxcsr |= kInvalidMask;
    g_ctx->fpscr.csr |= kInvalidMask;
    return;
  }
#endif
  if (g_running) {
    g_running = 0;
    siglongjmp(g_out, kFault);
  }
  _exit(3);
}

void OnTick(int) {
  if (g_running && ++g_ticks > g_tick_limit) {
    g_running = 0;
    siglongjmp(g_out, kTooLong);
  }
}

[[noreturn]] void Leave(PPCContext&, uint8_t*) {
  g_running = 0;
  siglongjmp(g_out, kFault);
}

uint32_t Be(uint32_t v) { return __builtin_bswap32(v); }

// The functions' addresses are the same on both machines: a made-up index can read them out of the table below, which a
// function would then give as a difference. Each is a jump to the real one, at an address of our choice.
struct Jumps {
  static constexpr uintptr_t kAt = 0x10000000000ull;
  static constexpr size_t kEach = 16;

  static bool Make() {
    size_t count = 0;
    while (PPCFuncMappings[count].guest) ++count;
    const size_t size = (count * kEach + 0xFFFF) & ~size_t(0xFFFF);
    auto* at = static_cast<uint8_t*>(mmap(reinterpret_cast<void*>(kAt), size, PROT_READ | PROT_WRITE,
                                          MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0));
    if (at == MAP_FAILED) return false;
    for (size_t i = 0; i < count; ++i) {
      const uint64_t to = uint64_t(reinterpret_cast<uintptr_t>(PPCFuncMappings[i].host));
      uint8_t* p = at + i * kEach;
#if defined(__aarch64__)
      const uint32_t code[2] = {0x58000050u, 0xD61F0200u};  // ldr x16, .+8; br x16
      std::memcpy(p, code, 8);
      std::memcpy(p + 8, &to, 8);
#else
      p[0] = 0x48, p[1] = 0xB8;  // mov rax, to; jmp rax
      std::memcpy(p + 2, &to, 8);
      p[10] = 0xFF, p[11] = 0xE0;
#endif
    }
    __builtin___clear_cache(reinterpret_cast<char*>(at), reinterpret_cast<char*>(at + size));
    return mprotect(at, size, PROT_READ | PROT_EXEC) == 0;
  }
  static PPCFunc* Of(size_t i) { return reinterpret_cast<PPCFunc*>(kAt + i * kEach); }
};

struct Machine {
  uint32_t table_lo, table_hi;  // the function table behind the image (REX_LOOKUP_FUNC)

  bool Make(const char* image_path) {
    constexpr size_t kAll = 0x100000000ull;
    g_base = static_cast<uint8_t*>(mmap(nullptr, kAll + 0x10000, PROT_READ | PROT_WRITE,
                                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
    if (g_base == MAP_FAILED) return false;
    const int fd = open(image_path, O_RDONLY);
    if (fd < 0) return false;
    const size_t size = PPCImageConfig.image_size;
    if (mmap(g_base + kImage, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FIXED, fd, 0) == MAP_FAILED) return false;
    close(fd);
    table_lo = PPCImageConfig.image_base + PPCImageConfig.image_size;
    table_hi = table_lo + (PPCImageConfig.code_size + 0x10000u) * 2u;
    table_hi = (table_hi + 0xFFFFu) & ~0xFFFFu;
    auto** table = reinterpret_cast<PPCFunc**>(g_base + table_lo);
    for (size_t i = 0; i < (table_hi - table_lo) / 8; ++i) table[i] = nullptr;
    if (!Jumps::Make()) return false;
    for (size_t i = 0; PPCFuncMappings[i].guest; ++i) {
      if (!PPCFuncMappings[i].host) continue;
      const uint64_t at = uint64_t(uint32_t(PPCFuncMappings[i].guest) - PPCImageConfig.code_base) * 2;
      *reinterpret_cast<PPCFunc**>(g_base + table_lo + at) = Jumps::Of(i);
    }
    mprotect(g_base + table_lo, table_hi - table_lo, PROT_READ);
    // the reset must really give clean pages (an emulator may ignore it)
    g_base[kBlock] = 1;
    const uint8_t was = g_base[kImage + 0x100];
    g_base[kImage + 0x100] = uint8_t(was + 1);
    Reset();
    return g_base[kBlock] == 0 && g_base[kImage + 0x100] == was;
  }

  void Reset() {
    madvise(g_base, table_lo, MADV_DONTNEED);  // the image is a private view of its file: its own bytes again
    madvise(g_base + table_hi, 0x100000000ull + 0x10000 - table_hi, MADV_DONTNEED);
  }
};

void Fill(PPCContext& ctx, Rng& r, int cls) {
  std::memset(&ctx, 0, sizeof(ctx));
  auto* block = reinterpret_cast<uint32_t*>(g_base + kBlock);
  for (uint32_t i = 0; i < kBlockSize / 4; ++i) {
    const uint32_t kind = r.below(16);
    uint32_t word;
    if (kind < 10) word = RandomSingle(r, cls);
    else if (kind < 13) word = kBlock + (r.below(kBlockSize / 2 / 16) * 16);
    else if (kind < 15) word = r.below(5);
    else word = 0;
    block[i] = Be(word);
  }
  PPCRegister* args[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  for (int i = 0; i < 8; ++i) {
    const uint32_t kind = r.below(16);
    if (kind < 11 || i < 2) args[i]->u64 = kBlock + r.below(kBlockSize / 2 / 16) * 16;
    else if (kind < 14) args[i]->u64 = r.below(17);
    else args[i]->u64 = RandomSingle(r, cls);
  }
  ctx.r1.u64 = kStackTop;
  ctx.r13.u64 = kTls;
  ctx.lr = 0;
  PPCRegister* f = &ctx.f0;
  for (int i = 0; i < 14; ++i) f[i].u64 = RandomDouble(r, cls);
  PPCVRegister* v = &ctx.v0;
  for (int i = 0; i < 14; ++i) {
    for (int k = 0; k < 4; ++k) v[i].u32[k] = RandomSingle(r, cls);
  }
  ctx.fpscr.InitHost();
  ctx.fpscr.storeFromGuest(0);
  ctx.fpscr.disableFlushModeUnconditional();
}

Status Call(PPCFunc* f, PPCContext& ctx) {
  g_ticks = 0;
  g_invalid = 0;
  g_ctx = &ctx;
#if !defined(__aarch64__)
  ctx.fpscr.csr &= ~kInvalidMask;
  ctx.fpscr.setcsr(ctx.fpscr.csr);
#endif
  const int out = sigsetjmp(g_out, 0);
  if (out == 0) {
    g_running = 1;
    f(ctx, g_base);
    g_running = 0;
  }
  // the host's float mode back, whatever the function left
  rex::ppc::FPSCRRegister mode{};
  mode.InitHost();
  mode.storeFromGuest(0);
  mode.disableFlushModeUnconditional();
  sigset_t none;
  sigemptyset(&none);
  sigprocmask(SIG_SETMASK, &none, nullptr);
  return Status(out);
}

// Calls it with every word the function left: the registers of its interface (what a caller may read), the block and
// the stack.
template <typename Each>
void Results(PPCContext& ctx, const Each& each) {
  char name[24];
  PPCRegister* gpr[] = {&ctx.r0, &ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10, &ctx.r11, &ctx.r12};
  static const int number[] = {0, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
  for (int i = 0; i < 11; ++i) {
    std::snprintf(name, sizeof(name), "r%d", number[i]);
    each(name, uint32_t(gpr[i]->u64 >> 32), gpr[i]->u32, false);
  }
  PPCRegister* f = &ctx.f0;
  for (int i = 0; i < 14; ++i) {
    std::snprintf(name, sizeof(name), "f%d", i);
    each(name, uint32_t(f[i].u64 >> 32), f[i].u32, true);
  }
  PPCVRegister* v = &ctx.v0;
  for (int i = 0; i < 14; ++i) {
    for (int k = 3; k >= 0; --k) {
      std::snprintf(name, sizeof(name), "v%d.%d", i, 3 - k);
      each(name, 0, v[i].u32[k], false);
    }
  }
  const auto memory = [&](uint32_t from, uint32_t size) {
    for (uint32_t a = from; a < from + size; a += 4) {
      std::snprintf(name, sizeof(name), "%08X", a);
      each(name, 0, Be(*reinterpret_cast<uint32_t*>(g_base + a)), false);
    }
  };
  memory(kBlock, kBlockSize);
  memory(kStackTop - 0x400, 0x500);
}

struct Hashes {
  uint64_t raw = 0xCBF29CE484222325ull, same = 0xCBF29CE484222325ull;
  void Add(uint32_t hi, uint32_t lo, bool real) {
    Mix(raw, uint64_t(hi) << 32 | lo);
    if (real) {
      uint64_t bits = uint64_t(hi) << 32 | lo;
      if ((bits & 0x7FFFFFFFFFFFFFFFull) > 0x7FF0000000000000ull) bits = 0x7FF8000000000000ull;
      Mix(same, bits);
    } else {
      const auto plain = [](uint32_t w) { return (w & 0x7FFFFFFFu) > 0x7F800000u ? 0x7FC00000u : w; };
      if (plain(lo) != lo && (hi == 0 || hi == 0xFFFFFFFFu)) hi = 0;  // read as an integer, its sign goes on up
      Mix(same, uint64_t(plain(hi)) << 32 | plain(lo));
    }
  }
  static void Mix(uint64_t& h, uint64_t v) {
    h = (h ^ v) * 0x9E3779B97F4A7C15ull;
    h ^= h >> 29;
  }
};

// The same as Results, without names: this runs for every call.
void HashResults(PPCContext& ctx, Hashes& h) {
  PPCRegister* gpr[] = {&ctx.r0, &ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10, &ctx.r11, &ctx.r12};
  for (PPCRegister* g : gpr) h.Add(uint32_t(g->u64 >> 32), g->u32, false);
  PPCRegister* f = &ctx.f0;
  for (int i = 0; i < 14; ++i) h.Add(uint32_t(f[i].u64 >> 32), f[i].u32, true);
  PPCVRegister* v = &ctx.v0;
  for (int i = 0; i < 14; ++i) {
    for (int k = 3; k >= 0; --k) h.Add(0, v[i].u32[k], false);
  }
  const auto* p = reinterpret_cast<const uint32_t*>(g_base + kBlock);
  for (uint32_t i = 0; i < kBlockSize / 4; ++i) h.Add(0, Be(p[i]), false);
  p = reinterpret_cast<const uint32_t*>(g_base + kStackTop - 0x400);
  for (uint32_t i = 0; i < 0x500 / 4; ++i) h.Add(0, Be(p[i]), false);
}

int Class(int input) {  // the classes of inputs.h: most calls get what a game has
  static const int order[] = {0, 1, 0, 2, 0, 3, 0, 2};
  return order[input & 7];
}

}  // namespace

// What the recompiled code asks of the runtime.
extern "C" {
volatile unsigned long long g_rex_ro_checked = 0;
void RexRoMismatch(unsigned) noexcept {}
int StubRegisterLogCategory(const char*) __asm__("_ZN3rex19RegisterLogCategoryEPKc");
int StubRegisterLogCategory(const char*) { return 0; }
}
namespace rex::runtime {
PPCFunc* ResolveIndirectFunction(uint32_t) { return &Leave; }
}  // namespace rex::runtime

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  static Machine machine;
  const char* image = std::getenv("MK9_IMAGE");
  if (!machine.Make(image ? image : "out/default_image.bin")) {
    std::printf("the guest memory could not be made\n");
    return 1;
  }
  int count = 0;
  while (PPCFuncMappings[count].guest) ++count;
  // the faults' own stack (a function that calls itself for ever uses all of the other)
  static uint8_t alternate[65536];
  stack_t ss{};
  ss.ss_sp = alternate;
  ss.ss_size = sizeof(alternate);
  sigaltstack(&ss, nullptr);
  struct sigaction sa{};
  sa.sa_sigaction = OnFault;
  sa.sa_flags = SA_ONSTACK | SA_NODEFER | SA_SIGINFO;
  for (int s : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP, SIGABRT}) sigaction(s, &sa, nullptr);
  sa.sa_flags = SA_ONSTACK | SA_NODEFER;
  sa.sa_handler = OnTick;
  sigaction(SIGALRM, &sa, nullptr);
  if (const char* ticks = std::getenv("MK9_TICKS")) g_tick_limit = std::atoi(ticks);
  itimerval every{{0, 10000}, {0, 10000}};
  setitimer(ITIMER_REAL, &every, nullptr);

  static PPCContext ctx;
  if (argc == 4 && !std::strcmp(argv[1], "show")) {
    const int f = std::atoi(argv[2]), input = std::atoi(argv[3]);
    Rng r{Seed(f, Class(input), input)};
    Fill(ctx, r, Class(input));
    std::printf("function %08X input %d class %d\n", uint32_t(PPCFuncMappings[f].guest), input, Class(input));
    Results(ctx, [](const char* name, uint32_t hi, uint32_t lo, bool) { std::printf("in %s %08X%08X\n", name, hi, lo); });
    const Status s = Call(PPCFuncMappings[f].host, ctx);
    std::printf("status %d\n", int(s));
    if (g_invalid) std::printf("invalid operation at %llX\n", static_cast<unsigned long long>(g_invalid_pc));
    if (s == kFault) {
      std::printf("signal %d at %llX (guest %llX), code %llX\n", g_signal, static_cast<unsigned long long>(g_fault_at),
                  static_cast<unsigned long long>(g_fault_at - uint64_t(uintptr_t(g_base))),
                  static_cast<unsigned long long>(g_fault_pc));
    }
    Results(ctx, [](const char* name, uint32_t hi, uint32_t lo, bool) { std::printf("out %s %08X%08X\n", name, hi, lo); });
    return 0;
  }
  if (argc < 6 || std::strcmp(argv[1], "run")) {
    std::printf("%d functions; fn_check run <first> <end> <inputs> <result> [<other result>] | show <function> <input>\n", count);
    return 2;
  }
  const int first = std::atoi(argv[2]), end = std::min(std::atoi(argv[3]), count), inputs = std::atoi(argv[4]);
  struct Record {
    uint32_t status;
    uint32_t raw, same;
    uint32_t invalid;  // x86: it made an invalid operation
  };
  std::unique_ptr<Record[]> other;
  if (argc > 6) {
    other = std::make_unique<Record[]>(size_t(end - first) * size_t(inputs));
    std::FILE* in = std::fopen(argv[6], "rb");
    if (!in || std::fread(other.get(), sizeof(Record), size_t(end - first) * size_t(inputs), in) != size_t(end - first) * size_t(inputs)) {
      std::printf("%s is not the same run's\n", argv[6]);
      return 1;
    }
    std::fclose(in);
  }
  std::FILE* out = std::fopen(argv[5], "wb");
  if (!out) return 1;
  int seen[4] = {};
  for (int f = first; f < end; ++f) {
    int lost = 0;
    for (int i = 0; i < inputs; ++i) {
      Record rec{kSkipped, 0, 0, 0};
      // what did not end there, and what never ends here (two inputs in a row), is not run
      if (PPCFuncMappings[f].host && lost < 2 && (!other || other[size_t(f - first) * size_t(inputs) + size_t(i)].status == kEnded)) {
        machine.Reset();
        Rng r{Seed(f, Class(i), i)};
        Fill(ctx, r, Class(i));
        rec.status = Call(PPCFuncMappings[f].host, ctx);
        lost = rec.status == kTooLong ? lost + 1 : 0;
        if (rec.status == kEnded) {
          Hashes h;
          HashResults(ctx, h);
          rec.raw = uint32_t(h.raw >> 32);
          rec.same = uint32_t(h.same >> 32);
          rec.invalid = uint32_t(g_invalid);
        }
      }
      ++seen[rec.status];
      std::fwrite(&rec, sizeof(rec), 1, out);
    }
  }
  std::fclose(out);
  std::printf("functions %d-%d, %d inputs: %d ended, %d faults, %d too long, %d not run\n", first, end, inputs, seen[0], seen[1], seen[2], seen[3]);
  return 0;
}
