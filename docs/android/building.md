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

## Where the app keeps its files

`Android/data/<package>/files` on the phone's shared storage (reachable over USB): `mk9.toml`, `logs`, `cache`,
`user_data` and, until the installer can read the disc image in place, `game_root` (the extracted game).

## The emulator, as fast as a phone

`tools\android\emulator.ps1 -Start` boots the emulator and gives its apps a fast clock (`tools/android/fastclock`; the
image stays as it is, it lasts until the next boot; `-SlowClock` leaves it out). Without it every read of the clock is a
trip out of the virtual machine, 7 to 20 us: under Windows' hypervisor platform the virtual CPUs have their time stamp
counters seconds apart, so its Linux drops them and reads the emulated HPET. The game reads the clock with every render
command: 13 frames a second in the character select, where the same APK now runs at 60.

The arm64 APK, the one the players get, runs there too through the emulator's ARM translator: 60 frames a second in the
menus, some 35 in a fight, and minutes of loading. It is the way to check the ARM code against the PC without a phone: a
room between both with `--mk9_net_timeout_s=240` on each side (the session's greeting waits that long for the one that
loads) and scripts by frames (`--mk9_input_script_frames=true`); the PC's log counts the frames whose state was equal
(`frames' sync checked`) and says `DESYNC` at the first that was not.

## Turnip (Adreno)

The arm64 APK carries Mesa's Turnip (`app/android/prebuilt/arm64-v8a/libvulkan_freedreno.so`) and libadrenotools'
hooks (built from `app/thirdparty/libadrenotools` with the app). On an Adreno whose own driver cannot draw the game, or
is one of 2019-2021 without 64-bit integers in shaders (most of the 6xx: `gpus.md`), the renderer loads Turnip instead
(`src/mk9_gpu_driver_android.cpp`; `mk9_gpu_driver = auto|system|turnip`, Opciones > Gráficos on an Adreno). When Turnip
makes no device, and after two starts with it in a row that do not reach the game's frames (`turnip_start.txt` in the
app's folder), the game keeps to the system's driver.

## The phones' GPUs

What each family of GPU lacks, what the renderer does about it and how to play the PC build as one of them, with the
validation layer: `gpus.md`.

To build Turnip again (another Mesa release), in WSL: `tools/android/build_turnip.sh [version]` (what it needs is at
its top).
