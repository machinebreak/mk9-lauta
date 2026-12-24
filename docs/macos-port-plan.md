# MK9 by Lauta on Apple silicon: port plan (draft, 2026-12-19)

Local planning notes for a macOS (Apple silicon) build of mk9-lauta, modelled on the GTA V Xbox 360 recomp's Mac
port (gtav-recomp: ReXGlue SDK + XenosRecomp + plume, the same stack). Not part of upstream.

## Where things stand (read from this clone, c2b51b3, 1.4.8-android.3)

Much of the Mac groundwork already exists:

| Piece | State here | GTA V Mac port had to |
|---|---|---|
| ReXGlue SDK (`sdk/`) | `mac-arm64` / `mac-amd64` presets; `ui/vulkan/vulkan_moltenvk.cpp`, `cmake/MoltenVK_icd.json`, the Metal surface extension | add these (done there) |
| Recompiled game code (`app/generated`) | platform-independent C++; already built for ARM64 (Switch, Android arm64) | same |
| Window, input, audio | SDL3 (Linux, Android paths) | SDL3 |
| Renderer ("Renut", `app/src/renut_engine`) | plume: Vulkan, D3D12 (and D3D11); plume here also has a **Metal backend** (`plume_metal.cpp`, metal-cpp, MetalFX) that Renut doesn't use yet | MoltenVK first, native Metal later (#91) |
| Shaders | XenosRecomp -> HLSL -> DXC -> SPIR-V, prebuilt package (`sa2_shaders.mesp`) from your copy | same chain; dxc and XenosRecomp bundled for macOS |
| App build (`app/CMakePresets.json`) | `win-pc`, `linux-pc`, `android-*`; `app/CMakeLists.txt` excludes APPLE in the Linux branches | add a Mac preset |
| Online | libcurl at run time, micro-ecc, system libcrypto / picohash, miniz (Linux) | n/a |
| Determinism | Linux plays Windows online (NTFS folder order on POSIX); state hashes `tools/linux/compare_hashes.py` | n/a |

## Phase 0: the disc and the executable (before any code)

The project is tied to one executable: the European disc's `default.xex` (title 575207FD, image base 0x82000000,
image size 0x01560000, XEX 0.0.0.8, media id 6579DAFA). `app/mk9_manifest.toml`, `overrides.toml`, `jobs.toml`,
`kratos.toml`, `perf_overrides.toml` and the online code (`app/src/online`: snapshots, heap undo, hooks) name game
functions and data by address in it.

1. Dump your own disc to an ISO. Run `tools/extract_iso.py --info` on it and compare with the values above.
2. **Same executable** (US disc with the identical default.xex: same size, entry point and code; only the media id or
   region data differ): everything carries over, online with everyone. Check by hashing the decrypted image
   sections, not just the media id.
3. **Different executable** (a US build): a sub-project of its own, done on Windows/Linux first, before the Mac:
   - run `rexglue codegen` with the manifest pointed at the US xex (functions found automatically);
   - re-find every address in the .toml files and `app/src` by matching code bytes/signatures between the two
     executables (both are the same game, so most functions match exactly at a constant or piecewise offset);
     tools/callgraph.py and the evidence notes in overrides.toml help;
   - online: a US build only plays other US builds (separate version on the server), unless upstream takes it.
   Effort: days to weeks, depending on how far the builds differ. Decide after step 1.

**Result (2026-12-19):** the disc's `default.xex` is the project's executable: title 575207FD, media id 6579DAFA,
version 0.0.0.8, image base 0x82000000, entry point 0x8236E580, image size 22,413,312 (0x01560000). No US
re-derivation needed; online with everyone. (The ISO is in `assets/disc/`, the xex in `assets/xex_check/`: both
git-ignored.)

## Phase 1: build the SDK for macOS

- Configure `sdk/` with the `mac-arm64-release` preset; fix what Apple clang/libc++ and Darwin reject (the
  GTA V port's SDK patch lists the kinds of gaps; also check the fault handler for guarded reads on Darwin:
  SIGBUS as well as SIGSEGV, or mach exception ports).
