// mk9-lauta (2026-12-22): a fast clock for the emulator's tests. Not part of the game: emulator.ps1 loads it in front of
// libc in the process every app is forked from (zygote.cpp), so it serves the x86_64 APK and, through the emulator's
// ARM translator, the arm64 one the players get.
//
// Under Windows' hypervisor platform the emulator's virtual CPUs have their time stamp counters seconds apart (CPU 0's
// was 1.5 to 2.6 s ahead of the rest, by the boot), so its Linux drops them and every clock_gettime reads the emulated
// HPET: a trip out of the virtual machine, 7 to 20 us. The game reads the clock with every render command: 13 frames a
// second in the character select, where a phone's read costs nothing. Here the counters are read with their CPU's offset
// (rdtscp says which CPU it was), measured once, and held to the kernel's own CLOCK_MONOTONIC (the timed waits use it).

#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <x86intrin.h>

#include <android/log.h>

namespace {

constexpr int kMaxCpus = 32;
constexpr int64_t kSecond = 1000000000;

int64_t g_offset[kMaxCpus];  // ticks to add to a CPU's counter: CPU 0's
int g_cpus = 0;

// ns = base_ns + (ticks - base_ticks) * rate, republished every quarter of a second (a sequence lock)
struct Line {
  int64_t base_ticks, base_ns;
  double rate;
};
std::atomic<uint32_t> g_sequence{0};
Line g_line;
std::atomic<int64_t> g_next_check{0};  // in ticks
std::atomic<bool> g_ready{false};
std::atomic_flag g_checking = ATOMIC_FLAG_INIT;

// (libc's syscall is replaced below)
inline long Raw(long number, long a, long b, long c, long d, long e, long f) {
  long result;
  register long r10 __asm__("r10") = d;
  register long r8 __asm__("r8") = e;
  register long r9 __asm__("r9") = f;
  __asm__ volatile("syscall" : "=a"(result) : "a"(number), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                   : "rcx", "r11", "memory");
  return result;
}

int64_t Kernel(clockid_t id) {
  timespec t;
  Raw(SYS_clock_gettime, id, long(&t), 0, 0, 0, 0);
  return int64_t(t.tv_sec) * kSecond + t.tv_nsec;
}

inline int64_t Ticks() {
  unsigned aux;
  const int64_t t = int64_t(__rdtscp(&aux));
  return t + g_offset[aux & 0xFFF & (kMaxCpus - 1)];
}

bool Pin(int cpu) {
  cpu_set_t set;
  CPU_ZERO(&set);
  CPU_SET(cpu, &set);
  return sched_setaffinity(0, sizeof(set), &set) == 0;
}

struct PingPong {
  int cpu;
  std::atomic<uint32_t> ask{0};
  std::atomic<int64_t> answer{0};
};
constexpr uint32_t kRounds = 20000;

void* Answer(void* arg) {
  auto* p = static_cast<PingPong*>(arg);
  Pin(p->cpu);
  for (uint32_t i = 1; i <= kRounds; ++i) {
    while (p->ask.load(std::memory_order_acquire) != i) {
    }
    p->answer.store(int64_t(__rdtsc()), std::memory_order_release);
  }
  return nullptr;
}

// How far each CPU's counter is from CPU 0's: the shortest of many round trips.
void MeasureOffsets() {
  for (int cpu = 1; cpu < g_cpus; ++cpu) {
    PingPong p;
    p.cpu = cpu;
    pthread_t other;
    if (pthread_create(&other, nullptr, Answer, &p) != 0) continue;
    int64_t best = INT64_MAX;
    for (uint32_t i = 1; i <= kRounds; ++i) {
      p.answer.store(0, std::memory_order_relaxed);
      const int64_t a = int64_t(__rdtsc());
      p.ask.store(i, std::memory_order_release);
      int64_t b;
      while (!(b = p.answer.load(std::memory_order_acquire))) {
      }
      const int64_t c = int64_t(__rdtsc());
      if (c - a < best) {
        best = c - a;
        g_offset[cpu] = a + (c - a) / 2 - b;
      }
    }
    pthread_join(other, nullptr);
  }
}

// The kernel's clock and the counter at the same moment: the shortest of a few reads.
void Sample(int64_t* ticks, int64_t* ns) {
  int64_t best = INT64_MAX;
  for (int i = 0; i < 12; ++i) {
    const int64_t a = Ticks(), n = Kernel(CLOCK_MONOTONIC), b = Ticks();
    if (b - a < best) {
      best = b - a;
      *ticks = a + (b - a) / 2;
      *ns = n;
    }
  }
}

void Publish(const Line& line) {
  g_sequence.fetch_add(1, std::memory_order_acq_rel);
  g_line = line;
  g_sequence.fetch_add(1, std::memory_order_acq_rel);
}

inline int64_t At(const Line& line, int64_t ticks) { return line.base_ns + int64_t(double(ticks - line.base_ticks) * line.rate); }

inline int64_t Now(int64_t* ticks_out) {
  for (;;) {
    const uint32_t before = g_sequence.load(std::memory_order_acquire);
    if (before & 1) continue;
    const Line line = g_line;
    std::atomic_thread_fence(std::memory_order_acquire);
    const int64_t ticks = Ticks();
    if (g_sequence.load(std::memory_order_acquire) != before) continue;
    *ticks_out = ticks;
    return At(line, ticks);
  }
}

// Every quarter of a second one caller compares with the kernel and bends the rate to meet it half a second later:
// the clock never jumps nor goes back.
void Check(int64_t ticks) {
  if (g_checking.test_and_set(std::memory_order_acquire)) return;
  if (ticks >= g_next_check.load(std::memory_order_relaxed)) {
    static int64_t first_ticks = 0, first_ns = 0;
    int64_t t, n;
    Sample(&t, &n);
    if (!first_ticks) first_ticks = g_line.base_ticks, first_ns = g_line.base_ns;
    const double true_rate = double(n - first_ns) / double(t - first_ticks);
    int64_t mine = At(g_line, t);
    // not looked at for long (the process slept, or was just forked from one that did): straight to the kernel's time
    if (n > mine && double(t - g_line.base_ticks) * true_rate > 2.0 * double(kSecond)) mine = n;
    const double half_second = 0.5 * double(kSecond) / true_rate;
    double rate = true_rate + double(n - mine) / half_second;
    if (rate < true_rate * 0.5) rate = true_rate * 0.5;
    if (rate > true_rate * 1.5) rate = true_rate * 1.5;
    Publish({t, mine, rate});
    g_next_check.store(t + int64_t(0.25 * double(kSecond) / true_rate), std::memory_order_relaxed);
  }
  g_checking.clear(std::memory_order_release);
}

// libc's own clock_gettime jumps here too: the ARM translator calls it by its address.
void Redirect() {
  auto* theirs = static_cast<uint8_t*>(dlsym(RTLD_NEXT, "clock_gettime"));
  const uint64_t mine = uint64_t(&clock_gettime);
  if (!theirs || uint64_t(theirs) == mine) return;
  const uintptr_t page = uintptr_t(sysconf(_SC_PAGESIZE)), at = uintptr_t(theirs) & ~(page - 1);
  if (mprotect(reinterpret_cast<void*>(at), page * 2, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
    __android_log_print(ANDROID_LOG_WARN, "fastclock", "libc's clock_gettime stays as it is: %s", strerror(errno));
    return;
  }
  uint8_t jump[12] = {0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0};  // mov rax, mine; jmp rax
  memcpy(jump + 2, &mine, 8);
  memcpy(theirs, jump, sizeof(jump));
  mprotect(reinterpret_cast<void*>(at), page * 2, PROT_READ | PROT_EXEC);
}

__attribute__((constructor)) void Start() {
  g_cpus = int(sysconf(_SC_NPROCESSORS_ONLN));
  if (g_cpus < 1 || g_cpus > kMaxCpus) return;
  // the kernel's own clock already fast (a time stamp counter it trusts): nothing to do
  const int64_t a = Kernel(CLOCK_MONOTONIC);
  for (int i = 0; i < 100; ++i) Kernel(CLOCK_MONOTONIC);
  const int64_t cost = (Kernel(CLOCK_MONOTONIC) - a) / 101;
  if (cost < 1500) {
    __android_log_print(ANDROID_LOG_INFO, "fastclock", "a read of the kernel's clock takes %lld ns: left as it is", (long long)cost);
    return;
  }
  cpu_set_t mine;
  sched_getaffinity(0, sizeof(mine), &mine);
  Pin(0);
  MeasureOffsets();
  int64_t t0, n0, t1, n1;
  Sample(&t0, &n0);
  usleep(200000);
  Sample(&t1, &n1);
  sched_setaffinity(0, sizeof(mine), &mine);
  const double rate = double(n1 - n0) / double(t1 - t0);
  Publish({t1, n1, rate});
  g_next_check.store(t1 + int64_t(0.25 * double(kSecond) / rate), std::memory_order_relaxed);
  g_ready.store(true, std::memory_order_release);
  Redirect();
  __android_log_print(ANDROID_LOG_INFO, "fastclock",
                      "a read of the kernel's clock takes %lld ns: the counters instead (%d CPUs, %.1f MHz, CPU 1 off by %.1f ms)",
                      (long long)cost, g_cpus, 1000.0 / rate, double(g_offset[1]) * rate / 1e6);
}

}  // namespace

namespace {
bool Mine(clockid_t id) { return g_ready.load(std::memory_order_acquire) && (id == CLOCK_MONOTONIC || id == CLOCK_MONOTONIC_RAW); }
long Result(long result) {
  if (result < 0 && result > -4096) {
    errno = int(-result);
    return -1;
  }
  return result;
}
}  // namespace

extern "C" __attribute__((visibility("default"))) int clock_gettime(clockid_t id, timespec* ts) {
  if (!Mine(id)) return int(Result(Raw(SYS_clock_gettime, id, long(ts), 0, 0, 0, 0)));
  int64_t ticks;
  const int64_t ns = Now(&ticks);
  if (ticks >= g_next_check.load(std::memory_order_relaxed)) Check(ticks);
  ts->tv_sec = time_t(ns / kSecond);
  ts->tv_nsec = long(ns % kSecond);
  return 0;
}

// (and the translated programs' own system calls)
extern "C" __attribute__((visibility("default"))) long syscall(long number, ...) {
  va_list args;
  va_start(args, number);
  long a[6];
  for (long& value : a) value = va_arg(args, long);
  va_end(args);
  if (number == SYS_clock_gettime && a[1] && Mine(clockid_t(a[0]))) {
    return clock_gettime(clockid_t(a[0]), reinterpret_cast<timespec*>(a[1]));
  }
  return Result(Raw(number, a[0], a[1], a[2], a[3], a[4], a[5]));
}
