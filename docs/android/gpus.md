# The phones' GPUs

What Android phones' Vulkan drivers lack that every PC has, what the renderer does about each lack, and how to check it
without the phone. Written on 2026-12-22 from the reports of 29 phones at <https://vulkan.gpuinfo.org> (each one's
report exports a profile, `api/v3/getprofile.php?id=N`): one of each GPU below, not every driver of it. Brought up to
date on 2026-12-25 with what the ports of other games found on real phones with this same renderer, and on 2026-12-26
with the drivers' faults that emulators and browsers know of.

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

- Buffer device addresses are missing on the Adreno 5xx, and the PowerVR GE8320 has the older extension alone
  (`VK_EXT_buffer_device_address`). A PC reads the vertices with them; a phone does not need them any more (below).
- `R16G16B16A16_UNORM` is not filtered by any Mali, the Xclipse or the Adreno 5xx; `R32_SFLOAT` by the Adreno 610, 618,
  660 and 740's own drivers, PowerVR and the Xclipse.
- BC textures are missing outside the Adreno 619, 650, 7xx and 8xx; all 29 have ASTC (4x4, 8 bits a component).
- PowerVR BXM takes 64 components (the older driver) or 72 (the newer) from the vertex shader to the pixel shader. The
  recompiled vertex shaders all give 112, used or not. The rest take 112 or more.
- The depth of 32 bits with stencil is missing on the Adreno 5xx and PowerVR GE8320, the one of 24 on the Xclipse.
  Every GPU that can run the game samples the one of 32, but only the Malis and Turnip filter it. The game reads its
  depths at their points (the log says so: `A depth the game drew is sampled at its points`).
