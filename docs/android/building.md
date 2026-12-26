# Building the Android version

The Android port (docs/android/plan.md) is the same code as the PC build: the game's translated code
(`app/generated`, platform independent), the ReXGlue SDK and the Renut renderer on Vulkan, compiled with the Android
NDK for `arm64-v8a` (phones) and, for the emulator only, `x86_64`. Everything is built on the Windows machine.

## Tools (once)

They live in `_tools` next to the `mk9-nx` folder (like LLVM for the PC build), without installers:

- `_tools\jdk17`: a JDK 17 (Microsoft's OpenJDK zip, <https://aka.ms/download-jdk/microsoft-jdk-17-windows-x64.zip>).
- `_tools\android-sdk`: the Android command-line tools
  (`commandlinetools-win-*_latest.zip` from <https://developer.android.com/studio#command-tools>, unpacked as
  `cmdline-tools\latest`), then, with the new Android CLI (`sdkmanager` is deprecated and splits `;` in PowerShell):

```powershell
$env:JAVA_HOME = "..\_tools\jdk17"
..\_tools\android-sdk\cmdline-tools\latest\bin\android.exe --sdk=..\_tools\android-sdk sdk install `
    platform-tools "platforms/android-35" "build-tools/35.0.0" "ndk/29.0.14206865"
# the emulator (optional): emulator "system-images/android-35/google_apis/x86_64"
```

CMake and Ninja are the Visual Studio Build Tools' (the PC build's). `tools\android\env.ps1` loads all of it.

Also needed from the PC build: `out\glslang\StandAlone\glslangValidator.exe` and the Linux build's shader files in
`out\renut_linux` (`tools/renut_linux_shader_cache.py`): Android embeds the very SPIR-V the PC draws with.

## Build

```powershell
# native libraries (first time: ~1 h for the ~520 translated files) and the APK, arm64
powershell -NoProfile -ExecutionPolicy Bypass -File tools\android\build_apk.ps1
# the emulator's ABI
powershell -NoProfile -ExecutionPolicy Bypass -File tools\android\build_apk.ps1 -Abi x86_64
```

Or by hand: `tools\android\run.ps1 out\android_build.log "cmake --preset android-arm64 -S app"` and
`"cmake --build out\android-arm64"`. The libraries: `out\android-arm64\libmain.so` (the game), and in
`sdk\out\android-arm64` the SDK runtime (`librexruntimerd.so`), the emulated GPU plugin and SDL3. The APK goes to
`app\android\app\build\outputs\apk\`.

The Android build never runs the code generator: it does not touch `app/mk9_manifest.toml` nor `app/generated`.

The app's two icons (the game's and "MK9 logs") are drawn from the project's logo by `tools/android/make_icons.py`, whose
output is in the repository.

## Where the app keeps its files

`Android/data/<package>/files` on the phone's shared storage (reachable over USB): `mk9.toml`, `logs`, `cache`,
`user_data` and, until the installer can read the disc image in place, `game_root` (the extracted game).

## The emulator, as fast as a phone

`tools\android\emulator.ps1 -Start` boots the emulator and gives its apps a fast clock (`tools/android/fastclock`; the
image stays as it is, it lasts until the next boot; `-SlowClock` leaves it out). Without it every read of the clock is a
trip out of the virtual machine, 7 to 20 us: under Windows' hypervisor platform the virtual CPUs have their time stamp
counters seconds apart, so its Linux drops them and reads the emulated HPET. The game reads the clock with every render
command: 13 frames a second in the character select, where the same APK now runs at 60.

The fast clock turns Android's security off (`setenforce 0`: SELinux, and with it the filter of system calls every app
gets from Android). A phone has both, and a call the filter does not know ends the app on the spot. Each version has to
be played with `-SlowClock` too, slow as it is, and the log looked at for what was denied:

```
adb shell getenforce                                        # Enforcing
adb logcat -d | grep -i "avc: *denied.*untrusted_app\|SIGSYS\|FATAL"      # nothing
```

It lists its own keyboard as a controller, which almost no phone has: until 2026-12-26 a phone was shown a keyboard's keys
in the game's menus ("J Select"), and the emulator an Xbox's. `--mk9_test_no_controllers=true` leaves it out: the menus,
the options and a room have to be gone through like that, with taps (`adb shell input tap`, `swipe`).

`-Pages16K` boots an Android whose memory comes in pages of 16 KB, as the newest phones can (a device of its own,
`mk9_test_37.2_16k` with `-Api 37.2`: Android 17's image comes with both). Nothing can be mapped 4 KB further on there, which is what the console's view of the physical memory
at 0xE0000000 needs: on those phones no memory is given out at that view (`rex::memory::detail::PhysicalFourKilobyteView`).
Before 2026-12-26 the game started there, its music played and its picture stayed black.

`-Api N` boots another Android (29 to 37.2). Android 10's and 11's cannot run the game's renderer (the emulator's graphics
drivers of 2019 and 2020: the GPU's test closed one and froze the other): the app, the installer, the picker and "MK9
logs" can be checked there, with the x86_64 APK. The arm64 one ends at once on Android 11's: its ARM translator does not
know an instruction that every phone has (`fcvtzs s5, s5`).

Android 17 ends an app that takes more memory than its share of the phone's (every app, whatever it was built for): with
4 GB, 3 GB of its own memory in front and 2 GB behind another app. The game takes well under 1 GB there. A smaller share can
be given to it while it runs, to see that its next start says that the memory ran out, and saves it from then on
(`LastExit.java`, `StartGuard.java`); the end comes half a minute after:

```
adb shell am memory-limiter status
adb shell am memory-limiter manual $(adb shell pidof site.lauta.mk9) 260MB     # (without the unit, bytes)
```

`-Wipe` starts it over (its disk only grows: 7 GB of the game and what each run leaves). The app and the game have to be
put there again, and the game's folder given to the app, whose user `ls -la` tells (`u0_a209` here):

```
adb install -r app/android/app/build/outputs/apk/release/app-release.apk      # and open it once: it makes its folder
adb push assets/game_root /sdcard/Android/data/site.lauta.mk9/files/
adb shell chown -R u0_a209:ext_data_rw /data/media/0/Android/data/site.lauta.mk9/files/game_root
```

The arm64 APK, the one the players get, runs there too through the emulator's ARM translator: 60 frames a second in the
menus, some 35 in a fight, and minutes of loading. It is the way to check the ARM code against the PC without a phone: a
room between both with `--mk9_net_timeout_s=240` on each side (the session's greeting waits that long for the one that
loads) and scripts by frames (`--mk9_input_script_frames=true`); the PC's log counts the frames whose state was equal
(`frames' sync checked`) and says `DESYNC` at the first that was not.

## Old processors

The APK is built for ARMv8.0, what a Cortex-A53 or an A73 understands. One instruction of a later version, in any
library, ends the game as it opens on those phones alone, and neither the emulator nor a new phone tells. The check, on
the build's own library (with the functions' names) and on whatever else the APK carries:

