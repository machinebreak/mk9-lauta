# The phones' GPUs

What Android phones' Vulkan drivers lack that every PC has, what the renderer does about each lack, and how to check it
without the phone. Written on 2026-12-22 from the reports of 29 phones at <https://vulkan.gpuinfo.org> (each one's
report exports a profile, `api/v3/getprofile.php?id=N`): one of each GPU below, not every driver of it.

## What they have

| GPU (driver) | Vulkan | Sets | Descriptor indexing | 64-bit integers | Vertex inputs | Allocations |
|---|---|---|---|---|---|---|
| Adreno 512, 540 | 1.1 | 4 | no | no | 32 | 4096 |
| Adreno 610 | 1.1 | 4 | no | no | 16 | 4096 |
| Adreno 618 | 1.1 | 4 | no | no | 32 | 4096 |
| Adreno 619, 650, 660 | 1.1 - 1.3 | 4 | yes | no | 32 | 4096 |
| Adreno 730, 750, 830 | 1.3 | 7 | yes | yes | 32 | - |
| Adreno 740 | 1.3 | 7 | yes | no | 32 | - |
| Adreno 618, 730 with Mesa's Turnip | 1.3 - 1.4 | 4, 7 | yes | yes | 32 | - |
| Mali-G72, G76 | 1.1 | 4 | no | no | 32 | - |
| Mali-G52 (the older driver, the newer) | 1.1, 1.3 | 4, 7 | no | no, yes | 32 | -, 16384 |
| Mali-G57 (the older driver, the newer) | 1.1, 1.3 | 4, 7 | yes | no | 32 | -, 16384 |
| Mali-G68, G610 | 1.1 | 4 | yes | no | 32 | - |
| Mali-G615, G720 | 1.3 | 7 | yes | yes | 32 | 16384 |
| Xclipse 530, 940 | 1.3 | 32 | yes | yes | 32 | - |
| PowerVR GE8320 | 1.1 | 4 | no | yes | 16 | - |
| PowerVR BXM-8-256 (the older driver, the newer) | 1.1, 1.3 | 4, 32 | yes | yes | 16 | - |
| Maleoon 910 | 1.2 | 6 | yes | no | 16 | 16384 |

*Sets* is `maxBoundDescriptorSets`, *vertex inputs* both `maxVertexInputAttributes` and `maxVertexInputBindings`,
*allocations* `maxMemoryAllocationCount` where there is one. *Descriptor indexing* means all the renderer's table of
textures uses: runtime arrays, partially bound and updated after they are bound, indexed by values that vary.

Besides:

- Buffer device addresses, which the vertices are read with, are missing on the Adreno 5xx, and the PowerVR GE8320 has
  the older extension alone (`VK_EXT_buffer_device_address`): those cannot run the game. The installer says so before it
  copies 7 GB (`CanDraw` in `app/src/mk9_hardware.cpp`; an Adreno 6xx or later always passes: Turnip has them).
- `R16G16B16A16_UNORM` is not filtered by any Mali, the Xclipse or the Adreno 5xx; `R32_SFLOAT` by the Adreno 610, 618,
  660 and 740's own drivers, PowerVR and the Xclipse.
- BC textures are missing outside the Adreno 619, 650, 7xx and 8xx; all 29 have ASTC (4x4, 8 bits a component).
- PowerVR BXM takes 64 components (the older driver) or 72 (the newer) from the vertex shader to the pixel shader. The
  recompiled vertex shaders all give 112, used or not. The rest take 112 or more.
- The depth of 32 bits with stencil is missing on the Adreno 5xx and PowerVR GE8320, the one of 24 on the Xclipse.
  Every GPU that can run the game samples the one of 32, but only the Malis and Turnip filter it. The game reads its
  depths at their points (the log says so: `A depth the game drew is sampled at its points`).
- Geometry shaders read 64 components on the Malis with a 1.1 driver, Turnip and the older BXM.
- `multiViewport`, `dualSrcBlend`, `logicOp`, `multiDrawIndirect`, `depthClamp`, `vertexPipelineStoresAndAtomics` and
  more are missing here and there.

## What the renderer does

- **Four descriptor sets.** The recompiled shaders name eight. On Vulkan the draws use four: the samplers and the
  textures (as 2D, 3D, cube and 2D array) in the first, and one for each buffer of constants. The shaders' set numbers
  are rewritten as they are made (`render/spirv_adapt.cpp`; the places are in `render/draw_sets.h`): the shader cache is
  the same for every device.
- **No descriptor indexing.** Instead of one table of every texture, each draw binds a set with its own
  (`render/draw_sets.cpp`), kept by what it holds: most draws find theirs made in an earlier frame. The arrays the
  shaders declare without a size are given one.
- **No 64-bit integers in the shaders.** The addresses are made of pairs of 32-bit ones.
- **16 vertex inputs.** Only the inputs a shader reads are described, in a row from 0, and only the buffers they read.
- **64 components between the shaders.** Each pipeline's vertex shader is made for its pixel shader and gives what that
  one reads, in a row from 0 (`spirv_adapt.cpp`, `compact_outputs`): none reads more than 15 vectors. Only where the
  limits ask for it, or with `--renut_vulkan_fit_shaders=true`.
- **BC textures.** DXT1, DXT3 and DXT5 blocks are rewritten as ASTC ones as they load, on the CPU, a quarter of what
  they take decoded (`render/bc_to_astc.cpp`). The 486 of a fight, 69 million texels, measured against the originals
  with ARM's own decoder (`tools/android/astc_check`): 56 dB the DXT1, 49 dB the DXT5, some 12 and 170 ns a block on
  a PC. DXT5A and DXN, which this game hardly uses, are decoded to one and two bytes a texel. Without ASTC all of them
  are decoded.
