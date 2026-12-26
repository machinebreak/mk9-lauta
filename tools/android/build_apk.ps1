# Builds MK9 by Lauta's Android APK (docs/android/plan.md): the native libraries with CMake (presets android-arm64 /
# android-x86_64 of app/CMakePresets.json), then the APK with Gradle (app/android), which only packages them.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\android\build_apk.ps1                 # arm64, debug APK
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\android\build_apk.ps1 -Abi x86_64     # the emulator
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\android\build_apk.ps1 -NoNative       # repackage only
#   ... -Pgo make|use|off        # profile-guided (docs/android/building.md, "The profile"); it stays for the next builds
#
# The APK: app\android\app\build\outputs\apk\<debug|release>\. Debug builds are signed with the SDK's debug key; the
# release key is kept outside the repository (never committed).
param(
    [ValidateSet('arm64-v8a', 'x86_64')][string[]]$Abi = @('arm64-v8a'),
    [switch]$Release,
    [switch]$NoNative,
    [ValidateSet('', 'make', 'use', 'off')][string]$Pgo = '',
    [int]$Jobs = 8
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'env.ps1')
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
Set-Location $root

$targets = @{
    'arm64-v8a' = @{ Preset = 'android-arm64'; Triple = 'aarch64-linux-android'; Sdk = 'android-arm64' }
    'x86_64'    = @{ Preset = 'android-x86_64'; Triple = 'x86_64-linux-android'; Sdk = 'android-x86_64' }
}
if (-not $NoNative) {
    # mk9-lauta (2026-12-26): this build never runs the code generator: a hook written since it last ran is reached only
    # if its callers' code already calls it by the name a hook takes
    & python -X utf8 (Join-Path $root 'tools\direct_calls.py') --check
    if ($LASTEXITCODE -ne 0) { throw 'a hook nobody would reach, or calls that are not direct: tools/direct_calls.py --redo' }
}
$jni = Join-Path $root 'app\android\app\build\jniLibs'
foreach ($a in $Abi) {
    $t = $targets[$a]
    $out = Join-Path $root "out\$($t.Preset)"
    if ($Pgo -eq 'make') { $out += '-pgo' }  # the build that counts has a folder of its own
    if (-not $NoNative) {
        if ($Pgo -or -not (Test-Path (Join-Path $out 'build.ninja'))) {
            $more = @(if ($Pgo) { "-DMK9_PGO=$Pgo" })
            & cmake --preset $t.Preset -S app -B $out -Wno-dev @more
            if ($LASTEXITCODE -ne 0) { throw "cmake configure ($($t.Preset)) failed" }
        }
        & cmake --build $out -j $Jobs
        if ($LASTEXITCODE -ne 0) { throw "native build ($($t.Preset)) failed" }
    }
    $dst = Join-Path $jni $a
    if (Test-Path $dst) { Remove-Item -Recurse -Force $dst }
    New-Item -ItemType Directory -Force $dst | Out-Null
    $sdkOut = Join-Path $root "sdk\out\$($t.Sdk)"
    $libs = @(
        (Join-Path $out 'libmain.so'),
        (Join-Path $sdkOut 'librexruntimerd.so'),
        (Join-Path $sdkOut 'librexgpu-xenosrd.so'),
        (Join-Path $env:ANDROID_NDK "toolchains\llvm\prebuilt\windows-x86_64\sysroot\usr\lib\$($t.Triple)\libc++_shared.so")
    )
    # SDL3's shared library (libSDL3rd.so in RelWithDebInfo builds: the SDK's library suffix applies to it too)
    $libs += (Join-Path $sdkOut 'libSDL3rd.so')
    if ($a -eq 'arm64-v8a') {
        # mk9-lauta (2026-12-16): Mesa's Turnip for Adrenos whose own driver falls short, and libadrenotools' hooks,
        # which its loader takes from the app's native library folder (src/mk9_gpu_driver_android.cpp)
        $libs += (Join-Path $root 'app/android/prebuilt/arm64-v8a/libvulkan_freedreno.so')
        $hooks = Join-Path $out 'thirdparty\libadrenotools\src\hook'
        foreach ($hook in 'libhook_impl.so', 'libmain_hook.so', 'libfile_redirect_hook.so', 'libgsl_alloc_hook.so') {
            $libs += (Join-Path $hooks $hook)
        }
    }
    foreach ($lib in $libs) {
        if (-not $lib -or -not (Test-Path $lib)) { throw "missing native library: $lib" }
        Copy-Item $lib $dst
    }
    "{0}: {1}" -f $a, ((Get-ChildItem $dst | ForEach-Object { '{0} ({1:n1} MB)' -f $_.Name, ($_.Length / 1MB) }) -join ', ')
}

# mk9-lauta (2026-12-23): the APK's assets: the list of pipelines the renderer makes ahead, while a fight loads
# (render/pipeline.cpp): the one tools/android/pipeline_list.py cuts out of the PC's, or the PC's whole (a phone then
# makes some 1,200 for a fight that asks for 100). 5 MB, 110 KB once compressed.
$assets = Join-Path $root 'app\android\app\build\mk9Assets'
New-Item -ItemType Directory -Force $assets | Out-Null
$list = Join-Path $root 'out\pc\pipeline_list.bin'
$cut = Join-Path $root 'out\pc\pipeline_list_phone.bin'
if (Test-Path $cut) { Copy-Item $cut (Join-Path $assets 'pipeline_list.bin') } elseif (Test-Path $list) {
    Copy-Item $list $assets
    Write-Warning 'no pipeline_list_phone.bin in out\pc (tools\android\pipeline_list.py): the APK takes the whole list of the PC'
} elseif (-not (Test-Path (Join-Path $assets 'pipeline_list.bin'))) {
    Write-Warning 'no pipeline_list.bin in out\pc: on a phone the first fights will build their pipelines as they go (stutter)'
}

# mk9-lauta (2026-12-25): what a PC's GPU draws in the GPU's test (render/gpu_self_test.h), made by
# tools/android/gpu_test/reference.py: without it the test only says what the driver cannot make
$reference = Join-Path $root 'out\pc\gpu_test_reference.bin'
if (Test-Path $reference) { Copy-Item $reference $assets } else { Write-Warning 'no gpu_test_reference.bin in out\pc' }

Set-Location (Join-Path $root 'app\android')
$task = if ($Release) { 'assembleRelease' } else { 'assembleDebug' }
& .\gradlew.bat $task "-Pmk9.abis=$($Abi -join ',')" --no-daemon --console=plain
if ($LASTEXITCODE -ne 0) { throw "gradle $task failed" }
Get-ChildItem (Join-Path $root 'app\android\app\build\outputs\apk') -Recurse -Filter '*.apk' |
    ForEach-Object { '{0} ({1:n1} MB)' -f $_.FullName, ($_.Length / 1MB) }
