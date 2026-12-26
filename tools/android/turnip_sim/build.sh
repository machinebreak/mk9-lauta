#!/usr/bin/env bash
# mk9-lauta (2026-12-26): Mesa's Turnip for this PC, over Mesa's own make-believe kernel driver (drm-shim): every Adreno
# from 610 to 750 without the phone. It is the very compiler and the very command writer of the APK's driver
# (build_turnip.sh, the same version); nothing is executed, so no picture comes out: what it says is which pipelines the
# driver cannot make, and what closes it. run.sh plays the GPU's test on it (docs/android/gpus.md).
#
# Run in WSL (Ubuntu 24.04) or on any Linux box, after build_turnip.sh (it unpacks Mesa):
#   tools/android/turnip_sim/build.sh [mesa version, default 26.3.2]
# Needs what build_turnip.sh needs, and the X11 headers (apt, or tools/linux/local_deps.sh libxcb-dri3-dev
# libxcb-present-dev libxcb-sync-dev libxcb-xfixes0-dev libxshmfence-dev libxcb-randr0-dev libx11-xcb-dev).
set -euo pipefail
VERSION=${1:-26.3.2}
WORK=${WORK:-$HOME/turnip}
export PATH="$WORK/bin:$HOME/.local/bin:$HOME/mk9-deps/root/usr/bin:$PATH"
[ -d "$HOME/mk9-deps/root/usr/share/bison" ] && export BISON_PKGDATADIR="$HOME/mk9-deps/root/usr/share/bison" \
  M4="$HOME/mk9-deps/root/usr/bin/m4"
export PKG_CONFIG_PATH="$HOME/mk9-deps/pc:$HOME/mk9-deps/root/usr/share/pkgconfig:${PKG_CONFIG_PATH:-}"
cd "$WORK"
# its own copy: a window whose pictures go nowhere (MESA_VK_WSI_HEADLESS_SWAPCHAIN) needs no DRI3 of the X server
if [ ! -d "mesa-$VERSION-sim" ]; then
  cp -r "mesa-$VERSION" "mesa-$VERSION-sim"
  sed -i '/^x11_surface_get_support/,/^}/s/if (!wsi_device->sw) {/if (!wsi_device->sw \&\& !wsi_device->force_headless_swapchain) {/' \
    "mesa-$VERSION-sim/src/vulkan/wsi/wsi_common_x11.c"
  # and the make-believe kernel lacks the call that hands a window's image over: any file will do
  python3 - "mesa-$VERSION-sim/src/drm-shim/device.c" <<'PATCH'
import sys
s = open(sys.argv[1]).read()
s = s.replace("#include <stdio.h>", "#include <stdio.h>\n#include <unistd.h>", 1)
s = s.replace("ioctl_fn_t core_ioctls[] = {", """static int
drm_shim_ioctl_prime_handle_to_fd(int fd, unsigned long request, void *arg)
{
   struct drm_prime_handle *args = arg;
   args->fd = dup(1);
   return args->fd < 0 ? -EMFILE : 0;
}

ioctl_fn_t core_ioctls[] = {
   [_IOC_NR(DRM_IOCTL_PRIME_HANDLE_TO_FD)] = drm_shim_ioctl_prime_handle_to_fd,""", 1)
open(sys.argv[1], "w").write(s)
PATCH
fi
if [ ! -f build-sim/build.ninja ]; then
  (cd "mesa-$VERSION-sim" && meson setup ../build-sim -Dbuildtype=debugoptimized -Db_ndebug=false -Dplatforms=x11 \
    -Dgallium-drivers= -Dvulkan-drivers=freedreno -Dfreedreno-kmds=msm -Dtools=drm-shim -Dopengl=false \
    -Dgles1=disabled -Dgles2=disabled -Degl=disabled -Dglx=disabled -Dgbm=disabled -Dllvm=disabled \
    -Dxmlconfig=disabled -Dvalgrind=disabled -Dlibunwind=disabled -Dzstd=disabled -Dexpat=disabled \
    -Dc_args=-I/usr/include/xcb -Dcpp_args=-Wno-narrowing)
fi
[ "${2:-}" = setup ] || ninja -C build-sim ${JOBS:+-j "$JOBS"}
find build-sim -name '*.so' -newer build-sim/build.ninja | head
