# The Android emulator for testing the port without a phone (docs/android/building.md): one virtual device,
# x86_64 Android 15 (Google APIs) with the host GPU through Vulkan, created by hand (the AVD's two files), and started.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\android\emulator.ps1 -Create   # once
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\android\emulator.ps1 -Start    # boots it, waits for it
#
# No snapshots (an 8 GB RAM image filled the disk) and 4 GB of RAM (with the builds, Windows' page file grew to
# 35 GB). Needs the emulator and the system image (android sdk install emulator "system-images/android-35/google_apis/x86_64")
# and Windows' hypervisor platform (emulator -accel-check: WHPX).
#
# mk9-lauta (2026-12-22): -Start gives the game a fast clock (fastclock/fastclock.cpp, for the emulator only): this one's
# Linux reads the emulated HPET, some 20 us a read, and the game reads the clock with every render command: 13 frames a
# second in the character select where a phone runs 60. -SlowClock leaves it out.
#
# (The fast clock turns off SELinux and the filter of system calls, as setenforce 0 does: what a real phone forbids an app
# goes unseen with it. With -SlowClock they are on: a version is tried that way too, in the oldest Android and the newest.)
#
# mk9-lauta (2026-12-26): -Api 29 (or 31, 37.2...): another Android, for what of the app's depends on it: its own device
# (mk9_test_29), smaller (-DataGB 6 is enough without the game). Needs its image, as the other's. -Pages16K: an Android
# whose memory pages are of 16 KB, as the newest phones' (the image google_apis_ps16k).
param(
    [switch]$Create,
    [switch]$Start,
    [string]$Api = '35',
    [switch]$Pages16K,
    [string]$Name = $(if ($Pages16K) { "mk9_test_${Api}_16k" } elseif ($Api -eq '35') { 'mk9_test' } else { "mk9_test_$Api" }),
    [int]$DataGB = 16,
    [int]$RamMB = 4096,
    [int]$Cores = 6,
    [switch]$Wipe,
    [string]$Gpu = 'host',
    [switch]$SlowClock
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'env.ps1')
$ErrorActionPreference = 'Stop'
$avdHome = Join-Path $env:USERPROFILE '.android\avd'
$avdDir = Join-Path $avdHome "$Name.avd"
$kind = if ($Pages16K) { 'google_apis_ps16k' } else { 'google_apis' }
$image = "system-images\android-$Api\$kind\x86_64\"
if (-not (Test-Path (Join-Path $env:ANDROID_HOME $image))) { throw "no system image: $(Join-Path $env:ANDROID_HOME $image)" }

if ($Create) {
    New-Item -ItemType Directory -Force $avdDir | Out-Null
    $ini = @"
avd.ini.encoding=UTF-8
path=$avdDir
path.rel=avd\$Name.avd
target=android-$Api
"@
    [IO.File]::WriteAllText((Join-Path $avdHome "$Name.ini"), $ini.Replace("`r`n", "`n"))
    # A phone-like screen in landscape (2400x1080), the host GPU, a data partition the game's 7 GB fit in.
    $config = @"
AvdId=$Name
avd.ini.displayname=$Name
abi.type=x86_64
hw.cpu.arch=x86_64
hw.cpu.ncore=$Cores
hw.ramSize=$RamMB
vm.heapSize=512
disk.dataPartition.size=${DataGB}G
image.sysdir.1=$image
tag.id=$kind
tag.display=Google APIs
PlayStore.enabled=false
hw.gpu.enabled=yes
hw.gpu.mode=host
hw.keyboard=yes
hw.lcd.width=1080
hw.lcd.height=2400
hw.lcd.density=420
hw.initialOrientation=landscape
hw.audioInput=no
hw.audioOutput=yes
hw.camera.back=none
hw.camera.front=none
hw.sdCard=no
fastboot.forceColdBoot=yes
"@
    [IO.File]::WriteAllText((Join-Path $avdDir 'config.ini'), $config.Replace("`r`n", "`n"))
    "created $avdDir"
}

if ($Start) {
    $emulator = Join-Path $env:ANDROID_HOME 'emulator\emulator.exe'
    $logFile = Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path 'out\emulator.log'
    # -no-snapshot: no quick-boot image saved at the end (4 GB each); -Wipe: its data back to a fresh one (the disk
    # image shrinks: what the tests left goes)
    # -crash-report-mode never: after a crash of its own it asks in a window whether to send a report, and waits
    $emuArgs = @('-avd', $Name, '-gpu', $Gpu, '-crash-report-mode', 'never', '-no-snapshot', '-no-snapstorage', '-no-boot-anim', '-feature', 'Vulkan,-QuickbootFileBacked')  # (-Quickboot...: its memory would be a 4 GB file)
    if ($Wipe) { $emuArgs += '-wipe-data' }
    Start-Process -FilePath $emulator -ArgumentList $emuArgs -RedirectStandardOutput $logFile -RedirectStandardError "$logFile.err" -WindowStyle Minimized
    & adb wait-for-device
    for ($i = 0; $i -lt 180; $i++) {
        $booted = (& adb shell getprop sys.boot_completed 2>$null) -join ''
        if ($booted.Trim() -eq '1') { break }
        Start-Sleep -Seconds 2
    }
    "boot_completed=$((& adb shell getprop sys.boot_completed 2>$null) -join '')"
    & adb shell getprop ro.product.cpu.abilist
    if (-not $SlowClock) {
        $out = Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path 'out\fastclock'
        New-Item -ItemType Directory -Force $out | Out-Null
        $clang = Join-Path $env:ANDROID_NDK 'toolchains\llvm\prebuilt\windows-x86_64\bin\clang++.exe'
        $source = Join-Path $PSScriptRoot 'fastclock'
        & $clang --target=x86_64-linux-android29 -O2 -Wall -shared -fPIC -static-libstdc++ '-Wl,-soname,libfastclock.so' `
            -o "$out\libfastclock.so" "$source\fastclock.cpp" -llog
        if ($LASTEXITCODE -ne 0) { throw 'fastclock did not build' }
        & $clang --target=x86_64-linux-android29 -O2 -Wall -static-libstdc++ -o "$out\zygote" "$source\zygote.cpp"
        if ($LASTEXITCODE -ne 0) { throw 'its zygote did not build' }
        # as root (the image is a userdebug one); SELinux would keep the apps from loading a library of /data/local/tmp.
        # Until the next boot only: nothing of the image changes.
        & adb root | Out-Null
        Start-Sleep -Seconds 2
        & adb wait-for-device
        & adb push "$out\libfastclock.so" "$out\zygote" /data/local/tmp/ | Out-Null
        & adb shell ("setenforce 0; cd /data/local/tmp; chmod 755 libfastclock.so zygote; cp /system/bin/app_process64 app_process64; " +
            "chmod 755 app_process64; chcon u:object_r:zygote_exec:s0 zygote app_process64; " +
            "mount --bind app_process64 /system/bin/uncrypt && mount --bind zygote /system/bin/app_process64 && " +
            "setprop sys.boot_completed 0 && stop && start")
        for ($i = 0; $i -lt 90; $i++) {
            Start-Sleep -Seconds 2
            $booted = (& adb shell getprop sys.boot_completed 2>$null) -join ''
            if ($booted.Trim() -eq '1') { break }
        }
        "fast clock: boot_completed=$($booted.Trim()), $((& adb logcat -d -s fastclock | Select-Object -Last 1) -join '')"
    }
}
