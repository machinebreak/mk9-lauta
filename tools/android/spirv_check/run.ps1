# Checks the shader cache as each kind of phone gets it (spirv_check.cpp, docs/android/gpus.md): builds the check and
# runs it on the PC build's cache (out\pc, which the game writes at its first start on Vulkan).
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\android\spirv_check\run.ps1 [-Sdk C:\VulkanSDK\1.4.x]
param(
    [string]$Sdk = $env:VULKAN_SDK
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
if (-not $Sdk) { $Sdk = Join-Path (Split-Path $root) '_tools\vulkan-sdk' }
$out = Join-Path $root 'out\spirv_check'
New-Item -ItemType Directory -Force $out | Out-Null
$smolv = Split-Path (Get-ChildItem (Join-Path $root 'app\thirdparty') -Recurse -Filter smolv.h | Select-Object -First 1).FullName
. (Join-Path $root 'tools\win\env.ps1')
Push-Location $out
try {
    clang-cl /nologo /O2 /EHsc /std:c++20 /D_CRT_SECURE_NO_WARNINGS "/I$smolv" "/I$Sdk\Include" "/I$root\app\src" `
        "/I$root\app\thirdparty\plume" "/I$root\out\pc\renut_gpu\host_shaders" `
        "$PSScriptRoot\spirv_check.cpp" "$root\app\src\renut_engine\gpu\render\spirv_adapt.cpp" "$smolv\smolv.cpp" /Fe:spirv_check.exe
    if ($LASTEXITCODE) { throw 'spirv_check did not build' }
} finally { Pop-Location }
$cache = Get-ChildItem (Join-Path $root 'out\pc\cache') -Filter 'shaders_SPIR-V_*.bin' | Sort-Object LastWriteTime | Select-Object -Last 1
if (-not $cache) { throw 'no SPIR-V cache in out\pc\cache: start the PC build once on Vulkan' }
& "$out\spirv_check.exe" "$root\out\pc\renut_gpu\shader_cache.cpp" $cache.FullName "$Sdk\Bin\SPIRV-Tools-shared.dll"
exit $LASTEXITCODE
