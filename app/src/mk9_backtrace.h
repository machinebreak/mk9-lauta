// mk9-lauta (2026-12-15): backtrace() for the crash log and the online's host stacks. glibc has it in <execinfo.h>;
// Android's bionic only from API 33 (the app runs from API 29), so there the same is done with the NDK's unwinder.

#pragma once

#if defined(__ANDROID__) && __ANDROID_API__ < 33

#include <cstdint>

#include <unwind.h>

namespace mk9::bt_detail {

struct State {
  void** frames;
  int max;
  int count;
};

inline _Unwind_Reason_Code Step(struct _Unwind_Context* context, void* arg) {
  auto* state = static_cast<State*>(arg);
  const uintptr_t pc = _Unwind_GetIP(context);
  if (pc) {
    if (state->count >= state->max) {
      return _URC_END_OF_STACK;
    }
    state->frames[state->count++] = reinterpret_cast<void*>(pc);
  }
  return _URC_NO_REASON;
}

}  // namespace mk9::bt_detail

// The return addresses of the calling thread's frames, newest first, as glibc's backtrace().
static inline int backtrace(void** frames, int max) {
  mk9::bt_detail::State state{frames, max, 0};
  _Unwind_Backtrace(mk9::bt_detail::Step, &state);
  return state.count;
}

#else

#include <execinfo.h>

#endif
