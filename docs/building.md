# Building mk9-nx

How to build and run the PC version from your own copy of the game. Windows is the main PC platform (the guide's
toolchain); Linux works too (section "Linux"). Nothing from the game is in this repository: you extract your disc,
translate its code and, for the native renderer, use a shader package made from your copy.

## What you need (Windows 10/11)

- **Your own disc image** of Mortal Kombat Komplete Edition for Xbox 360 (title 575207FD, `default.xex` version
  0.0.0.8; ~7.8 GB).
- **Visual Studio 2022 Build Tools** with the *Desktop development with C++* workload (MSVC libraries, Windows SDK;
  CMake and Ninja come with it). <https://visualstudio.microsoft.com/visual-cpp-build-tools/>
- **LLVM clang 20** (the SDK needs clang): the Windows x64 archive or installer from
  <https://github.com/llvm/llvm-project/releases> (e.g. `clang+llvm-20.1.8-x86_64-pc-windows-msvc.tar.xz`).
  Put it in a folder `_tools\llvm` **next to** the `mk9-nx` folder (so `..\_tools\llvm\bin\clang++.exe`), or point
  `$env:SA2_LLVM` at it.
- **Python 3** and **Git** on the PATH.
- About **30 GB** free: 8 GB for the extracted game, the rest for the build.
- A GPU with a current **Vulkan** driver (any NVIDIA/AMD/Intel card from the last ten years).

Run every command from **PowerShell** in the `mk9-nx` folder. Build commands go through `tools\win\run.ps1`, which
loads the compiler environment and keeps the whole output in a log (`out\*.log`).

## Steps

```powershell
# 0. Allow the scripts in this window (once per window)
Set-ExecutionPolicy -Scope Process Bypass

# 1. The SDK's third-party sources (~19,000 files from the ReXGlue SDK release, needs Git; 2-5 minutes)
python tools\fetch_thirdparty.py

# 2. Extract your disc (only reads the .iso; ~8 GB, a few minutes)
python tools\extract_iso.py "D:\path\to\Mortal Kombat Komplete Edition.iso" -o assets\game_root

# 3. Build the code generator (10-20 minutes the first time)
tools\win\run.ps1 out\host_configure.log "cmake -S sdk -B out/host -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_FLAGS=-march=x86-64-v2 -DCMAKE_CXX_FLAGS=-march=x86-64-v2"
tools\win\run.ps1 out\host_build.log "cmake --build out/host --target rexglue"

# 4. Translate the game's code to C++ (about 2 minutes; writes app\generated, 157 MB)
tools\codegen.ps1

# 5. glslangValidator, for the native renderer's own shaders (a few minutes)
tools\win\build_glslang.ps1

# 6. Build the game (20-40 minutes the first time: ~160 MB of generated C++)
tools\win\run.ps1 out\pc_configure.log "cmake --preset win-pc -S app"
tools\win\run.ps1 out\pc_build.log "cmake --build out/pc"
```

The result is `out\pc\mk9.exe`, with `mk9.toml` (settings) next to it.

