# Builds the overlay's preview (tools/ui_preview/preview.cpp): the screens drawn to a PNG without the game. Needs the
# Windows build (out\pc) and its SDK (sdk\out\win-amd64). The objects are kept: a second build only compiles what changed.
param([switch]$Clean)
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
. (Join-Path $root 'tools\win\env.ps1')
Set-Location $root
$out = Join-Path $root 'out\ui_preview'
if ($Clean -and (Test-Path $out)) { Remove-Item -Recurse -Force $out }
New-Item -ItemType Directory -Force $out | Out-Null
$sdk = 'sdk\out\win-amd64'
$sources = @('tools\ui_preview\preview.cpp', 'tools\ui_preview\mocks.cpp', 'tools\ui_preview\scenes.cpp',
             'app\src\mk9_package.cpp') +
           @(Get-ChildItem app\src\ui\*.cpp | ForEach-Object { 'app\src\ui\' + $_.Name }) +
           @(Get-Content tools\ui_preview\sources.txt | Where-Object { $_ -and $_ -notmatch '^#' }) +
           @('imgui.cpp', 'imgui_draw.cpp', 'imgui_tables.cpp', 'imgui_widgets.cpp' | ForEach-Object { "app\thirdparty\imgui\$_" })
$version = ([regex]::Match((Get-Content -Raw app\CMakeLists.txt), 'set\(MK9_LAUTA_VERSION "([^"]+)"\)')).Groups[1].Value
$flags = @('-std=gnu++23', '-O1', '-g', '-Xclang', '-gcodeview', '-D_DLL', '-D_MT', '-Xclang', '--dependent-lib=msvcrt',
           '-DNOMINMAX', '-DWIN32_LEAN_AND_MEAN', '-DMK9_UI_PREVIEW=1', "-DMK9_LAUTA_VERSION=\`"$version\`"", '-DMK9_ANDROID_BUILD=99',
           '-DSPDLOG_COMPILED_LIB', '-DSPDLOG_FMT_EXTERNAL', '-DSA2_RENUT_RENDERER=1',
           '-Iapp\thirdparty\imgui', '-Iapp', '-Iapp\src', '-Iapp\generated\default', '-Iapp\thirdparty\plume', '-Isdk\include',
           '-Iout\pc\rexglue-sdk\include', '-Isdk\thirdparty\fmt\include', '-Isdk\thirdparty\spdlog\include',
           '-Isdk\thirdparty\sdl3\include', '-Iout\pc\rexglue-sdk\thirdparty\sdl3\include-revision', '-Iout\pc\builtin_config',
           '-Isdk\thirdparty\simde', '-Isdk\thirdparty\inja\third_party\include', '-Itools\ui_preview', '-Isdk\thirdparty\xxHash', '-isystem', 'sdk\thirdparty\tomlplusplus\include',
           '-Wno-deprecated-declarations')
$newest = (Get-ChildItem app\src\ui\*.h, app\src\online\*.h, app\src\*.h, tools\ui_preview\*.h | Sort-Object LastWriteTime | Select-Object -Last 1).LastWriteTime
$objects = @()
$jobs = @()
foreach ($s in $sources) {
    $obj = Join-Path $out (($s -replace '[\\/:]', '_') + '.obj')
    $objects += $obj
    $stale = -not (Test-Path $obj) -or (Get-Item $obj).LastWriteTime -lt (Get-Item $s).LastWriteTime
    if (-not $stale -and $s -notmatch 'imgui' -and (Get-Item $obj).LastWriteTime -lt $newest) { $stale = $true }
    if (-not $stale) { continue }
    $argv = $flags + @('-c', $s, '-o', $obj)
    $process = Start-Process clang++ -ArgumentList ($argv -join ' ') -NoNewWindow -PassThru -RedirectStandardError "$obj.log"
    $null = $process.Handle  # kept open: without it the exit code is lost
    $jobs += [pscustomobject]@{ Source = $s; Process = $process }
    while (@($jobs | Where-Object { -not $_.Process.HasExited }).Count -ge 10) { Start-Sleep -Milliseconds 60 }
}
$failed = $false
foreach ($j in $jobs) {
    $j.Process.WaitForExit()
    $log = Join-Path $out (($j.Source -replace '[\\/:]', '_') + '.obj.log')
    if ($j.Process.ExitCode -ne 0) { $failed = $true; "== $($j.Source)"; Get-Content $log | Select-String -Pattern 'error' -Context 0, 4 | Select-Object -First 8 }
}
if ($failed) { exit 1 }
$exe = Join-Path $out 'ui_preview.exe'
$link = $objects + @("$sdk\rexruntimerd.lib", "$sdk\spdlogrd.lib", "$sdk\fmtrd.lib", "$sdk\SDL3-staticrd.lib", '-luser32', '-lgdi32', '-lwinmm', '-limm32', '-lole32', '-loleaut32', '-lversion', '-luuid', '-ladvapi32', '-lsetupapi', '-lshell32', '-lhid', '-ldinput8', '-ldxguid', '-lkernel32', '-lwinhttp', '-lcrypt32', '-lbcrypt')
& clang++ -fuse-ld=lld-link -o $exe @link *> (Join-Path $out 'link.log')
if ($LASTEXITCODE -ne 0) { Get-Content (Join-Path $out 'link.log') | Select-String 'error|undefined' | Select-Object -First 30; exit 1 }
foreach ($dll in Get-ChildItem out\pc\*.dll) { if (-not (Test-Path (Join-Path $out $dll.Name)) -or $dll.LastWriteTime -gt (Get-Item (Join-Path $out $dll.Name)).LastWriteTime) { Copy-Item $dll.FullName $out } }
"built $exe"
