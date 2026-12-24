#!/bin/bash
# Do the recompiled game's functions, as each build compiled them, give the same on ARM as on x86? (run in WSL, from
# the repository, after building the Linux version and the arm64 APK)
#
#   wsl -e bash tools/android/fp_check/functions.sh [inputs per function, 8] [processes, 8] [first] [end]
#
# fn_check.cpp is linked with the objects of the recompiled game of out/linux and of out/android-arm64; the arm64 one
# runs in qemu-aarch64 (run.sh says why). functions.py lines up both results.
set -e
cd "$(dirname "$0")/../../.."
N=${1:-8}
P=${2:-8}
FIRST=${3:-0}
END=${4:-1000000}
OUT=out/fp_check
NDK="${ANDROID_NDK_WIN:-../_tools/android-sdk/ndk/29.0.14206865}"
QEMU=$(command -v qemu-aarch64-static || echo ~/armcheck/qemu/qemu-aarch64-static)
OBJ=CMakeFiles/mk9_recomp.dir/generated/default
FLAGS="-std=gnu++23 -O2 -DNDEBUG -ffp-contract=off -fno-strict-aliasing -w -Isdk/include -Isdk/thirdparty/simde
 -Isdk/thirdparty/simde/simde -Isdk/thirdparty/fmt/include"
SRC=tools/android/fp_check/fn_check.cpp
mkdir -p $OUT
ls out/linux/$OBJ/*.o | grep -v mk9_register > $OUT/linux.rsp
ls out/android-arm64/$OBJ/*.o | grep -v mk9_register > $OUT/arm64.rsp
# (static, and what the runtime would give left at address 0: a function that calls it faults and is left out)
clang++ $FLAGS -march=x86-64-v2 -msse4.1 -static -no-pie -fuse-ld=lld -Wl,--unresolved-symbols=ignore-all $SRC @$OUT/linux.rsp \
  -o $OUT/fn_check_x64 -lm -pthread &
"$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin/clang++.exe" --target=aarch64-linux-android29 $FLAGS -march=armv8-a \
  -moutline-atomics -static -Wl,--unresolved-symbols=ignore-all $SRC @$OUT/arm64.rsp -o $OUT/fn_check_arm64 -lm &
wait %1 || { echo "the x86 test did not link"; exit 1; }
wait %2 || { echo "the arm64 test did not link"; exit 1; }
COUNT=$($OUT/fn_check_x64 | awk '{print $1}')
[ $END -gt $COUNT ] && END=$COUNT
STEP=$(( (END - FIRST + P - 1) / P ))
rm -f $OUT/fn_x64_*.bin $OUT/fn_arm64_*.bin
for side in x64 arm64; do
  started=$(date +%s)
  for ((k = 0; k < P; ++k)); do
    a=$((FIRST + k * STEP)); b=$((a + STEP)); [ $b -gt $END ] && b=$END
    [ $a -ge $b ] && continue
    if [ $side = x64 ]; then
      MK9_TICKS=4 $OUT/fn_check_x64 run $a $b $N $OUT/fn_x64_$k.bin > $OUT/fn_x64_$k.txt &
    else
      MK9_TICKS=60 $QEMU $OUT/fn_check_arm64 run $a $b $N $OUT/fn_arm64_$k.bin $OUT/fn_x64_$k.bin > $OUT/fn_arm64_$k.txt &
    fi
  done
  wait
  cat $OUT/fn_${side}_*.txt
  echo "$side: $(( $(date +%s) - started )) s"
done
echo "$FIRST $END $N $P $STEP" > $OUT/fn_run.txt
QEMU=$QEMU python3 tools/android/fp_check/functions.py $OUT
