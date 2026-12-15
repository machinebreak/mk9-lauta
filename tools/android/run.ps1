# Runs one command line in the Android build environment (tools\android\env.ps1) from the repository root and writes
# its whole output to a log file (the same shape as tools\win\run.ps1).
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\android\run.ps1 out\android.log "cmake --build out\android-arm64"
param(
    [Parameter(Mandatory = $true, Position = 0)][string]$Log,
    [Parameter(Mandatory = $true, Position = 1)][string]$Cmd
)
. (Join-Path $PSScriptRoot 'env.ps1')
Set-Location (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
New-Item -ItemType Directory -Force (Split-Path $Log) | Out-Null
& $env:ComSpec /c "$Cmd > `"$Log`" 2>&1"
$code = $LASTEXITCODE
Get-Content $Log -Tail 40
"exit=$code"
exit $code
