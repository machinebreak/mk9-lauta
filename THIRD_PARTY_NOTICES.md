# Third-party notices

mk9-lauta (the native PC port with online play, by machinebreak) is built on [mk9-nx](https://github.com/Thorhax/mk9-nx)
by Thorhax and on the work of the projects below. Their licenses apply to their code and to the parts of this
repository derived from it. The code mk9-nx added is copyright (c) 2026 Thorhax; the code mk9-lauta added (the online
play in `app/src/online`, the PC installer, the options and controls windows, the low-end PC settings, the release
tools) is copyright (c) 2026 machinebreak. Both are under the license of the folder they are in (see below).

## Projects this port is derived from

| Project | Used for | License |
|---|---|---|
| [mk9-nx](https://github.com/Thorhax/mk9-nx) by Thorhax | The port mk9-lauta was made from (2026-11): its whole tree, the static recompilation of Mortal Kombat Komplete Edition with Renut's renderer, which mk9-lauta turned into a native PC game with online play (rollback netcode, lobby, rooms and chat), a first-start installer and PC settings | GPL-3.0 |
| [usf4-nx](https://github.com/Thorhax/usf4-nx) by Thorhax | The port this one was made from (2026-10-20): `app/`, `tools/`, `shaders/` and `sdk/` were copied from it and adapted to Mortal Kombat Komplete Edition, with its Renut renderer on deko3d, the Thorhax intro (`app/thorhax_intro`) and the Switch button icons' method; its installer page, [usf4-nx-installer](https://github.com/Thorhax/usf4-nx-installer), is the base of mk9-nx-installer | GPL-3.0 |
| [sa2-nx](https://github.com/ChanseyIsTheBest/sa2-nx) by ChanseyIsTheBest | The port usf4-nx was made from, by its method (`docs/porting-a-360-game-prompt.md` there): `app/`, `tools/`, `shaders/` and `sdk/` were copied from it and adapted to USF4, then to MK9 (the `sa2_*` names they kept are from there); its installer page, [sa2-nx-installer](https://github.com/ChanseyIsTheBest/sa2-nx-installer), is the base of usf4-nx-installer and so of mk9-nx-installer | GPL-3.0 |
| [masseffect-nx](https://github.com/nebadasSwifty/masseffect-nx) by NebadasSwifty | The tree this port started from: the native renderer (`app/src/me`), the structure of `app/`, the shader library tools (`shaders/tools`), the CPU enhancement framework and many scripts in `tools/` | GPL-3.0 |
| [nfsmw-nx](https://github.com/StevensND/nfsmw-nx) by StevensND | The Horizon (Switch) layer of the SDK, the NVK driver build the NRO links, the profiling and PGO method | GPL-3.0; BSD-3-Clause for the SDK parts |
| [NFSMW Recompiled](https://github.com/madelrandel-blip/NFSMW-Recompiled) by madelrandel-blip | The recompilation project the ports above started from: the structure of `app/` (application hooks, configuration, code generator setup) and the build and analysis scripts in `tools/` | GPL-3.0 |
| [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk) v0.10.0 by Tom Clay, with portions from [Xenia](https://xenia.jp) (Ben Vanik and the Xenia contributors) | `sdk/`: code generator, Xbox 360 kernel and runtime, GPU command processing, XMA audio, virtual file system | BSD-3-Clause (`sdk/LICENSE`) |
| Horizon (Switch) layer of the SDK by StevensND | `sdk/src/**/*_switch.*`, `sdk/src/ui/switch_*.cpp`, `sdk/src/input/switch/`, `sdk/src/audio/switch/`, `sdk/cmake/rexglue_switch.cmake`, `sdk/switch_compat/`: guest memory, exception handling, threading, input, audio, presentation, clocks | BSD-3-Clause (as part of the SDK) |
| Scripts and toolchain file by StevensND | `tools/find_gaps.py`, `tools/read_before_write.py`, `tools/direct_calls.py`, `tools/fetch_thirdparty.py`, `tools/switch/cmake/switch-devkitA64.cmake`, adapted for this game | GPL-3.0 |
| [XenosRecomp](https://github.com/hedge-dev/XenosRecomp) by hedge-dev and contributors, with the changes of nfsmw-nx, masseffect-nx and this port | `shaders/XenosRecomp`: Xenos microcode to HLSL translator | MIT (`shaders/LICENSE.md`) |
| [mesa-switch](https://github.com/danfromtico/mesa-switch) by danfromtico (with NaGaa95's updates), on top of [Mesa](https://mesa3d.org) | The Vulkan driver (NVK) and shader compiler (NAK) of the native Vulkan renderer: nfsmw-nx's build, which this port does not change (`mesa/README.md`). Linked into the NRO up to 0.7.6; the 0.8.0 release (Renut on deko3d, `REXGLUE_SWITCH_NO_NVK`) leaves it out | MIT (Mesa's licenses per file) |
| [reNut](https://github.com/masterspike52/reNut) by masterspike52, as banjo-nx (ChanseyIsTheBest's Banjo-Kazooie: Nuts & Bolts port) and sa2-nx carry it | `app/src/renut_engine`: Renut's Direct3D-level renderer (`sa2_renderer = "renut"`, `docs/renut-census.md`), retargeted to MK9's Direct3D (`docs/mk9-renut-census.md`), with banjo-nx's tuning around it (`banjo_renut_*`, `display_sync.cpp`, `perf/`) and the frame latency probe from futari-nx; the Switch release's renderer from 0.8.0 | reNut has no license file; its author permits its reuse in these ports. banjo-nx's, sa2-nx's and this port's parts: GPL-3.0 |
| [plume](https://github.com/renderbag/plume) by renderbag and contributors, with banjo-nx's deko3d back end (`plume_deko3d*`) and UnleashedRecomp-NX's Switch changes | `app/thirdparty/plume`: the graphics API layer Renut's renderer draws through (D3D12 and Vulkan on the PC, deko3d on the Switch), with the changes in `patches/plume-banjo-nx-c319b29.patch` and this port's | MIT (`app/thirdparty/plume/LICENSE`) |
| [XenosRecomp](https://github.com/hedge-dev/XenosRecomp) (reblue fork, with reNut's, banjo-nx's and this port's changes) | `app/thirdparty/reblue-XenosRecomp`: the translator Renut's shader table is built with (a build tool, and the installer page's `renut_hlsl` module; DXC, zstd, smol-v and xxHash ship with it) | MIT (`app/thirdparty/reblue-XenosRecomp/LICENSE.md`) and the licenses of its `thirdparty/` |
| [uam](https://github.com/devkitPro/uam) by fincs, with SwitchWakerHD's and banjo-nx's patches (`app/thirdparty/uam/PATCHES.md`) | `app/thirdparty/uam`: the deko3d shader compiler (Mesa's nouveau code generator), in the NRO and as a PC tool | zlib (uam), MIT (Mesa's files), MPL-2.0 (SwitchWakerHD's patches) |
| [deko3d](https://github.com/devkitPro/deko3d) by fincs | The Switch's graphics API library the NRO's renderer uses (devkitPro's package) | zlib |
| [libjuice](https://github.com/paullouisageneau/libjuice) 1.7.4 by Paul-Louis Ageneau | `app/thirdparty/libjuice`: ICE (STUN and TURN), the two players' direct UDP path for the online play, built into the PC executable | MPL-2.0 (`app/thirdparty/libjuice/LICENSE`) |

The Horizon (Switch) layer added to `sdk/` is under the SDK's BSD-3-Clause license, and the changes in `shaders/`
under XenosRecomp's MIT license, so they can be reused by other ports. The rest of this repository (`app/`, `tools/`,
`docs/`, `patches/`) is GPL-3.0 (`LICENSE`).

## Changes to third-party code

`patches/` holds every change this port makes to third-party code, as diffs against the upstream sources it was taken
from (`patches/README.md` names each base and how to apply it):

- **ReXGlue SDK** (`sdk/`): the whole fork against v0.10.0;
- **FFmpeg** and the SDK's FFmpeg build files (`sdk/thirdparty`): the files listed below;
- **XenosRecomp** (`shaders/XenosRecomp`): against the upstream commit it was taken from.

The changed files themselves are in the repository too, so it builds without applying anything. The Mesa driver is
not changed by this port.

## Libraries

Libraries used by the SDK, the NRO and the code generator. They are not stored in this repository except for the
files listed below: `tools/fetch_thirdparty.py` fetches them from ReXGlue SDK v0.10.0 (commit `c94f5ebdcb3c`) and its
submodules into `sdk/thirdparty`.

| Library | License |
|---|---|
| [FFmpeg](https://ffmpeg.org) (libavcodec, libavutil: the XMA and WMA audio decoders), from the FFmpeg submodule of ReXGlue SDK v0.10.0 | LGPL-2.1-or-later (configured without GPL parts) |
| [libmspack](https://www.cabextract.org.uk/libmspack/) by Stuart Caie (LZX decompression) | LGPL-2.1 |
| [glslang](https://github.com/KhronosGroup/glslang) | BSD-3-Clause and others (see its LICENSE.txt) |
| [SPIRV-Tools](https://github.com/KhronosGroup/SPIRV-Tools) | Apache-2.0 |
| [SPIRV-Headers](https://github.com/KhronosGroup/SPIRV-Headers), [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) | MIT, Apache-2.0 |
| [Vulkan Memory Allocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator) | MIT |
| [fmt](https://github.com/fmtlib/fmt), [spdlog](https://github.com/gabime/spdlog) | MIT |
| [xxHash](https://github.com/Cyan4973/xxHash) | BSD-2-Clause |
| [SIMDe](https://github.com/simd-everywhere/simde) | MIT |
| [toml++](https://github.com/marzer/tomlplusplus) | MIT |
| [Dear ImGui](https://github.com/ocornut/imgui) | MIT |
| [o1heap](https://github.com/pavel-kirienko/o1heap) | MIT |
| [utfcpp](https://github.com/nemtrif/utfcpp) | BSL-1.0 |
| [CLI11](https://github.com/CLIUtils/CLI11) | BSD-3-Clause |
| [aes_128](https://github.com/openluopworld/aes_128) by LuoPeng, [tiny-AES-c](https://github.com/kokke/tiny-AES-c) | see the license file of each in the fetched tree (`sdk/thirdparty/aes_128`, `sdk/thirdparty/tiny-aes-c`) |
| [pl_mpeg](https://github.com/phoboslab/pl_mpeg) by Dominic Szablewski (MPEG-1 decoder of the intro video), stored unmodified in `app/thorhax_intro/pl_mpeg.h` (commit `c871f2b`) | MIT |
| disruptorplus, the RenderDoc API header and the PowerPC disassembler (`disasm`) as shipped with ReXGlue SDK v0.10.0 | see the license file of each in the fetched tree |
| [libnx](https://github.com/switchbrew/libnx) and the devkitA64 runtime (newlib, libstdc++) | ISC; newlib and GCC runtime licenses |
| zlib, Zstandard and Expat, from devkitPro's Switch portlibs (linked for Mesa) | zlib License; BSD-3-Clause; MIT |

On the PC: [SDL3](https://www.libsdl.org) (zlib License; controllers, keyboard and the window), the community
controller mappings of [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB) (`gamecontrollerdb.txt`,
zlib License), shipped with the PC release, and the online and options screens' fonts, Barlow and Barlow Condensed
by Jeremy Tribby ([jpt/barlow](https://github.com/jpt/barlow); SIL Open Font License 1.1), embedded in the executable
unmodified (`app/thirdparty/barlow`), and the social networks' icons of the screens (Discord, WhatsApp, Instagram,
Kick, YouTube and X) from [Simple Icons](https://simpleicons.org) (CC0 1.0; `tools/brand/social_icons.json`, drawn
into `app/src/brand/social_icons.png` by `tools/brand/make_brand_assets.py`); for builds on a computer or for the tests
only: MoltenVK and the Vulkan loader (Apache-2.0), Catch2 (BSL-1.0). The PC release also carries Microsoft's Visual
C++ runtime DLLs, redistributed under the Visual Studio license terms.

The native Linux build also has, inside its executable: [micro-ecc](https://github.com/kmackay/micro-ecc) by Kenneth
MacKay (BSD-2-Clause; the updater's signature check, `app/thirdparty/micro-ecc`), stb_image_write and
stb_image_resize2 of [stb](https://github.com/nothings/stb) by Sean Barrett and contributors (public domain or MIT; the
profile pictures, `app/thirdparty/stb`), [miniz](https://github.com/richgel999/miniz) by Rich Geldreich and contributors
(MIT; the Kratos port's .zip, `app/thirdparty/miniz`), the countries' names of the [Unicode CLDR](https://cldr.unicode.org)
(Unicode License v3; `app/src/online/country_names.inc`, `app/thirdparty/country_data/CLDR-LICENSE`) and libjuice's
picohash (public domain or MIT; SHA-256 where the system has no libcrypto). It opens the system's libcurl (the lobby,
the downloads), libcrypto (SHA-256) and Vulkan loader while it runs; none of them is shipped with it.

The Android build (beta) has, inside its libraries, besides the above: [curl](https://curl.se) 8.24.0 by Daniel
Stenberg and contributors (curl license, MIT-style; `app/thirdparty/curl`), [Mbed TLS](https://github.com/Mbed-TLS/mbedtls)
3.6.8 (Apache-2.0; `app/thirdparty/mbedtls`), Mozilla's CA certificates as curl.se publishes them (MPL-2.0;
`app/src/online/cacert.pem`), [SDL](https://libsdl.org) 3 (zlib; its Java activity included) and the LLVM C++ runtime of
the Android NDK (`libc++_shared.so`, Apache-2.0 with LLVM exceptions). Its arm64 build also carries
[Mesa](https://mesa3d.org)'s Turnip Vulkan driver for Adreno GPUs (MIT; `libvulkan_freedreno.so`, built from the
signed Mesa 26.3.2 release by `tools/android/build_turnip.sh`) and [libadrenotools](https://github.com/bylaws/libadrenotools)
by Billy Laws with its linkernsbypass (BSD-2-Clause; `app/thirdparty/libadrenotools`), which loads it.

### FFmpeg and libmspack (LGPL)

This port changes these files of the SDK's third-party tree; the changed copies are in `sdk/thirdparty`, and
`patches/` has them as diffs:

- `FFmpeg/libavcodec/fft_template.c` and `FFmpeg/libavcodec/mdct_template.c`
- `FFmpeg/config.h`, plus `FFmpeg/config_switch_aarch64.h` and `FFmpeg/config_masseffect_wmv3.h` (new): the
  configuration for AArch64 Horizon, and the WMV3 decoder that masseffect-nx added (compiled, not enabled for SA2)
- `ffmpeg-overlay/codec_list.c`: the list of registered codecs
- `CMakeLists.txt`: builds the libraries for the Switch

The rest of FFmpeg and libmspack is the unmodified upstream source at the commits pinned by ReXGlue SDK v0.10.0.
Everything needed to rebuild and relink the NRO with a modified version of either library is in this repository and in
[docs/building.md](docs/building.md).

## The installer page

The installer page is its own repository, [mk9-nx-installer](https://github.com/Thorhax/mk9-nx-installer), made from
[usf4-nx-installer](https://github.com/Thorhax/usf4-nx-installer), itself made from [sa2-nx-installer](https://github.com/ChanseyIsTheBest/sa2-nx-installer).
Its WebAssembly shader translator, packer and LZX decoder are built from `shaders/` and `sdk/thirdparty/libmspack` of
this repository (`shaders/wasm/build_wasm_tools.sh`, with [Emscripten](https://emscripten.org): MIT and the University
of Illinois/NCSA license). Its DXC is nfsmw-nx-installer's WebAssembly build of the unmodified
[DirectXShaderCompiler](https://github.com/microsoft/DirectXShaderCompiler) v2025.1 (commit `75a029d95`), with the
`dxc_web.cpp` wrapper that is also in `shaders/wasm/` (University of Illinois/NCSA Open Source License, with LLVM's
license terms; SPIRV-Tools Apache-2.0; SPIRV-Headers MIT).

## Trademarks

Mortal Kombat is a trademark of Warner Bros. Entertainment. The icon (`app/icon.jpg`), the intro video
(`app/thorhax_intro`) and the Switch button icons drawn by `app/src/mk9_button_icons.cpp` are the project's own and
contain no Warner Bros. artwork. The "MK9 BY LAUTA" logo (`app/src/brand/logo_*.png`, `docs/assets/discord_logo.png`)
is this release's own. Nintendo Switch is a trademark of Nintendo. Xbox 360 is a trademark of Microsoft. Discord,
WhatsApp, Instagram, Kick, YouTube and X are trademarks of their owners; their icons only link to the release's
community and its author's pages. This project is not affiliated with or endorsed by any of them.