- Compare against the GTA V Mac SDK changes in `gtav-recomp/rexglue-sdk-gtav-linux.patch` and the Mac release
  script (`tools/release/build_release_macos.sh`): SDL 3.4.22 + libusb for wired Xbox pads, MoltenVK, the
  `-mcpu=apple-m1` flags, no build paths in binaries.
- Guest memory: the SDK reserves the 4 GB guest space anywhere (base + offset), so the Mac's 4 GB __PAGEZERO is no
  problem (it wasn't for GTA V).

**Result (2026-12-19): done.** What it took on an M-series Mac with Apple clang 21, CMake and Ninja (Homebrew):

```
python3 tools/fetch_thirdparty.py      # ReXGlue SDK v0.10.0's third-party sources into sdk/thirdparty (18,902 files)
cmake -S sdk -B out/mac-host -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_C_FLAGS=-mcpu=apple-m1 -DCMAKE_CXX_FLAGS=-mcpu=apple-m1 \
  -DREXGLUE_VERSION_OVERRIDE=1.0.4 -DREXGLUE_ENABLE_TRACY=OFF -DREXGLUE_BUILD_TESTS=OFF
cmake --build out/mac-host -j 8           # 945 steps, no errors (774 warnings), no source changes
python3 tools/extract_iso.py <your iso> -o assets/game_root
REXGLUE_DUMP_IMAGE=$PWD/out/default_image.bin REXGLUE=$PWD/sdk/out/mac-arm64/rexglue tools/codegen.sh
```

- `REXGLUE_VERSION_OVERRIDE` is needed: the SDK takes its version from git tags, and this repository's app tags
  (v1.4.x) fail its check. The Linux build sets the same 1.0.4.
- `REXGLUE_DUMP_IMAGE` is needed by tools/codegen.sh's post-pass (ro_constants wants out/default_image.bin); only
  the Windows script sets it.
- The generator rewrites `sdk_version` in app/mk9_manifest.toml to its own version (1.0.4): put it back with
  `git checkout app/mk9_manifest.toml`.
- Output: sdk/out/mac-arm64/ has rexglue (arm64), librexruntime.dylib, librexgpu-xenos.dylib, MoltenVK 1.4.1 and the
  Vulkan loader. Codegen: 517 files in 43 s, app/generated 273 MB, the optimised flavour's post-passes all ran
  (230,103 direct calls, 854 hooked addresses respected).
- Not checked yet: that app/generated is byte-identical to a Windows/Linux generator's output (the generator is
  supposed to be platform independent; worth one comparison before online play).

## Phase 2: the game on macOS with Vulkan through MoltenVK

- Add `mac-pc` to `app/CMakePresets.json`; in `app/CMakeLists.txt`, give APPLE the Linux branch's parts that are
  POSIX rather than Linux (online over libcurl, SDL windows for the installer and downloads, miniz, crash log),
  and Darwin equivalents for the rest (no Xlib: plume's Metal-layer surface for Vulkan).
- Build `app/generated` with Apple clang (or the LLVM 20 the project pins; check generated-code warnings as errors).
- Shaders: reuse the SPIR-V package; check Renut's Vulkan 1.2 feature use against MoltenVK (on the GTA V
  port MoltenVK reported no geometry shaders, for example). Log what MoltenVK lacks
  and work around it in Renut behind `#if __APPLE__`.
- Milestone: boot to the title screen, then a Versus fight, 60 fps on an M-series Mac, sound and pads working.

**Progress (2026-12-20): it boots and draws.** `out/mac/mk9` (run from out/mac with
`DYLD_LIBRARY_PATH=sdk/out/mac-arm64`) plays the WB and MK intros and reaches character select at 60 fps on Vulkan
through MoltenVK (Apple M5; GPU ~1.7 ms a frame). Loading a fight then loses the device (MoltenVK: GPU address fault,
kIOGPUCommandBufferCallbackErrorPageFault) right after 10 pixel shaders missing from the cache: the build only has the
executable's 87 shaders (tools/sa2_dump_shaders.py); the Unreal packages' shaders need the shader package
("Making the shader package" in docs/building.md). Next: build that package, then see if the fault remains.

