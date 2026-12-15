/**
 * @file        rex/core/fiber_switch.cpp
 * @brief       rex::thread::Fiber backend for Horizon (aarch64, no ucontext)
 *
 * devkitA64 has no <ucontext.h>: newlib does not implement makecontext/swapcontext.
 * So the context switch is done by hand, in assembly.
 *
 * It is less daunting than it sounds. A cooperative switch only has to preserve what
 * AAPCS64 requires the callee to preserve:
 *
 *   x19-x28   integers
 *   x29 (fp)  frame pointer
 *   x30 (lr)  return address; it is where the final ret jumps to
 *   sp        stack
 *   d8-d15    floating point, only the low 64 bits
 *
 * Everything volatile (x0-x18, d0-d7, d16-d31) has already been saved by the compiler
 * before calling SwitchTo, because for it this is a normal call.
 *
 * What is deliberately not touched:
 *
 *   TPIDR_EL0  the TLS register. Fibers of the same thread share thread-local
 *              storage, which is exactly what the SDK wants: tls_current_ must
 *              remain the thread's.
 *
 * About stack unwinding: the new fiber starts with fp and lr set to zero, so anything
 * that tries to unwind from its base stops there cleanly instead of following garbage.
 */

#include <rex/platform.h>
#include <rex/thread/fiber.h>

// mk9-lauta (2026-12-15): also Android, whose bionic has no getcontext/makecontext/swapcontext: the same
// aarch64 switch on phones, and an x86_64 one (System V) for the emulator. fiber.h picks REX_FIBER_ASM_*.
#if defined(REX_FIBER_ASM_AARCH64) || defined(REX_FIBER_ASM_X86_64)

#include <cassert>
#include <cstdint>
#include <cstdlib>

namespace {

using Ctx = rex::thread::Fiber::Context;

// The assembly below indexes by fixed offset. If someone reorders Context, this
// fails at compile time instead of corrupting the stack at run time.
#if defined(REX_FIBER_ASM_AARCH64)
static_assert(offsetof(Ctx, x19) == 0, "Context: x19 moved");
static_assert(offsetof(Ctx, x21) == 16, "Context: x21 moved");
static_assert(offsetof(Ctx, x23) == 32, "Context: x23 moved");
static_assert(offsetof(Ctx, x25) == 48, "Context: x25 moved");
static_assert(offsetof(Ctx, x27) == 64, "Context: x27 moved");
static_assert(offsetof(Ctx, fp) == 80, "Context: fp moved");
static_assert(offsetof(Ctx, lr) == 88, "Context: lr moved");
static_assert(offsetof(Ctx, sp) == 96, "Context: sp moved");
static_assert(offsetof(Ctx, d8) == 104, "Context: d8 moved");
static_assert(offsetof(Ctx, d10) == 120, "Context: d10 moved");
static_assert(offsetof(Ctx, d12) == 136, "Context: d12 moved");
static_assert(offsetof(Ctx, d14) == 152, "Context: d14 moved");
static_assert(sizeof(Ctx) == 168, "Context: size changed");
#else
static_assert(offsetof(Ctx, rbx) == 0, "Context: rbx moved");
static_assert(offsetof(Ctx, r12) == 16, "Context: r12 moved");
static_assert(offsetof(Ctx, r15) == 40, "Context: r15 moved");
static_assert(offsetof(Ctx, rsp) == 48, "Context: rsp moved");
static_assert(offsetof(Ctx, rip) == 56, "Context: rip moved");
static_assert(offsetof(Ctx, mxcsr) == 64, "Context: mxcsr moved");
static_assert(offsetof(Ctx, x87_cw) == 68, "Context: x87_cw moved");
static_assert(sizeof(Ctx) == 72, "Context: size changed");
#endif

}  // namespace

extern "C" {

/// Saves the caller's context in *from and resumes *to.
/// Returns when someone switches back to *from.
void rex_fiber_swap(Ctx* from, Ctx* to);

#if defined(REX_FIBER_ASM_AARCH64)
/// First step of a new fiber. It zeroes fp and lr to cut unwinding and jumps
/// (without bl, so lr is not dirtied again) to the C++ trampoline.
void rex_fiber_entry(void);
#endif

// rex_fiber_trampoline is declared in fiber.h, so it can be a friend of Fiber.
}

#if defined(REX_FIBER_ASM_AARCH64)
__asm__(
    ".text\n"
    ".balign 4\n"
    ".global rex_fiber_swap\n"
    ".hidden rex_fiber_swap\n"
    ".type rex_fiber_swap, %function\n"
    "rex_fiber_swap:\n"
    "    stp x19, x20, [x0, #0]\n"
    "    stp x21, x22, [x0, #16]\n"
    "    stp x23, x24, [x0, #32]\n"
    "    stp x25, x26, [x0, #48]\n"
    "    stp x27, x28, [x0, #64]\n"
    "    stp x29, x30, [x0, #80]\n"
    "    mov x2, sp\n"
    "    str x2, [x0, #96]\n"
    "    stp d8,  d9,  [x0, #104]\n"
    "    stp d10, d11, [x0, #120]\n"
    "    stp d12, d13, [x0, #136]\n"
    "    stp d14, d15, [x0, #152]\n"
    "\n"
    "    ldp x19, x20, [x1, #0]\n"
    "    ldp x21, x22, [x1, #16]\n"
    "    ldp x23, x24, [x1, #32]\n"
    "    ldp x25, x26, [x1, #48]\n"
    "    ldp x27, x28, [x1, #64]\n"
    "    ldp x29, x30, [x1, #80]\n"
    "    ldr x2, [x1, #96]\n"
    "    mov sp, x2\n"
    "    ldp d8,  d9,  [x1, #104]\n"
    "    ldp d10, d11, [x1, #120]\n"
    "    ldp d12, d13, [x1, #136]\n"
    "    ldp d14, d15, [x1, #152]\n"
    "    ret\n"
    ".size rex_fiber_swap, .-rex_fiber_swap\n"
    "\n"
    ".balign 4\n"
    ".global rex_fiber_entry\n"
    ".hidden rex_fiber_entry\n"
    ".type rex_fiber_entry, %function\n"
    "rex_fiber_entry:\n"
    "    mov x29, #0\n"
    "    mov x30, #0\n"
    "    b   rex_fiber_trampoline\n"
    ".size rex_fiber_entry, .-rex_fiber_entry\n");