```
python -X utf8 tools/android/isa_check.py out/android-arm64/libmain.so app/android/prebuilt/arm64-v8a/libvulkan_freedreno.so
```

What it lists may only be in functions that ask the kernel first what the processor has: the compiler's `__aarch64_*`
(atomics) and mbedTLS' `mbedtls_aesce_*`.

## The profile

A phone's slow cores spend much of the game's thread waiting for code to come from memory: 55 MB of it, of which a fight
runs a small part, spread all over. A build made with a profile (what the game really runs, and how often) puts the busy
code together and the rest aside, and lays out each function for the way it usually goes. The numbers do not change: the
translated code keeps `-ffp-model=strict`.

```powershell
# 1. the build that counts, in a folder of its own (out\android-x86_64-pgo), for the emulator
powershell -NoProfile -ExecutionPolicy Bypass -File tools\android\build_apk.ps1 -Abi x86_64 -Release -Pgo make
# 2. play in the emulator: Arcade, a tag ladder, Story, two players, an online fight, and each way of drawing
#    (--mk9_graphics_config=1, 2 and 3); it writes its counts every minute ("[pgo]" in the log), a file for each start
# 3. the counts, merged into out\pgo\mk9.profdata
python -X utf8 tools\android\pgo.py
# 4. the real build, with it
powershell -NoProfile -ExecutionPolicy Bypass -File tools\android\build_apk.ps1 -Release -Pgo use
```