- **One pipeline at a time**, whatever the GPU (`mk9_pipeline_workers`). The port of another game with this same renderer
  found the drivers of Mali and PowerVR crashing with several at once;
  [Epic](https://forums.unrealengine.com/t/android-vulkan-psoprecache/2698274) knows of crashes in the shader compiler of
  Adreno 700 drivers, still not fixed, that stopped with a single thread; and
  [older Mali drivers](https://community.arm.com/support-forums/f/graphics-gaming-and-vr-forum/54875/vulkan-s-creategraphicspipelines-takes-too-much-time)
  make one at a time anyway. Letting a pipeline go and saving the driver's cache wait for their turn too
  (`plume_vulkan.cpp`, `LockSerialPipelines`).
- **Pipelines made ahead.** The APK carries a list of the pairs of shaders and states the game draws with
  (`pipeline_list.bin`): each is built by a background thread, below the game's in priority, once the game has loaded its
  two shaders, and a fight waits for those it still lacks as it starts, 15 seconds at most (`render/pipeline.cpp`). The
  most asked for go first. What a phone draws that the list lacks goes to its own file in the app's folder.
  - It is the PC release's list without what 14 Arcade runs of three random fights never asked for: 2,661 of 5,380
    (`tools/android/pipeline_list.py`, from runs with `--mk9_pipeline_use_log=<file>`; `tools/android/build_apk.ps1` packs
    `out/pc/pipeline_list_phone.bin`). A run asks for some 230. With this list 453 are built as the game starts and some
    82 with each fight, not 1,074 and 160, and three of a run's are missing: a PC's cores make the whole list in no time,
    a phone's do not.
  - With 4 GB of memory a built one is let go at once, and the driver's cache gives it back when a draw asks for it
    (`mk9_prebuild_keep`).
- **Fewer passes, that read less** (`renut_vulkan_tile_passes`). A phone's GPU draws by tiles: it reads a pass's images
  from memory at its start and writes them back at its end, which is most of what it asks of the memory, and of the
  battery. The same frame of a paused fight, at 480p, went from 80 MB of it to 28 and from 14 passes to 9, with no
  pixel changed:
  - an image cleared whole before the first draw is cleared as the pass begins, not read (`plume_vulkan.cpp`,
    `clearLater`), and so is one the pass covers whole (`discardTexture`);
  - the shadow map is read where it was drawn, not from a copy (`render/draw.cpp`, `HandOverResolveLocked`), and a
    depth's copy leaves out the stencil nobody asks for (`ResolveDepth`);
  - the draws that end the frame, on the colour alone or the stencil alone, stay in the pass that has both (`JoinPass`),
    with pipelines built ahead with the list's (`render/pipeline.cpp`, `PassTwin`).
- **Targets and depth of different sizes.** A framebuffer is as large as the smallest thing in it. A depth target
  smaller than the colour's is left out of the draws that do not use it, and the others are cropped to it
  (`render/draw.cpp`, `FitDepth`).
- **High precision after the scene** only where the 16-bit targets are filtered; 8 bits elsewhere, as the game's own.
- The rest (one viewport, no depth clamp, less anisotropy...) follows what the device says it has.

The log says which way was taken: `Vulkan draws: one table of textures | a descriptor set each`, and
`addresses in the shaders as 64-bit integers | pairs of 32-bit ones`; `Textures:` says what the BC ones become.

## Checking it on the PC

**Playing as a phone.** `tools/android/phone_gpu/phone_gpu.py` plays the PC build with a phone's limits, features,
extensions and formats, and with Khronos' validation layer telling what that phone would not take:

```
python tools/android/phone_gpu/phone_gpu.py <report's number at vulkan.gpuinfo.org> --script input.txt --seconds 120
```

It needs the Vulkan SDK. What this PC's GPU lacks cannot be simulated: those are left out. It finds what breaks the
rules, never a driver's own bug, nor how fast the phone is. With the table of textures the validator does not check the
format each draw samples: `--game "--renut_vulkan_descriptor_indexing=false"` makes it.

**The shaders.** `tools/android/spirv_check/run.ps1` rewrites the 19,094 shaders of the cache, and the renderer's own,
for the four kinds of device (table or sets, with or without 64-bit integers) and with the two shaders fitted to each
other, and hands each result to `spirv-val`.

**What the passes cost a tiled GPU.** With `MK9_TRACE_PASSES=<file>` in the environment, the PC build on Vulkan writes
every pass, clear, copy and barrier of a tenth of a second of every ten; `tools/android/pass_report.py <file>` adds up
what a phone would read and write back. `--renut_vulkan_tile_passes_until_s=130` goes back to the PC's way in the middle
of a run: pause a fight, take pictures before and after (`REX_MK9_SNAPSHOT_S=120,140` in the environment: seconds from
the start, into `captures/`), and no pixel may differ. The pause dims what is behind it;
`--banjo_renut_diag_show_texture=scene` shows that as it is, without the text.

**A phone that cannot.** `--renut_vulkan_test_unusable=true` makes the installer and the renderer take any GPU for one
that cannot run the game: what the player reads then.

**A lack alone.** `MK9_TEST_GPU_LACKS=dualSrcBlend,logicOp` in the environment hides those features from the renderer
(their names in `VkPhysicalDeviceFeatures`); `--renut_vulkan_descriptor_indexing=false` and
`--renut_vulkan_int64=false` take the two others away; `--renut_vulkan_11=true` lets a PC use a Vulkan 1.1 device;
`--mk9_texture_bc=decode` (or `astc`, where the GPU has it), `--mk9_pipeline_workers=1` and
`--renut_vulkan_tile_passes=true` do what the phones do.
