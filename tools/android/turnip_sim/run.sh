#!/usr/bin/env bash
# mk9-lauta (2026-12-26): the GPU's test on Turnip as each Adreno, without one (build.sh). Nothing is executed, so every
# picture is wrong: what counts is NOT MADE and ENDED THE PROCESS.
#   tools/android/turnip_sim/run.sh [gpu...]        (default: the phones' ones Mesa's make-believe kernel knows)
# Needs the Linux build (tools/linux/build_linux.sh). Reports: out/turnip_sim/<gpu>.txt, .log
set -uo pipefail
ulimit -c 1
root="$(cd "$(dirname "$0")/../../.." && pwd)"
run="${RUN:-$root/out/linux}"
sim="${SIM:-$HOME/turnip/build-sim}"
shim=$(find "$sim" -name 'libfreedreno_noop_drm_shim.so' | head -1)
icd=$(find "$sim" -name 'freedreno_devenv_icd*.json' | head -1)
[ -n "$shim" ] && [ -n "$icd" ] || { echo "no Turnip in $sim (build.sh)" >&2; exit 2; }
gpus=("$@"); [ ${#gpus[@]} -gt 0 ] || gpus=(610 618 630 650 660 710 720 730 735 740 750)
out="$root/out/turnip_sim"; mkdir -p "$out"
disp=99
while [ -e "/tmp/.X11-unix/X$disp" ] || [ -e "/tmp/.X$disp-lock" ]; do disp=$((disp + 1)); done
Xvfb ":$disp" -screen 0 1280x720x24 -nolisten tcp > /dev/null 2>&1 &
trap 'kill $! 2>/dev/null' EXIT
for _ in $(seq 50); do [ -e "/tmp/.X11-unix/X$disp" ] && break; sleep 0.1; done
export DISPLAY=":$disp" REX_MK9_LOBBY_URL=off REX_MK9_DISCORD_PRESENCE=false REX_AUDIO_MUTE=true
export LD_LIBRARY_PATH="$root/sdk/out/linux-amd64" MESA_VK_WSI_HEADLESS_SWAPCHAIN=true MESA_SHADER_CACHE_DISABLE=true
one() {
  local gpu=$1 name="$out/$1"
  # its own folder, so that several run at once: the program's logs go beside it
  local home; home=$(mktemp -d "/tmp/turnip_sim_$gpu.XXXX")
  mkdir -p "$home/logs"
  ln -s "$run/mk9" "$home/mk9"
  ( cd "$home" && FD_GPU_ID=$gpu LD_PRELOAD="$shim" VK_DRIVER_FILES="$icd" VK_ICD_FILENAMES="$icd" \
      TU_DEBUG=${TU_DEBUG:-push_consts_per_stage} timeout "${LIMIT:-600}" "$run/mk9" --mk9_gpu_test=auto \
      --renut_pipeline_list="$root/out/pc/pipeline_list_phone.bin" --log_file="$name.log" \
      --mk9_update_check=false $OPTIONS $MORE > "$name.out" 2>&1 )
  echo "== Adreno $gpu: exit $?"
  grep -a "gpu test\] mk9-lauta" -A8 "$name.log" | tail -8 | cut -c1-200
  grep -a "NOT MADE\|ENDED THE\|LOST THE" "$name.log" | tail -5 | cut -c1-200
  rm -rf "$home"
}
# as the phones: the renderer's phone paths
OPTIONS="${OPTIONS:---renut_gpu_backend=vulkan --renut_vulkan_fetch_buffer=true --renut_finite_constants=true --renut_vulkan_number_safe=true
  --renut_present_own_list=true --renut_vulkan_slim_device=true --renut_vulkan_tile_passes=true
  --banjo_gpu_robustness_off=false --renut_vulkan_fit_shaders=true --renut_small_scales=true}"
MORE="${MORE:-}"
for gpu in "${gpus[@]}"; do
  rm -f "$out/$gpu.log"
  one "$gpu" &
  while [ "$(jobs -rp | wc -l)" -gt "${JOBS:-3}" ]; do wait -n; done
done
for pid in $(jobs -rp | tail -n +2); do wait "$pid"; done