What was never run is taken for code nobody uses and goes to the far end: a way of drawing left out of the counts would
be the slow one on the phones that need it. (The emulator closes by itself after some 45 minutes of playing: it has to
be started again before that.)

One profile serves both ABIs: the counts are taken on the compiler's own representation of the code, before anything of
the processor's (`-mllvm -disable-preinline` on both sides). A function that changed after the profile was made is
compiled as without one. The profile comes from the translated game: it is not in the repository, like `app/generated`.

In the emulator the profiled build takes 8 % less of the game's thread and 6 % less of the one that prepares the draws; the
thread that speaks to the driver, the same. What a phone gains more of, the code it no longer waits for (what runs often is
in 2 MB of the 56), no PC can tell.

## The same fight, frame by frame

`tools/android/replay_test/replay_test.py` plays an online session recorded on a PC (`--mk9_net_record=true`) back on a
phone or in the emulator, and compares the game's state in every frame with the recording's: what a change of the
compiler, of its options or of the translated code has to pass before that build plays against PCs. As the fight is
always the same, it also tells what each thread takes, to compare two builds.

```
powershell -NoProfile -ExecutionPolicy Bypass -File tools\online\pair_test.ps1 -Seconds 150 -Extra "--mk9_net_record=true --mk9_test_chaos=31"
python -X utf8 tools/android/replay_test/replay_test.py out/pc/logs/session_<date>_p1.mk9net
```

On a PC: `mk9.exe --mk9_net_replay=<file> --user_data_root=<an empty folder>`. The empty folder is a must: a session
starts from a saved game made anew, and so do the replays opened from the menu; with the folder's own (its unlocked
characters and costumes) the character select is another, and the playback goes another way before the fight.

That never goes back in time, and an online fight in the emulator does not either: it is always the late one, and the
other machine does the rollbacks. For the phone's own, two lines in the app's `mk9.toml` (Android's `am` cannot pass an
argument with commas) and a fight in Arcade:

```
mk9_synctest = "5600,12,6"
mk9_timeline_foreign = false
```

From frame 5600 on, every 12 frames the last 6 run again and their memory is compared; the log's `[synctest]` line says
`0 differed` (2026-12-26, the ARM build in the emulator: 100 rollbacks, 594 frames, 0 differed).

## Turnip (Adreno)

The arm64 APK carries Mesa's Turnip (`app/android/prebuilt/arm64-v8a/libvulkan_freedreno.so`) and libadrenotools'
hooks (built from `app/thirdparty/libadrenotools` with the app). On an Adreno whose own driver cannot draw the game, or
closed it, the renderer loads Turnip instead (`src/mk9_gpu_driver_android.cpp`); the Adreno 710, 720, 722 and 725 start
with it. Which one is in use is one of the ways to draw that the watched start goes through (`gpus.md`, "The start,
watched"; F2 > Gráficos > "Forma de dibujar"); `mk9_gpu_driver = system|turnip` ties the game to one.

## The phones' GPUs

What each family of GPU lacks, what the renderer does about it and how to play the PC build as one of them, with the
validation layer: `gpus.md`.

To build Turnip again (another Mesa release), in WSL: `tools/android/build_turnip.sh [version]` (what it needs is at
its top).
