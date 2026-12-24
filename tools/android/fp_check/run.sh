#!/bin/bash
# Does the recompiled game compute the same on a phone's ARM as on a PC? (run in WSL, from the repository)
#
#   wsl -e bash tools/android/fp_check/run.sh [inputs per instruction and class, 400]
#
# 1. make_ops.py takes the C++ of every distinct instruction of the recompiled game (app/generated/default).
# 2. fp_check.cpp runs them all on the same registers; it is built with the game's own flags for this PC (clang) and
#    for arm64 (the NDK's clang, static), and the arm64 one runs in qemu-aarch64, whose floating point is ARM's bit by
#    bit (the Android emulator is no use for this: it translates ARM to x86 and may give x86's results).
# 3. compare.py lines up both results.
# It needs qemu-aarch64-static: from the package qemu-user-static, or in ~/armcheck/qemu.
set -e
cd "$(dirname "$0")/../../.."
N=${1:-400}
OUT=out/fp_check
NDK="${ANDROID_NDK_WIN:-../_tools/android-sdk/ndk/29.0.14206865}"
QEMU=$(command -v qemu-aarch64-static || echo ~/armcheck/qemu/qemu-aarch64-static)
mkdir -p $OUT
if [ ! -s $OUT/ops.inc ] || [ tools/android/fp_check/make_ops.py -nt $OUT/ops.inc ]; then
  python3 tools/android/fp_check/make_ops.py $OUT/ops.inc
fi
COUNT=$(grep -c '^OP(' $OUT/ops.inc)
FLAGS="-std=gnu++23 -O2 -DNDEBUG -ffp-contract=off -fno-strict-aliasing -DOP_COUNT=$COUNT -w -ftemplate-depth=4096
 -I$OUT -Isdk/include -Isdk/thirdparty/simde -Isdk/thirdparty/simde/simde -Isdk/thirdparty/fmt/include"
SRC=tools/android/fp_check/fp_check.cpp
clang++ $FLAGS -march=x86-64-v2 -msse4.1 $SRC -o $OUT/fp_check_x64 -lm &
"$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin/clang++.exe" --target=aarch64-linux-android29 $FLAGS -march=armv8-a \
  -moutline-atomics -static $SRC -o $OUT/fp_check_arm64 -lm &
wait %1
wait %2
$OUT/fp_check_x64 $N $OUT/x64.bin
time $QEMU $OUT/fp_check_arm64 $N $OUT/arm64.bin
QEMU=$QEMU python3 tools/android/fp_check/compare.py $OUT
