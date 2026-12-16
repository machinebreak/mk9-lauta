# The Android emulator for testing the port without a phone (docs/android/building.md): one virtual device,
# x86_64 Android 15 (Google APIs) with the host GPU through Vulkan, created by hand (the AVD's two files), and started.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\android\emulator.ps1 -Create   # once
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\android\emulator.ps1 -Start    # boots it, waits for it
#
# No snapshots (an 8 GB RAM image filled the disk) and 4 GB of RAM (with the builds, Windows' page file grew to
# 35 GB). Needs the emulator and the system image (android sdk install emulator "system-images/android-35/google_apis/x86_64")
# and Windows' hypervisor platform (emulator -accel-check: WHPX).
param(
    [switch]$Create,
    [switch]$Start,
    [string]$Name = 'mk9_test',
    [int]$DataGB = 16,
    [int]$RamMB = 4096,
    [int]$Cores = 6,
    [switch]$Wipe
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'env.ps1')
$ErrorActionPreference = 'Stop'
$avdHome = Join-Path $env:USERPROFILE '.android\avd'
$avdDir = Join-Path $avdHome "$Name.avd"
$image = 'system-images\android-35\google_apis\x86_64\'
if (-not (Test-Path (Join-Path $env:ANDROID_HOME $image))) { throw "no system image: $(Join-Path $env:ANDROID_HOME $image)" }

if ($Create) {
    New-Item -ItemType Directory -Force $avdDir | Out-Null
    $ini = @"
avd.ini.encoding=UTF-8
path=$avdDir
path.rel=avd\$Name.avd
target=android-35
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
tag.id=google_apis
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
    $emuArgs = @('-avd', $Name, '-gpu', 'host', '-no-snapshot', '-no-snapstorage', '-no-boot-anim', '-feature', 'Vulkan')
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
}