#else
// System V x86-64: rdi = from, rsi = to. The saved rsp is the caller's after the return (rsp + 8) and rip its return
// address, so resuming is a stack switch and a jump. A new fiber resumes straight into rex_fiber_trampoline with a
// zero return address on its stack (unwinding stops there) and rsp = 8 mod 16, as after a call.
__asm__(
    ".text\n"
    ".p2align 4\n"
    ".globl rex_fiber_swap\n"
    ".hidden rex_fiber_swap\n"
    ".type rex_fiber_swap, @function\n"
    "rex_fiber_swap:\n"
    "    movq %rbx, 0(%rdi)\n"
    "    movq %rbp, 8(%rdi)\n"
    "    movq %r12, 16(%rdi)\n"
    "    movq %r13, 24(%rdi)\n"
    "    movq %r14, 32(%rdi)\n"
    "    movq %r15, 40(%rdi)\n"
    "    leaq 8(%rsp), %rax\n"
    "    movq %rax, 48(%rdi)\n"
    "    movq (%rsp), %rax\n"
    "    movq %rax, 56(%rdi)\n"
    "    stmxcsr 64(%rdi)\n"
    "    fnstcw 68(%rdi)\n"
    "    movq 0(%rsi), %rbx\n"
    "    movq 8(%rsi), %rbp\n"
    "    movq 16(%rsi), %r12\n"
    "    movq 24(%rsi), %r13\n"
    "    movq 32(%rsi), %r14\n"
    "    movq 40(%rsi), %r15\n"
    "    ldmxcsr 64(%rsi)\n"
    "    fldcw 68(%rsi)\n"
    "    movq 48(%rsi), %rsp\n"
    "    jmpq *56(%rsi)\n"
    ".size rex_fiber_swap, .-rex_fiber_swap\n");
#endif

namespace rex::thread {

thread_local Fiber* Fiber::tls_current_ = nullptr;

Fiber* Fiber::ConvertCurrentThread() {
  auto* f = new Fiber();
  // Nothing to capture: the thread's context is saved by itself the first
  // time SwitchTo is called from it.
  f->is_thread_fiber_ = true;
  tls_current_ = f;
  return f;
}

Fiber* Fiber::Create(size_t stack_size, void (*entry)(void*), void* arg) {
  auto* f = new Fiber();
  f->entry_ = entry;
  f->arg_ = arg;
  f->stack_.resize(stack_size);

  auto top = reinterpret_cast<uintptr_t>(f->stack_.data()) + f->stack_.size();
  top &= ~uintptr_t(15);
  top -= 16;
#if defined(REX_FIBER_ASM_AARCH64)
  // AAPCS64 requires sp aligned to 16 on function entry. Another 16 bytes are
  // left free below the top as a cushion.
  f->context_.sp = top;
  f->context_.lr = reinterpret_cast<uintptr_t>(&rex_fiber_entry);
  f->context_.fp = 0;
#else
  // A zero return address where a call would have put one: rsp = 8 mod 16 at the trampoline's entry.
  top -= 8;
  *reinterpret_cast<uint64_t*>(top) = 0;
  f->context_.rsp = top;
  f->context_.rip = reinterpret_cast<uintptr_t>(&rex_fiber_trampoline);
  f->context_.rbp = 0;
  f->context_.mxcsr = 0x1F80;   // the default: round to nearest, every exception masked
  f->context_.x87_cw = 0x037F;  // the default x87 control word
#endif
  return f;
}

void Fiber::SwitchTo(Fiber* target) {
  Fiber* from = tls_current_;
  tls_current_ = target;
  rex_fiber_swap(&from->context_, &target->context_);
}

void Fiber::Destroy() {
  if (is_thread_fiber_) {
    tls_current_ = nullptr;
  } else {
    assert(this != tls_current_ && "Destroy on the fiber that is running");
  }
  delete this;
}

}  // namespace rex::thread

extern "C" [[noreturn]] void rex_fiber_trampoline(void) {
  // SwitchTo set tls_current_ before jumping here, just as the POSIX backend
  // does with its Trampoline.
  rex::thread::Fiber* f = rex::thread::Fiber::Current();
  f->entry_(f->arg_);
  // entry_ must not return: there is no context to go back to, this fiber's
  // stack ends here.
  assert(false && "the entry function of a fiber has returned");
  std::abort();
}

#endif  // REX_FIBER_ASM_AARCH64 || REX_FIBER_ASM_X86_64