- **Two samples a pixel** (MSAA 2x) are missing on every Mali before the G720: they have 1 and 4, and the G57, G68, G76,
  G610 and G615 8 too. The Adreno, Turnip and the Xclipse have 1, 2 and 4, without 8. F2's 2x asked for two whatever
  the GPU: on a Samsung tablet (Mali-G615, issue #50) the game then closed on every start. It is most likely why: the
  logs that came were those from before. The most the GPU has, up to what was asked, is what is drawn now
  (`HostSamples`, `render/surfaces.cpp`), and a phone has no such option: every pass's samples would go through its
  memory.
- Geometry shaders read 64 components on the Malis with a 1.1 driver, Turnip and the older BXM.
- `multiViewport`, `dualSrcBlend`, `logicOp`, `multiDrawIndirect`, `depthClamp`, `vertexPipelineStoresAndAtomics` and
  more are missing here and there.

## What the renderer does

- **Four descriptor sets.** The recompiled shaders name eight. On Vulkan the draws use four: the samplers and the
  textures (as 2D, 3D, cube and 2D array) in the first, and one for each buffer of constants. The shaders' set numbers
  are rewritten as they are made (`render/spirv_adapt.cpp`; the places are in `render/draw_sets.h`): the shader cache is
  the same for every device. The betas asked for the eight. A Samsung tablet with a Mali-G615 MC2 (driver r44p1, which
  takes seven) aborted at that point of the start, 50 ms after its swapchain (issue #50, beta 3): the first log of a real
  Mali.
- **No buffer addresses** (`renut_vulkan_fetch_buffer`). The vertices a shader indexes by itself come from a storage
  buffer bound with each draw, whose size the driver knows: a read out of place gives zero, where by address it reads
  whatever is there or loses the device. Nothing but Vulkan 1.1 is asked of a phone then (`CanDraw` in
  `app/src/mk9_hardware.cpp`; an Adreno 6xx or later always passes: Turnip draws with it).
- **A depth of 24 bits** (`renut_vulkan_depth24`; `PickDepthFormat` in plume, by the same name for the rest of the
  renderer). A driver has to have a depth with stencil of 32 bits or one of 24. The game's are of 24 (whole, or a float
  of 20 with 4 of exponent) and a PC draws them with 32. A phone draws them with 24 where it can: all but the Xclipse.
  The Adreno 5xx and the PowerVR GE8320 have no other, and were asked for the one they lack until 2026-12-26; older
  Adreno drivers do not clear the one of 32 (below); and Arm's GPUs and the Adrenos keep the one of 24 in less memory
  ([Arm](https://docs.vulkan.org/samples/latest/samples/performance/afbc/README.html),
  [Qualcomm](https://developer.qualcomm.com/sites/default/files/docs/adreno-gpu/snapdragon-game-toolkit/gdg/gpu/faq.html)).
  This PC's GPU has none of 24, so its imitation of a phone cannot tell; Mesa's lavapipe has both.
- **Opaque shaders** (`renut_vulkan_opaque_shaders`). The console leaves pixels out by their alpha with a state of its
  own; the recompiled pixel shaders have it in them, read from the constants: 19,094 shaders, and a `discard` in every
  pixel one. A GPU that draws by tiles skips what will be hidden only when it knows, before the shader runs, that the
  pixel stays: with that `discard` none of them could, neither the Malis (forward pixel kill), nor PowerVR (hidden surface
  removal), nor the Adrenos (LRZ). In 14 Arcade runs only draws that blend test the alpha (21 pipelines). So those that
  do not are made with a shader without it (`OpaqueAlphaFunc` in `render/pipeline.cpp`): 1,512 of the list's 2,716
  pipelines. The game's own discards, in 380 more, stay. If one ever tests it, it gets its own pipeline. Arm's compiler
  says the same of one pixel shader in four of the list, for the G52, the G57 and the G720: all of the 498 could change
  what is covered, and now 215 do.
- **A slim device** (`renut_vulkan_slim_device`): of what the driver offers, only what is used is turned on, and the
  buffers' bounds checks stay on. Turning them off, as the betas did to gain some speed, lost the device on a Mali-G57
  MC2 in another port.
- **What is not a number** (`renut_vulkan_number_safe`). The console's GPU gives the other operand when one side of a
  minimum, a maximum or a clamp is not a number, and a phone's whatever its driver likes: black or flickering spots. The
  shaders ask for it by its name (NMin, NMax, NClamp), and the constants that are infinite go as the largest number.
- **No descriptor indexing.** Instead of one table of every texture, each draw binds a set with its own
  (`render/draw_sets.cpp`), kept by what it holds: most draws find theirs made in an earlier frame. The arrays the
  shaders declare without a size are given one.
- **No 64-bit integers in the shaders.** The addresses are made of pairs of 32-bit ones.
- **16 vertex inputs.** Only the inputs a shader reads are described, in a row from 0, and only the buffers they read.
- **Shaders fitted to each other** (`renut_vulkan_fit_shaders`). Each pipeline's vertex shader is made for its pixel
  shader and gives what that one reads, in a row from 0 (`spirv_adapt.cpp`, `compact_outputs`): 15 vectors at most, not
  28. PowerVR takes no more than 64 components; and every GPU that draws by tiles writes what each vertex gives to
  memory and reads it back, used or not. Arm's compiler counts between two and four times fewer cycles in them.
- **BC textures.** DXT1, DXT3 and DXT5 blocks are rewritten as ASTC ones as they load, on the CPU, a quarter of what
  they take decoded (`render/bc_to_astc.cpp`). The 486 of a fight, 69 million texels, measured against the originals
  with ARM's own decoder (`tools/android/astc_check`): 56 dB the DXT1, 49 dB the DXT5, some 12 and 170 ns a block on
  a PC. DXT5A and DXN, which this game hardly uses, are decoded to one and two bytes a texel. Without ASTC all of them
  are decoded.
- **One pipeline at a time** (`mk9_pipeline_workers`), but with Turnip, whose compiler is made for several: three there.
  The port of another game with this same renderer found the drivers of Mali and PowerVR crashing with several at once;
  [Epic](https://forums.unrealengine.com/t/android-vulkan-psoprecache/2698274) knows of crashes in the shader compiler of
  Adreno 700 drivers, still not fixed, that stopped with a single thread; and
  [older Mali drivers](https://community.arm.com/support-forums/f/graphics-gaming-and-vr-forum/54875/vulkan-s-creategraphicspipelines-takes-too-much-time)
  make one at a time anyway. Letting a pipeline go and saving the driver's cache wait for their turn too
  (`plume_vulkan.cpp`, `LockSerialPipelines`).
- **Pipelines made ahead.** The APK carries a list of the pairs of shaders and states the game draws with
  (`pipeline_list.bin`): each is built by a background thread, below the game's in priority, once the game has loaded its
  two shaders (`render/pipeline.cpp`). The most asked for go first. What a phone draws that the list lacks goes to its own
  file in the app's folder (`pipeline_list_2.bin`).
  - The first picture of a stage asks for dozens, and what is not made yet is made there, with the screen still: 2.3
    seconds in the emulator. So a fight waits for them as soon as its stage is in, before that picture, with a line on
    the loading's screen that says so, and for what comes later as it starts: 40 seconds at most in all, 8 in a session
    online (`WaitForGraphics` in `app/src/online/netplay.cpp`, `mk9_prebuild_wait_s`). It happens the first time at each
    stage: some 7 seconds where a pipeline takes 60 ms (a Mali-G57), 1 with Turnip, at 9 ms.
  - A draw that has to make its own all the same goes before what is made ahead, and makes the right one at once, not the
    generic one a PC draws with in the meantime (`mk9_pipelines_generic`), which would be twice the work. The log's
    `[fps]` line says how many they were and what they took.
  - It is the PC release's list without what 14 Arcade runs of three random fights never asked for: 2,661 of 5,380
    (`tools/android/pipeline_list.py`, from runs with `--mk9_pipeline_use_log=<file>`; `tools/android/build_apk.ps1` packs
    `out/pc/pipeline_list_phone.bin`). And the 55 an emulator's own list had after two days of the other modes (Story, the
    Krypt, the tower, the Tests, rooms). A run asks for some 230. With this list 453 are built as the game starts and some
    82 with each fight, not 1,074 and 160, and three of a run's are missing: a PC's cores make the whole list in no time,
    a phone's do not.
  - Up to 6 GB of memory, those no draw has taken 30 seconds after the last one was built are let go of, and the driver's
    cache gives one back when a draw asks for it (`mk9_prebuild_keep`): a fight builds some 1,300 and draws with 134.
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
- **Waits for what is needed** (`renut_vulkan_exact_stages`). These GPUs prepare the vertices of one pass while they paint
  the pixels of the one before, unless a barrier between the two has the vertices wait. All of the renderer's did, as on
  a PC, where it costs next to nothing. Now each one names what uses the image, by its layout (`toUsedStages` in
  `plume_vulkan.cpp`), and the passes themselves say that what they draw on waits for the earlier ones.
  [Arm](https://developer.arm.com/community/arm-community-blogs/b/mobile-graphics-and-gaming-blog/posts/vulkan-synchronization-how-pipeline-barriers-map-to-mali-gpu-hardware)
  calls the other way a bubble in the pipeline, and leaving it took
  [17% of a frame's time](https://dawn.googlesource.com/dawn/+/2cd06ce1b33cc86e13e6df8dbcacc42bb8fe67ba) away in a scene
  of Dawn's, which Chrome draws with, on a Mali-G78. The images are taken to be read by pixel shaders alone: with the
  first pipeline whose vertex shader reads one (38 of the game's do, none of the list's) it goes back to the PC's way.
- **A pass for each scissor** (`renut_vulkan_scissor_passes`, on Arm's GPUs of three digits, Immortalis and G1). In
  another port those showed the picture cut to a corner: a scissor set in the middle of a pass was not followed.
- **The frame goes to the GPU before the screen's image is asked for** (`renut_present_own_list`), and the pass that
  draws to the screen follows in a list of its own.
- **The screen's image, turned and smaller** (`backend/output_turn.h`, plume's `SetVulkanSwapChainOutput`). A
  phone's panel is upright and the game is wide: an image as wide as the window is turned by Android for each frame, on
  most phones with the GPU. The game draws it turned already (`mk9_output_turned`), the picture, the menus and the
  touch controls, and the display shows it as it is (`dumpsys SurfaceFlinger`: `bufferTransform=0`, `composition=DEVICE`).
  And it has the lines the picture deserves (`mk9_output_lines`): 720 for fights drawn at 540p or less, 1080 at 720p;
  the display's hardware makes them its size. On a panel of 1080x2400 with the fight at 360p that pass went over 2.6
  million pixels, eleven times the fight's own; it goes over 1.15.
- **Targets and depth of different sizes.** A framebuffer is as large as the smallest thing in it. A depth target
  smaller than the colour's is left out of the draws that do not use it, and the others are cropped to it
  (`render/draw.cpp`, `FitDepth`).
- **High precision after the scene** only where the 16-bit targets are filtered; 8 bits elsewhere, as the game's own.
- The rest (one viewport, no depth clamp, less anisotropy...) follows what the device says it has.

The log says which way was taken: `Vulkan draws: indexed vertices from a buffer | by address..., one table of textures |
a descriptor set each`; `Textures:` says what the BC ones become.

## What the drivers get wrong

Faults that other programs found on real phones, each in some versions of a driver, and what the renderer does there.
[PPSSPP](https://github.com/hrydgard/ppsspp/blob/master/docs/gpu-driver-bugs.md),
[Dolphin](https://github.com/dolphin-emu/dolphin/blob/master/Source/Core/VideoCommon/DriverDetails.h),
[ANGLE](https://github.com/google/angle/blob/main/src/libANGLE/renderer/vulkan/vk_renderer.cpp) and
[Godot](https://github.com/godotengine/godot/blob/master/drivers/vulkan/rendering_device_driver_vulkan.cpp) keep lists of
them. None shows on a PC, and none was seen by us on a phone yet: a PC can only tell that each way draws the same
picture, with the options in the table. `SurveyDriver` (`render/draw_sets.cpp`) goes by the driver and says so in the log
(`Vulkan driver 5143:...: the depth range in the vertex shaders, ...`). *Qualcomm's* is its own driver: Turnip has none
of these.

| What goes wrong | Where | What is done |
|---|---|---|
| A viewport whose depth goes from 1 to 0, as all of this game's do, is not followed | Qualcomm's before 512.676 (2023) | the vertex shaders turn the depth (`renut_vulkan_depth_range`) |
| Clearing a depth of 32 bits does nothing | Qualcomm's before 512.494 | a depth of 24 (above) |
| A clear in the middle of a pass may come before the draws that were first | Qualcomm's before 512.762.12 | it is drawn, or starts another pass (`renut_vulkan_draw_clears`) |
| A pixel the shader leaves out counts in the stencil all the same when the draw writes no depth | every Mali; the Adreno 7xx, 8xx and X, and the 5xx before 512.384 | the shader gives its own depth, which leaves the tests for after it (`renut_vulkan_late_stencil`): 12 pipelines at most |
| A draw that writes no colour writes it when it tests the depth | Qualcomm's before 512.490, every Adreno 5xx | it blends to what was there |
| The same surface drawn twice has two depths | Adreno 5xx | the passes after the first go nearer by a millionth, twice that if they write no depth |
| A dispatch after a draw in the same list ends the app | Qualcomm's before 512.503, on the Adreno 6xx | no compute shader is made on a phone; the game's list needs none |
| A stage that does not read one of the pipeline's buffers with a moving offset: the GPU reads past a table and stops | PowerVR | the buffers are declared for the stages that have them, and every shader reads its own (`renut_vulkan_read_all`) |
| Making a shader's module while a pipeline is made ends the app | PowerVR | the modules wait for their turn too |
| A pass that clears, with a framebuffer made for one that does not | PowerVR's from 1.7 to 1.10 | a framebuffer for each |
| Strips cut by an index of all ones | Arm's and Qualcomm's | not asked for: the game's strips are whole |

Known and left: Arm's from r32 to r39 loses a constant a vertex shader gives as it is, and 111 of the list's 407 give one
(where to look, if one of those phones misses an effect); PowerVR Rogue gets the *equal* depth test wrong, which no
pipeline here asks for.

## What the game does by itself on a phone

- **The start, watched** (`app/src/mk9_start_guard.h`). A driver that dies ends the game without a word: a page of
  memory shared with a file says at every moment how far the start got, with which settings, and which pipeline the
  driver was making. The next start reads it: after a failure of the graphics it goes on with the next way to use the
  GPU, and stays on the first one that works. An Adreno has four: its own driver, Turnip, and the careful way of each;
  the other GPUs three: normal, careful, and careful by address. Careful: a set of textures for each draw, the passes as
  a PC's, no pipeline cache, no turned image. A pipeline that killed the driver is left out. F2 > Gráficos > "Forma de
  dibujar" chooses one by hand (`mk9_graphics_config`).
  - An option of F2 that the phone cannot take is not the driver's fault: the options that drew for half a minute, and
    for three, are kept, and after a failure with others those come back first, with a notice that names them. With
    nothing drawn yet, the first start's. "Gráficos de fábrica", in "MK9 logs" and on the screen that says the game closed by
    itself, asks for them by hand (`mk9_reset_graphics`).
  - A driver that never answers is a failure too: after 20 seconds without a frame every thread's stack goes to
    `logs/hang_<date>.txt`, and after 60 the game starts again the next way. So is a picture that stays black for 45
    seconds while the game draws. The seconds in which the game uses a core or reads its files are a phone that loads,
    not one that has stopped: of those it waits for 180. (The first load is one long frame.)
  - The Adreno 710, 720, 722 and 725 start with Turnip: Qualcomm's driver died on every start in another port.
  - Turnip gets two settings before it is loaded (`app/src/mk9_gpu_driver_android.cpp`): `TU_DEBUG=push_consts_per_stage`,
    without which an Adreno 6xx stopped in another port, and on an Adreno 740 with Samsung's or Xiaomi's system
    `FD_DEV_FEATURES=enable_tp_ubwc_flag_hint=1`: all the drivers of a phone must agree on how the compressed images are
    read, and those systems have it that way.
  - An end that Android ordered for its memory (`ApplicationExitInfo`) is told apart: the next start saves more of it.
    So is a phone that was switched off, or an app the player closed: nothing is held against the graphics.
- **Never a black screen that says nothing.** The logo stays over the game's surface until there is a picture in it
  (`GameActivity.putCover`, `platform::PictureShown`). The packages of the PS Vita costumes, 628 MB made once from the
  game's files, come before the renderer, with a bar and by half of the cores (`vita_costumes::AtStart`): one thread made
  them after the renderer had the screen, 10 seconds of a fast PC. The SHA-256 of the packages, the downloads and the
  installation is the processor's own on ARMv8 (`app/src/mk9_sha256.c`).
- **The resolution** (`app/src/renut_engine/gpu/phone_quality.h`, `mk9_phone_quality`). The game always runs at 60; what
  is drawn goes down by itself, from the resolution chosen in F2 to 360p, and then to every other frame. A PC goes by
  the GPU's time; a phone's lowers its clock until the work fills the frame, so there the frames that come late decide.
  Where the fights of a session ended up is kept for the next (`mk9_quality_learned`). Online, the first two seconds of
  a fight and the waits for the other player's inputs do not count: until 1.5.1-android.5 they did, and a phone that
  did 60 alone was left at every other frame for the whole match (issue #42).
  For the processor's sake it is halved only when the game has lost a third of a second lately (1.5 % of its speed for
  good, 5 % for seven seconds), not for a late frame now and then; every frame is tried again when the drawn ones leave
  room, else every twenty seconds, forty, eighty... A halving after which the game goes as slowly as before is undone:
  most of what a fight takes the processor is the game itself, the same in a frame that is not drawn, and Android
  lowers the clock of a processor with half the work until it takes longer than it did.
- **The memory** (`SaveMemory`, `app/src/mk9_hardware.cpp`). By steps, with 6, 4 and 3 GB, and one more each time
  Android ended the game for it: smaller caches, the largest level of the large textures left out, no pipelines kept.
- **The clock** (`app/src/mk9_frame_hint.cpp`). From Android 13 on the system is told how long each frame's threads and
  the GPU took, and how long they had (ADPF): without it another port ran at 30 where it had power for 55.
- **The wait for the renderer** (`app/src/mk9_ring_wait.cpp`). Unreal's game thread turns without rest while the
  commands' ring has no room: 13 of every 16 ms in the character select, on the phone's largest core. It sleeps now.

**One Vulkan instance, once.** What the hardware is gets asked once in the process's life (`hardware::Detect`). The first
start's screen asked for it with an instance of its own while the renderer drew, and one start in eight stopped for good:
`vkDestroyInstance` in one thread and `vkCreateImage` in another waited for each other inside the driver.

## Seen on real phones

What the logs of players say of this port (not what the ports of other games found, which is above).

| Phone | GPU (driver) | Android | Version | How it went |
|---|---|---|---|---|
| Samsung SM-X236B, a tablet with 5.4 GB | Mali-G615 MC2 (r44p1) | 17 | android.4 | Two fights, 7 min 39 s: 60 frames a second, 99 % within 17 ms. It went from 480p to 720p by itself and stayed there. The GPU took 10 to 14 ms a frame, the game's thread 8 to 9.5, the renderer's 4.5; 1.25 to 1.37 GB in memory. The first loads waited 2.4 s for 56 pipelines and 3 s for 73, some 42 ms each |

## Checking it on a phone, without the game

Which pipelines a driver cannot make, which end it, what it draws wrong and how fast it is: the app can tell by itself,
with no game files (`app/src/renut_engine/gpu/render/gpu_self_test.cpp`). It makes every pipeline of the list the APK
carries and draws made-up triangles with each, with made-up constants and textures, into a tile of a picture, which it
compares with what a PC draws there. What the driver ends goes on in another process, one pipeline at a time where it
died.

- A player: "MK9 logs" > "Probar la GPU". At the end it offers to send `logs/gpu_test_<date>.txt` and its picture.
- With a cable, or in the emulator: `tools/android/gpu_test/gpu_test.py`.
- Firebase Test Lab: a "game loop" test on real phones (the action `com.google.intent.action.TEST_LOOP`; the logs' folder
  as the directory to pull).

What the PC draws is `gpu_test_reference.bin`, packed with the APK. It is made of what several right drivers draw
(`mk9 --mk9_gpu_test=seeds`: AMD's, Mesa's lavapipe) by `tools/android/gpu_test/reference.py`, which keeps for each
pipeline the made-up values they all draw alike.

## Checking it on the PC

**Playing as a phone.** `tools/android/phone_gpu/phone_gpu.py` plays the PC build with a phone's limits, features,
extensions and formats, and with Khronos' validation layer telling what that phone would not take:

```
python tools/android/phone_gpu/phone_gpu.py <report's number at vulkan.gpuinfo.org> --script input.txt --seconds 120
```

It needs the Vulkan SDK. What this PC's GPU lacks cannot be simulated: those are left out. It finds what breaks the
rules, never a driver's own bug, nor how fast the phone is. With the table of textures the validator does not check the
format each draw samples: `--game "--renut_vulkan_descriptor_indexing=false"` makes it.

`--sync` has it look for the waits missing between two uses of the same image or buffer too, which a PC may forgive and a
phone may not. With `MK9_TEST_WRONG_STAGES=1` in the environment the renderer makes one mistake of that kind on purpose:
the validator has to say so. `MK9_TRACE_PASSES=<file>` writes down the passes, and `pass_report.py` counts from it what
they read and write and how many barriers have vertices wait for pixels.

**The shaders.** `tools/android/spirv_check/run.ps1` rewrites the 19,094 shaders of the cache, and the renderer's own,
for the kinds of device (table or sets, with or without 64-bit integers, by address or from the buffer) and with the two
shaders fitted to each other, and hands each result to `spirv-val`.

**Arm's own compiler.** `tools/android/mali_check/mali_check.py` hands the phone list's 2,387 pairs of shaders, as a phone
gets them, to Mali's offline compiler (`malioc`, Arm Performance Studio, on Linux) for each GPU asked for: whether it
takes them, and the cycles they cost.

**Turnip itself.** Most of a driver for Adrenos is a compiler, and a PC runs it. `tools/android/turnip_sim/build.sh`
makes the Turnip the APK carries for Linux, with Mesa's own checks on (its asserts), over a make-believe kernel driver
that says it is any Adreno and draws nothing (Mesa's drm-shim); `tools/android/turnip_sim/run.sh 610 650 740` takes the
whole list through it as each one, with the settings of a phone: a pipeline that is NOT MADE or ENDED THE PROCESS in the
report would be so on that phone. On 2026-12-26 the 2,672 are made on every one of them. It says nothing of Qualcomm's
driver.

**The resolution's control.** `tools/android/quality_sim` plays `phone_quality.h` alone against phones made of numbers;
with `-render` or `-game`, against a processor from comfortable to too slow, with a fixed clock and with Android's.
`--mk9_test_slow_gpu=45 --mk9_phone_quality=true --renut_small_scales=true` makes the PC build's GPU take that long for a
720p frame, inside the real game.

**The start and the picker**, in the emulator: `tools/android/guard_test/guard_test.py` makes the driver die in each
place (`mk9_test_guard`) and follows what the next starts do; `tools/android/pick_test/pick_test.py` chooses a disc image
as phones with little memory do it, without the game's activity and without its process;
`tools/android/start_test/start_test.py 30` opens the game thirty times and keeps the threads' stacks of a start that
stops.

**The repair**, in the emulator too: `tools/android/repair_test/repair_test.py --game assets/game_root` takes files away,
damages them and cuts them short, before the start and in the middle of a game, and gives the repair a disc image made on
the spot from the player's own game; the files must end as the disc's, and the game must start. A phone's card wears out
and a copy gets cut: without the repair each of those was a game that always closed at the same place.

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