What the build needed (all on branch `macos`):
- The `__linux__ && !__SWITCH__` tests extended to Apple; Darwin versions of memory stats (task_info), exe path
  (_NSGetExecutablePath), arguments (_NSGetArgv), crash-log pc and gettid, RAM (sysctl), plugins (.dylib), libcurl
  (/usr/lib/libcurl.4.dylib), Discord's socket (no SOCK_CLOEXEC), posix_fadvise guarded.
- The window: SDL's Metal view's CAMetalLayer + the NSWindow to plume's VK_EXT_metal_surface path.
- Vulkan: the renderer sets VK_DRIVER_FILES to the staged MoltenVK manifest (the SDK does this only on its own path);
  sdk/cmake/rexglue_helpers.cmake found that manifest through REXGLUE_ROOT, empty in the app's scope.
- DXC for macOS arm64 (from upstream XenosRecomp's dxc-bin) and an rpath to it in XenosRecomp; gpu.cmake's DXC path.
- tools/float_loads.py: the ARM fast path used REX_ADDR_D, which macOS arm64's address form (Windows') lacks.
- mk9_register.cpp at -O0, without the PCH, with -mllvm -global-isel=0 (GlobalISel's Localizer is quadratic on its one
  98,000-call block: 20-45 min otherwise).
- The Switch's weak Mesa hooks allowed undefined (-Wl,-U).
- Configure: -DPython3_EXECUTABLE=out/pyenv/bin/python (xxhash), -DRENUT_ASSETS_DIR=assets/game_root,
  -DRENUT_SHADER_DUMP_DIR=out/renut_shader_dump (the build's own tools/dump_shaders.py doesn't exist).