**7. The shader package** for the native renderer: copy `sa2_shaders.mesp` and `sa2_shaders.mesp.idx` (made from
your copy of the game, see "Making the shader package") into `out\pc\`.

## Playing

```powershell
tools\win\play.ps1            # native Vulkan renderer, window, sound
tools\win\play.ps1 -Emulated  # ReXGlue's emulated GPU instead (slower; the reference image)
```

A controller (Xbox / XInput or any SDL-supported pad) works as player 1. The keyboard works too (`play.ps1` turns on
the SDK's keyboard driver, `mnk_mode = true`; click the window first):

| Key | Pad |
|---|---|
| Enter (or X) | Start (menus, skip movies) |
| Space (or ;) | A (confirm) |
| Backspace (or ') | B (back) |
| L | X |
| P | Y |
| 3 | RB |
| E (or O) | RT |
| W A S D | left stick |
| Shift + arrows | d-pad |
| Tab (or Z) | Back |

The attacks follow the game's own controller layout (see its Options menu).

When you close the game, `play.ps1` prints the frame-rate lines of the log (`[fps] ... fps over 5.0 s`, every 5
seconds). The full log is in `out\pc\logs\`.

`mk9.toml` starts muted and minimized for automated tests; `play.ps1` overrides both. To play without the script,
set `audio_mute = false`, `window_start_minimized = false` and `sa2_renderer_native = true` in `out\pc\mk9.toml`.

The Windows build itself is not tested yet for MK9 (usf4-nx's was, with the same scripts); the Linux build is
(section "Linux").

## Automated tests

```powershell
# 45 s muted and minimized, then the end of the log and the [fps] lines
tools\win\boot_test.ps1
# native renderer, snapshots at 10/20/30 s (out\pc\captures\snap_<s>s.ppm), scripted gamepad
tools\win\boot_test.ps1 -Native -Seconds 60 -Snapshots "10,20,30" -Script "20 START;26 START"
```

The scripted gamepad (`mk9_input_script`, `mk9_input_script_file`): events `<seconds> <BUTTON[+BUTTON]> [hold]`
separated by `;` or one per line, buttons `A B X Y START BACK LB RB LT RT UP DOWN LEFT RIGHT LS RS LS_UP ...`
(`app/src/mk9_script_input.cpp`).

## Making the shader package

The package holds the game's shaders translated ahead of time (XenosRecomp to HLSL, DXC to SPIR-V). MK9's shaders
are almost all in its Unreal packages, so the package is made from (docs/mk9-notes.md, "Shaders from the game files"):

1. **The game files:** `shaders/tools/build_extra_tools.sh ue3_shader_scan` (needs `XXHASH_DIR=sdk/thirdparty/xxHash`
   and `FMT_DIR=sdk/thirdparty/fmt/include`), then `out/tools/ue3_shader_scan out/ue3scan assets/game_root/Asset/*.xxx`
   (about a minute: ~19,000 containers).
2. **A run with `mk9_dump_shaders = true`** (boot, menus, a fight): every container the game parses goes to
   `out/pc/shaders/`. Optional: the scan already has their microcode.
3. **Containers Direct3D rewrites when it binds them, and Direct3D's own shaders:** run with
   `sa2_shader_misses = misses`; keep `misses/missing` (rewritten containers) and wrap what `misses/discovery` has:
   `python3 tools/wrap_discovered.py --raw <discovery folders> --containers <the folders above> --out <a NEW folder>`
   (it empties its output folder first: one folder per round). Repeat until the log says
   `unidentified loads: VS by address 0, PS by address 0, immediate 0`.

Then `SHADER_SPIRV_CACHE=out/shader_cache tools/build_shader_library.sh <all the folders>` writes
`out/shaders/sa2_shaders.mesp` + `.idx` (the cache keeps compiled SPIR-V by container hash, so later rounds only
translate what is new). The 2026-10-20 package has 19,071 shaders (777 MB; the index, 33 MB, is what stays in memory).

The file names keep sa2-nx's (`sa2_shaders.mesp`, `sa2_*` settings) so fixes can be taken over from it.

## Linux

mk9-lauta's native Linux build (2026-11-13): the same game code (`app/generated`, platform independent C++) and the
same shaders (the Windows build's SPIR-V, `tools/renut_linux_shader_cache.py`), built with clang 20 (the Windows build's
major version) against the SDK's Linux layer (SDL3 for the window, input and audio; Vulkan through plume's Xlib
surface, so SDL runs on X11 or XWayland). Made from WSL2 (Ubuntu 24.04) on the Windows machine, or on any Linux box:

```bash
tools/linux/check_deps.sh            # the packages it needs (or tools/linux/local_deps.sh, unpacked without root)
tools/linux/build_linux.sh           # glslangValidator, configure out/linux, build (JOBS=4 by default)
tools/linux/make_release_linux.sh --tar   # out/release/mk9-lauta-v<version>-linux-x64.tar.gz (signed on Windows:
                                     # python tools/release/sign_release.py <the .tar.gz>)
```

What the Linux build does in its own way (the Windows code is unchanged; each place is an `#if` beside it):

- **Online and downloads**: libcurl, opened at run time (`app/src/online/curl_http.cpp`): HTTP, and the lobby's
  WebSocket over curl's TLS connection; the release's signature checked with micro-ecc, SHA-256 by the system's
  libcrypto (picohash where there is none), the Kratos port's .zip unpacked by miniz.
- **Windows of its own before the game's** (the first start's installer, the Kratos download): SDL windows drawn with
  Dear ImGui (`app/src/mk9_small_window.h`), SDL's file dialogs (the desktop's portal or zenity) and drop on the window.
- **The overlay (F1, F2, the online screens)**: an SDL event filter sees the window's events before the SDK, as the
  window procedure does on Windows; Renut's own Dear ImGui is hidden in the executable (`-fvisibility=hidden`), so the
  SDK's shared library keeps its copy, as its DLL does on Windows.
- **Guest memory gone under the renderer, crashes**: the renderer's guarded reads go through the SDK's fault handler
  (`renut_engine/gpu/guest/guarded_read.h`), and a fault nobody takes is logged with the thread's stack in
  `logs/crash_<date>.txt` (`mk9_crash_log.cpp`).
- **Determinism with Windows**: the SDK lists folders in NTFS's order on Linux (`sdk/src/core/filesystem_posix.cpp`),
  so the game enumerates its DLC and saves as on Windows; a match between the two runs the same frames.

The older notes of the inherited Linux test path: `tools/linux/boot_test.sh` runs the game on Xvfb (muted, for a fixed
time, snapshots), `tools/linux/compare_hashes.py` compares two runs' state hashes.

### Memory and threads: the sanitizers

Two errors that a normal run hides and a player's machine shows: memory used out of its place or after it was freed, and
two threads on the same data with no order between them (an ARM phone's processor reorders what a PC's does not, so
those close the Android version and never the PC's). Clang's AddressSanitizer and ThreadSanitizer find them in the Linux
build, everywhere but in the game's translated code:

```bash
# once the Linux build is done; from Windows, as root (it builds behind private mounts); ~10 minutes the first time
wsl.exe -u root -e bash tools/linux/build_sanitizer.sh <user> thread     # or: address -> out/linux_tsan, out/linux_asan
# a run of the game, with a script's presses (8 to 17 fps for threads: scripts by the clock, long ones for a fight)
tools/linux/sanitizer_run.sh thread -t 480 -s "120 300 470" -- --mk9_input_script_file=<script>
# a room of a local lobby, both sides with it (LOBBY: the lobby's server, tools/online's)
LOBBY=<lobby_server.py> tools/linux/sanitizer_room.sh thread 1000 <host script> <guest script>
# what it found, each pair of places once and with names; the pairs known to do no harm are only counted
python -X utf8 tools/linux/sanitizer_report.py out/linux_tsan/reports/<time> [--full 3] [--only text] [--all]
```

`tools/android/tls_test/run.sh` does the same with the Android build's own HTTPS (curl over Mbed TLS), which no other
version uses.

## macOS (Apple silicon)

A native arm64 build (2026-12): the same game code and the Linux build's POSIX paths (`#if defined(__APPLE__)` beside
them), Vulkan through MoltenVK 1.4.1 (built with the SDK), SDL3 for the window, input and audio. Tested on an M5 Mac
with macOS 27, Apple clang 21, CMake and Ninja from Homebrew. Notes, measurements and what is still open:
`docs/macos-port-plan.md`.

```bash
python3 tools/fetch_thirdparty.py         # the SDK's third-party sources, as on Windows
python3 tools/fetch_dxc.py                # DXC for macOS (renderbag/dxc-bin, pinned and hash-checked)
python3 -m venv out/pyenv && out/pyenv/bin/pip install xxhash
python3 tools/extract_iso.py <your iso> -o assets/game_root

# the code generator (and the SDK's runtime, MoltenVK and the Vulkan loader)
cmake -S sdk -B out/mac-host -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_C_FLAGS=-mcpu=apple-m1 -DCMAKE_CXX_FLAGS=-mcpu=apple-m1 \
  -DREXGLUE_VERSION_OVERRIDE=1.0.4 -DREXGLUE_ENABLE_TRACY=OFF -DREXGLUE_BUILD_TESTS=OFF
cmake --build out/mac-host
REXGLUE_DUMP_IMAGE=$PWD/out/default_image.bin REXGLUE=$PWD/sdk/out/mac-arm64/rexglue tools/codegen.sh
git checkout app/mk9_manifest.toml        # the generator writes its own version into it

# glslangValidator, for the native renderer's own shaders
cmake -S sdk/thirdparty/glslang -B out/glslang-mac -G Ninja -DCMAKE_BUILD_TYPE=Release -DENABLE_OPT=OFF \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build out/glslang-mac --target glslang-standalone

# the executable's shaders (the game files' are added by the runs, below)
out/pyenv/bin/python tools/sa2_dump_shaders.py --image out/default_image.bin --assets assets/game_root \
  --out out/renut_shader_dump

# the game (out/mac; the first build takes 30-60 minutes)
cmake -S app --preset mac-pc -DPython3_EXECUTABLE=$PWD/out/pyenv/bin/python \
  -DRENUT_ASSETS_DIR=$PWD/assets/game_root -DRENUT_SHADER_DUMP_DIR=$PWD/out/renut_shader_dump
cmake --build out/mac
```

Run it from `out/mac` with the Vulkan loader beside it:
`DYLD_LIBRARY_PATH=$PWD/vulkan/lib ./mk9 --audio_output=stereo` (stereo for a MacBook's speakers, which SDL reports
as 6 channels). Shaders the build lacks are captured while playing (`out/mac/shader_capture`) and compiled in by the
next build, as on the other platforms.

The player's app: `tools/release/make_release_macos.sh --zip` makes `MK9 by Lauta.app` and its .zip from `out/mac`
(no game files: the first start's installer asks for the player's ISO, as on Windows and Linux). The game keeps its
files beside its program, so the app's launcher copies the program into `~/Library/Application Support/MK9 by Lauta`
and runs it there. The .tar.gz it also makes is the in-game updater's package (`-macos-arm64.tar.gz`).

What the macOS build does in its own way (the Windows and Linux code is unchanged):

- **MoltenVK**: the renderer points the Vulkan loader at the MoltenVK manifest the build stages
  (`vulkan/share/vulkan/icd.d`), and the first start's GPU probe asks for portability drivers, so it finds the GPU.
  Two MoltenVK 1.4.1 bugs are worked around in the app: `vkCmdClearAttachments` overwrites descriptor set 0's Metal
  buffer without marking it (plume binds set 0 again after a clear), and a remade swapchain can leave the
  CAMetalLayer at 1x1 (the renderer sets its size back and checks it before and after acquiring). A hidden window
  (another Space, a locked screen) gets no presents until it shows again.
- **Timers**: macOS lets plain sleeps fire late (timer coalescing), so the SDK's `rex::thread::Sleep` waits on a kqueue
  timer with `NOTE_CRITICAL`; the frame pacer and the audio pump use it. Without it a slower Mac misses refreshes.
- **Audio**: `audio_sdl_pump` is on by default (Core Audio asks for large buffers, which handed the game its audio
  frames in bursts and garbled the music), and its queue grows by a frame when the device runs dry, up to 12.
- **Guest memory**: macOS arm64 keeps the guest's 0x1000 offset above 0xE0000000, as Windows does, so host code
  reading guest memory there goes through `rex::memory::GuestPtr` / `TranslateVirtual`.
- **Determinism with Windows and Linux**: folders are listed in NTFS's order, as on Linux: APFS lists them by a hash of
  the names, and the game would load its DLC and saves in another order than the PC it plays against.
- **Online**: libjuice and miniz as on Linux, the system's libcurl (`/usr/lib/libcurl.4.dylib`). Two copies on one Mac
  play a fight with rollback and no desync (`tools/online/pair_test_mac.sh`); a match against a Windows or Linux PC
  has not been tested yet.

## Switch

Built on Linux in devkitPro's Docker image, with the repository mounted at the same path. The Switch NRO draws with
deko3d (Renut's deko3d back end, no Vulkan driver): the game's shaders go into it as GLSL, and the console compiles
the variants it needs with uam. To spare a first session those compiles, the build also makes the DKSH cache from the
repository's pipeline list (`shaders/deko3d_pipeline_list.xz`: the shader hashes and render state of every pipeline
the project's test runs used, no game code or data).

**1. Host tools:** the PC build above (its `renut_xenos_recomp` target), `bash tools/deko3d_build_tools.sh`
(SPIRV-Cross and uam in `out/deko3d_tools`) and glslangValidator for devkitPro:

```sh
D=$PWD; R=$PWD
docker run --rm -v $D:$D -w $R devkitpro/devkita64 bash -c "cmake -S sdk/thirdparty/glslang -B out/glslang-dkp -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF -DENABLE_HLSL=OFF && ninja -C out/glslang-dkp glslangValidator"
```

**2. The shaders:** the game's shader containers in `out/renut_shader_dump` (the disc scan of "Making the shader
package" plus Direct3D's own: `python3 tools/sa2_dump_shaders.py --image out/default_image.bin --assets
assets/game_root --out out/renut_shader_dump`; docs/mk9-renut-census.md), then

```sh
tools/linux/deko3d_chain.sh    # SPIR-V, GLSL, the GLSL passes, the package for the NRO, the DKSH cache (~1.5 min on 8 cores)
```

**3. The NRO** (`-v /:/host:ro`: the host's tools, DXC and uam, run inside the container through `tools/linux/hostrun.sh`; LTO, as released; a tree with `-DMK9_SWITCH_LTO=OFF` builds much faster for tests). The Mesa Horizon
SDK (nfsmw-nx's Mesa 26.2.2, `libvulkan.a` repacked, docs/mk9-notes.md "Stage 5") is still needed for headers:

```sh
python3 tools/switch/repack_archive.py <sdk>/lib/libvulkan.a <copy of the sdk>/lib/libvulkan.a --ar aarch64-none-elf-ar
docker run --rm -v /:/host:ro -v $D:$D -w $R -e DEVKITPRO=/opt/devkitpro devkitpro/devkita64 bash -c "cmake -S app -B out/nx-dk-lto -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=$R/tools/switch/cmake/switch-devkitA64.cmake \
  -DREXGLUE_SWITCH_NO_NVK=ON -DREXGLUE_SWITCH_NVK_SDK=<copy of the sdk> \
  -DSA2_GLSLANG_VALIDATOR=$R/out/glslang-dkp/StandAlone/glslangValidator -DDEVKITPRO=/opt/devkitpro -DMK9_SWITCH_LTO=ON \
  -DBANJO_DEKO3D_SPIRV_CROSS=$R/out/deko3d_tools/bin/spirv-cross -DBANJO_DEKO3D_UAM=$R/out/deko3d_tools/bin/uam \
  && cmake --build out/nx-dk-lto -j 6"
tools/linux/package_switch.sh          # out/nx/sdcard/switch/mk9-nx and out/nx/mk9-nx-switch.zip
```

On the SD card: `sdmc:/switch/mk9-nx/` with `mk9-nx.nro` (the build's `mk9.nro`, named after its folder so the
Homebrew Menu shows the folder as the game), `deko3d_shaders.bin` and `pipeline_list.bin` (the package
lays them out), and your extracted disc as `sdmc:/switch/mk9-nx/game_root/` (without `$SystemUpdate`; ~7.3 GB, no
file over 4 GB, so FAT32 cards work). Launch through a title takeover (hold R while starting a game) or a forwarder
with full memory. The game adds what it compiles itself to both files; a cache made for another GLSL package is not
used (its keys are the variants' text).

**A release build** (one that can be distributed) carries no game shader: `python3 tools/renut_release_shaders.py`
writes `app/out/renut_switch_release` (Renut's shader table without SPIR-V), and a tree configured with
`-DSA2_RENUT_RELEASE_SHADERS=ON` (otherwise as above; `out/nx-release`) builds against it. The NRO then reads every
game shader from `deko3d_glsl.bin` beside it, which the installer page
([mk9-nx-installer](https://github.com/Thorhax/mk9-nx-installer)) makes from the player's own disc, and reads its
frames from the SD card as it needs them. The page's shader recipe comes from
`out/tools/ue3_shader_locate assets/game_root assets/game_root/Asset/*.xxx` (`shaders/tools/ue3_shader_locate.cpp`,
built with `g++ -O2 -std=c++17 -Isdk/thirdparty/xxHash`) and `tools/installer_recipe_mk9.py`; the installer's README
has the rest. Test the release NRO with the page's own package (its Node scripts make it) and nothing else beside it.

**Updating the list** (developers): the console's `pipeline_list.bin` grows with every run. After new modes or stages
have been played: `xz -9e -c pipeline_list.bin > shaders/deko3d_pipeline_list.xz`.
