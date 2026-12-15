# Loads the Android build environment of the port into the current PowerShell session: the JDK 17 and the Android
# SDK + NDK in _tools next to the repository folder (tools\android\setup.ps1 installs them there), and the single
# CMake + Ninja of the Visual Studio Build Tools that the Windows build already uses (no MSVC environment: the NDK's
# clang targets Android by itself).
#
#   . tools\android\env.ps1
#
# Override the locations with $env:MK9_JAVA_HOME, $env:MK9_ANDROID_HOME, $env:MK9_ANDROID_NDK, $env:SA2_VSDIR or
# $env:SA2_CMAKE_DIR if yours differ.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$tools = Join-Path $root '..\_tools'
$java = if ($env:MK9_JAVA_HOME) { $env:MK9_JAVA_HOME } else { Join-Path $tools 'jdk17' }
$sdk = if ($env:MK9_ANDROID_HOME) { $env:MK9_ANDROID_HOME } else { Join-Path $tools 'android-sdk' }
$ndk = if ($env:MK9_ANDROID_NDK) { $env:MK9_ANDROID_NDK } else { Join-Path $sdk 'ndk\29.0.14206865' }
$vs = if ($env:SA2_VSDIR) { $env:SA2_VSDIR } else { 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools' }
if (-not $env:SA2_VSDIR -and -not (Test-Path (Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake'))) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere) {
        $found = & $vswhere -latest -products * -property installationPath
        if ($found) { $vs = $found | Select-Object -First 1 }
    }
}
$cm = if ($env:SA2_CMAKE_DIR) { $env:SA2_CMAKE_DIR } else { Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake' }

foreach ($p in @(@($java, 'bin\java.exe'), @($sdk, 'platform-tools\adb.exe'), @($ndk, 'build\cmake\android.toolchain.cmake'),
                 @($cm, 'CMake\bin\cmake.exe'), @($cm, 'Ninja\ninja.exe'))) {
    if (-not (Test-Path (Join-Path $p[0] $p[1]))) { throw "missing: $(Join-Path $p[0] $p[1]) (tools\android\setup.ps1)" }
}
$env:JAVA_HOME = (Resolve-Path $java).Path
$env:ANDROID_HOME = (Resolve-Path $sdk).Path
$env:ANDROID_SDK_ROOT = $env:ANDROID_HOME
$env:ANDROID_NDK = (Resolve-Path $ndk).Path
$env:ANDROID_NDK_HOME = $env:ANDROID_NDK
if (-not $env:MK9_ANDROID_ENV_LOADED) {
    $env:PATH = "$env:JAVA_HOME\bin;$env:ANDROID_HOME\platform-tools;$env:ANDROID_HOME\cmdline-tools\latest\bin;" +
                "$cm\CMake\bin;$cm\Ninja;$env:PATH"
    $env:MK9_ANDROID_ENV_LOADED = '1'
}
$ErrorActionPreference = 'Continue'
