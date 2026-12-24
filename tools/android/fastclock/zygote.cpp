// mk9-lauta (2026-12-22): stands in for the emulator's app_process64 (emulator.ps1 mounts it there): the same program,
// with the fast clock (fastclock.cpp) in front of libc. Every app is forked from it.

#include <cstdlib>
#include <unistd.h>

int main(int, char** argv) {
  setenv("LD_PRELOAD", "/data/local/tmp/libfastclock.so", 1);
  execv("/system/bin/uncrypt", argv);  // where the real one is mounted (the linker's rules go by the path)
  return 127;
}