- Audio (fixed 2026-12-21): the music after the title screen was slowed down and garbled. SDL's Core Audio device
  asks for large buffers, so the driver released the game's semaphore in bursts of frames; MK9's FMOD (through the
  game's XAudio) then took only a fraction of its voices' XMA output (0.1-0.6 s every 5 s, measured per XMA context).
  audio_sdl_pump (one frame every 5.333 ms, as the Switch's driver) is now on by default on macOS: exactly 5 s every
  5 s, and the menu music sounds right. Not the cause: the 4 KB E0 offset, FFmpeg's NEON, the enhancements, MK9's
  sound features, host streaming (back on). Stereo output (audio_output=stereo) for the laptop speakers, which SDL
  reports as 6 channels.
- Launching: DYLD_LIBRARY_PATH only for out/mac/vulkan/lib. Pointing it at sdk/out/mac-arm64 loaded that folder's
  older librexruntimerd.dylib instead of the one built with the game.
- me_native_system.cpp's GuestPhysicalView (shader microcode) now translates on macOS too (it assumed 1:1 views).
- GPU (fixed 2026-12-21, found with MTL_DEBUG_LAYER=1): two MoltenVK 1.4.1 bugs, worked around in the app because
  MoltenVK's source is fetched, not kept here.
  - vkCmdClearAttachments puts its clear colors in Metal buffer 0, where descriptor set 0's argument buffer lives, and
    doesn't mark set 0 for binding again: the next draws read 160 bytes of colors as the texture table (page faults,
    "device lost" in fight loads). plume_vulkan.cpp binds graphics set 0 again after each clear on Apple.
  - Remaking a swapchain of the same size while presents are in flight leaves the CAMetalLayer at 1x1
    (MVKSwapchain::forceUnpresentedImageCompletion): render passes 1 pixel wide, then a GPU hang. video.cpp sets the
    layer's drawableSize back after each build; present.cpp checks the size before and after acquiring and remakes the
    swapchain on a mismatch (no timed wait).
  - A hidden window (another Space, the screen locked, minimized) gets no drawables: present.cpp skips presents until
    it shows again. Tested by swiping Spaces and an 8-minute screen lock; --renut_test_swapchain_rebuild_every=N
    remakes the swapchain every N presents to test the second fix (144 rebuilds under the Metal validation layer, 0
    errors).
- Slower Macs (2026-12-21), tested on the M5's efficiency cores only (`taskpolicy -b`): 25-29 fps before, 59.3 after.
  macOS lets plain sleeps fire late (timer coalescing: 12.5-50% late, up to 100 ms for background work), so the frame
  pacer missed refreshes. rex::thread::Sleep on Apple now waits on a kqueue timer with NOTE_CRITICAL and zero leeway
  (Sleep(1) 1.00 ms, Sleep(10) 10.00 ms), used by the guest's Sleep, the frame pacer and the audio pump. The audio pump
  no longer spins a whole core; it keeps 6 frames queued and adds one each time the device runs dry, up to 12 (64 ms):
  2.5 h of play on the efficiency cores, 172 of ~1.7 million frames missing, no audible pops.
- Online (2026-12-21): two copies on one Mac over local UDP (out/online/pair_test.sh, the macOS version of
  tools/online/pair_test.ps1): the session starts, menus in lockstep, every frame's sync checked, no desync. Not yet
  tested: a Mac against a Windows or Linux PC (the cross-play determinism check).
- Open: SDL is built without its renderer, so the small windows (installer, Kratos and Vita download progress) don't
  open; tools/float_loads.py isn't idempotent (a second run rewrote 1,529 more loads).

## Phase 3: the Mac app

- `.app` bundle: the first-start installer (pick the ISO), the shader package, MoltenVK, SDL, settings and saves in
  `~/Library/Application Support` (or portable mode). Unsigned like the GTA V Mac release, with the quarantine
  instructions; or ad-hoc signed.
- Update check: the release channel needs a mac asset (`make_release_mac.sh` beside the Linux one).

## Phase 4: online and cross-play

- Online needs every peer to compute the same frames. The game's own maths is recompiled PowerPC code
  (deterministic C++), but the host compiler must not change it:
  - `-ffp-contract=off` for `app/generated` (Apple clang contracts a*b+c into FMA on ARM64 by default; x64
    Windows builds don't), and check the project already pins this for Android/Switch;
  - no host libm in game paths (sin/cos/pow from Apple's libm differ from MSVC's); find any SDK or Renut hooks
    that return host maths to the game;
  - folder enumeration order (already handled for POSIX).
- Test: two runs, Mac and Linux/Windows, same inputs, compare state hashes per frame with
  `tools/linux/compare_hashes.py`; then a real match Mac vs PC on the lobby server.
- If the Android arm64 build already plays PCs online, most of this is done; check its build flags first.

## Phase 5: native Metal renderer (performance)

- plume here already has a Metal backend with MetalFX. Add `plume::CreateMetalInterface()` as a Renut backend.
- Shaders for Metal: SPIR-V -> MSL (SPIRV-Cross) or DXIL -> metallib (Apple's Metal shader converter), built into
  a Metal shader package; the GTA V #91 Metal renderer is the reference for what that took (pacing, MetalFX
  upscaling, 99% frames on target at 72 fps vs 94% via MoltenVK).
- Then the Mac-specific settings: MetalFX upscale, ProMotion frame pacing, Retina scale.

## Risks

- **Disc version** (Phase 0) can dominate the effort.
- MoltenVK gaps in Renut's feature use (fixable, but unknown count).
- Cross-play determinism on ARM64 (FMA contraction, host libm).
- Upstream moves fast (releases weekly, Android just added): keep the Mac changes small and `#if __APPLE__`-scoped so
  they rebase, and offer them upstream (GPL-3.0; SDK BSD-3; shaders MIT).

## Rules carried over from the GTA V work

- Nothing from the game in any repository or release: no xex, no generated code, no shader package, no ISO.
- Your own disc only.
- Commits only when asked, as pm-rxtech; no AI contributions to SDL itself.
