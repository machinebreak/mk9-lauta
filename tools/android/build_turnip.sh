#!/usr/bin/env bash
# mk9-lauta (2026-12-16): Mesa's Turnip (the open Vulkan driver of Adreno 6xx/7xx GPUs) for the Android build, the
# app/android/prebuilt/arm64-v8a/libvulkan_freedreno.so the APK carries. The game loads it through libadrenotools
# (app/thirdparty/libadrenotools) on an Adreno whose own driver lacks what the renderer needs (a Vulkan 1.1 driver
# without buffer device addresses, as phones of 2019-2021 ship): docs/android/building.md, "Turnip".
#
# Run in WSL (Ubuntu 24.04) or on any Linux box:
#   tools/android/build_turnip.sh [mesa version, default 26.3.2]
# Needs: the Android NDK r29 for Linux (~/android-ndk-r29: dl.google.com/android/repository/android-ndk-r29-linux.zip,
# sha1 87e2bb7e9be5d6a1c6cdf5ec40dd4e0c6d07c30b), meson >= 1.6 and mako (pip3 install --user meson mako), bison and
# flex (apt, or tools/linux/local_deps.sh bison flex libfl-dev m4), glslang >= 12.2 (glslangValidator on PATH: Mesa
# compiles its own shaders with it; KhronosGroup/glslang 15.1.0 builds in a minute), gpg (the tarball's signature).
set -euo pipefail
REPO=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
VERSION=${1:-26.3.2}
WORK=${WORK:-$HOME/turnip}
NDK=${NDK:-$HOME/android-ndk-r29}/toolchains/llvm/prebuilt/linux-x86_64
export PATH="$WORK/bin:$HOME/.local/bin:$HOME/mk9-deps/root/usr/bin:$PATH"
[ -d "$HOME/mk9-deps/root/usr/share/bison" ] && export BISON_PKGDATADIR="$HOME/mk9-deps/root/usr/share/bison" \
  M4="$HOME/mk9-deps/root/usr/bin/m4"
mkdir -p "$WORK" && cd "$WORK"

# the release, its signature checked (Mesa's release managers sign them; 26.3.2: Dylan Baker,
# 71C4B75620BC75708B4BDB254C95FAAB3EB073EC)
if [ ! -d "mesa-$VERSION" ]; then
  curl -fsSL -O "https://archive.mesa3d.org/mesa-$VERSION.tar.xz"
  curl -fsSL -O "https://archive.mesa3d.org/mesa-$VERSION.tar.xz.sig"
  gpg --verify "mesa-$VERSION.tar.xz.sig" "mesa-$VERSION.tar.xz"
  tar -xJf "mesa-$VERSION.tar.xz"
fi

cat > android-aarch64.ini <<EOF
[binaries]
ar = '$NDK/bin/llvm-ar'
c = ['$NDK/bin/aarch64-linux-android29-clang']
cpp = ['$NDK/bin/aarch64-linux-android29-clang++', '-fno-exceptions', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '-static-libstdc++']
c_ld = 'lld'
cpp_ld = 'lld'
strip = '$NDK/bin/llvm-strip'
pkg-config = ['env', 'PKG_CONFIG_LIBDIR=/nonexistent', '/usr/bin/pkg-config']

[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8'
endian = 'little'
EOF

# Turnip only, for KGSL (Qualcomm's kernel driver, the one phones have), with Android's stubs: no OpenGL, no LLVM.
# clang 21 refuses C++11 narrowing in initializer lists that Mesa's freedreno code has.
rm -rf build-turnip
(cd "mesa-$VERSION" && meson setup ../build-turnip --cross-file ../android-aarch64.ini -Dbuildtype=release \
  -Dplatforms=android -Dplatform-sdk-version=29 -Dandroid-stub=true -Dgallium-drivers= -Dvulkan-drivers=freedreno \
  -Dfreedreno-kmds=kgsl -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Degl=disabled -Dglx=disabled \
  -Dllvm=disabled -Dxmlconfig=disabled -Dvalgrind=disabled -Dlibunwind=disabled -Dzstd=disabled -Dexpat=disabled \
  -Dstrip=true -Dcpp_args=-Wno-c++11-narrowing)
ninja -C build-turnip

out="$REPO/app/android/prebuilt/arm64-v8a"
mkdir -p "$out"
"$NDK/bin/llvm-strip" --strip-all -o "$out/libvulkan_freedreno.so" build-turnip/src/freedreno/vulkan/libvulkan_freedreno.so
echo "Mesa $VERSION Turnip: $out/libvulkan_freedreno.so ($(stat -c %s "$out/libvulkan_freedreno.so") bytes)"
sha256sum "$out/libvulkan_freedreno.so"
