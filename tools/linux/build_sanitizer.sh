#!/usr/bin/env bash
# mk9-lauta (2026-12-26): the Linux build with a sanitizer, for what a normal run does not show:
#   address  memory written or read out of its place, or after it was freed (AddressSanitizer): out/linux_asan
#   thread   two threads on the same data with no order between them (ThreadSanitizer): out/linux_tsan. An ARM phone's
#            processor reorders them; a PC's, and the Android emulator on it, hardly ever
# Everything has it but the game's translated code, whose objects are out/linux's: build that first
# (tools/linux/build_linux.sh). From WSL as root, for a mount of its own where out/linux is this folder (the commands
# carry its path, and with another one ninja would build that hour of code again). The SDK's libraries go to
# out/linux_?san/sdk the same way, and app/generated cannot be written meanwhile. About ten minutes.
#
#   wsl.exe -u root -e bash tools/linux/build_sanitizer.sh <user> address|thread [jobs]
#   tools/linux/sanitizer_run.sh address|thread ...
set -euo pipefail
REPO=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
user=${1:?the user that owns the build}
kind=${2:?address or thread}
jobs=${3:-6}
own="$REPO/out/linux_${kind:0:1}san"
if [ "${MK9_OWN_MOUNTS:-}" != 1 ]; then
  if [ ! -f "$own/build.ninja" ]; then
    mkdir -p "$own/sdk"
    cp -a "$REPO/sdk/out/linux-amd64/." "$own/sdk/"
    # the build's files only: not the logs, captures and data of the tests done there. (On Windows' disk WSL's cp drops
    # the dates' fractions of a second and ninja starts over: there, copy both folders with robocopy /E /COPY:DAT.)
    for entry in .ninja_deps .ninja_log CMakeCache.txt CMakeFiles builtin_config cmake_install.cmake generated-shaders \
        include plume renut_gpu rexglue-sdk build.ninja; do
      [ -e "$REPO/out/linux/$entry" ] && cp -a "$REPO/out/linux/$entry" "$own/"
    done
  fi
  MK9_OWN_MOUNTS=1 exec unshare -m bash "$0" "$user" "$kind" "$jobs"
fi
mount --bind "$own/sdk" "$REPO/sdk/out/linux-amd64"
mount --bind "$own" "$REPO/out/linux"
mount --bind "$REPO/app/generated" "$REPO/app/generated"
mount -o remount,bind,ro "$REPO/app/generated"
su "$user" -c "cd '$REPO' && CONF_EXTRA=-DMK9_SANITIZE=$kind tools/linux/build_linux.sh conf &&
  JOBS=$jobs TAIL=100000 tools/linux/build_linux.sh build"
