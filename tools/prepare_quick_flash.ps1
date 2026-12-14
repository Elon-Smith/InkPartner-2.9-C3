# Developer action only: update the package after firmware changes, never per device.
#   ./tools/prepare_quick_flash.ps1 [-Cc path\to\gcc.exe]
# A native gcc builds the resource checker; without -Cc it uses WEATHER_HOST_CC,
# the gcc next to WEATHER_HOST_CXX, or gcc on PATH. It is looked up before the
# firmware build, so a missing compiler fails in seconds, not after the build.
param([string]$Cc = $env:WEATHER_HOST_CC)
$ErrorActionPreference = 'Stop'
if (-not $Cc -and $env:WEATHER_HOST_CXX) {
  $sibling = Join-Path (Split-Path $env:WEATHER_HOST_CXX) 'gcc.exe'
  if (Test-Path $sibling) { $Cc = $sibling }
}
if (-not $Cc) { $Cc = (Get-Command gcc -ErrorAction SilentlyContinue).Source }
if (-not $Cc -or -not (Test-Path $Cc)) {
  throw 'Host gcc not found: pass -Cc path\to\gcc.exe, set WEATHER_HOST_CC, or add gcc to PATH. Existing package unchanged.'
}
$env:WEATHER_HOST_CC = $Cc
& "$PSScriptRoot/build.ps1"
if ($LASTEXITCODE) { throw 'Build failed; existing package unchanged' }
& "$PSScriptRoot/flash.ps1" -Port COM1 -CheckOnly
& python "$PSScriptRoot/flash_package.py"
if ($LASTEXITCODE) { throw 'Package preparation failed' }
