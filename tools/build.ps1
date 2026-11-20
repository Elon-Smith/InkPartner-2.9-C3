# Builds the firmware with ESP-IDF 5.5. Output: build/ (never flashes).
#   ./tools/build.ps1            incremental build
#   ./tools/build.ps1 -Clean     full rebuild
param([switch]$Clean)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. "$PSScriptRoot/idf.ps1"
Push-Location $root
try {
  if ($Clean) { Invoke-idfpy fullclean; if ($LASTEXITCODE) { throw 'fullclean failed' } }
  Invoke-idfpy build
  if ($LASTEXITCODE) { throw "idf.py build failed ($LASTEXITCODE)" }
  Invoke-idfpy size
} finally {
  Pop-Location
}
