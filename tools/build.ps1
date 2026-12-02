# Builds the firmware with ESP-IDF 5.5. Output: build/ (never flashes).
#   ./tools/build.ps1                     incremental release build
#   ./tools/build.ps1 -Clean              full rebuild
#   ./tools/build.ps1 -Bench trace        bench build with IP29_WAKE lines, in build-bench/trace/
#   ./tools/build.ps1 -Bench inject -Inject 1..5
#                                         bench build that provokes one fault (see Kconfig
#                                         WEATHER_FAULT_INJECT), in build-bench/inject<N>/
# Bench builds have their own directory and sdkconfig, so the release
# configuration in build/ never picks their options up. Flash them with
# ./tools/flash_app.ps1 (application area only).
param(
  [switch]$Clean,
  [ValidateSet('', 'trace', 'inject')][string]$Bench = '',
  [ValidateRange(0, 5)][int]$Inject = 0
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. "$PSScriptRoot/idf.ps1"
Push-Location $root
try {
  if ($Bench) {
    if ($Bench -eq 'inject' -and $Inject -eq 0) { throw '-Bench inject needs -Inject 1..5' }
    if ($Bench -eq 'trace' -and $Inject -ne 0) { throw '-Inject only goes with -Bench inject' }
    $name = if ($Bench -eq 'inject') { "inject$Inject" } else { 'trace' }
    $dir = "build-bench/$name"
    New-Item -ItemType Directory -Force $dir | Out-Null
    # Trace lines are on in every bench build: they are how the result is read.
    Set-Content "$dir/sdkconfig.bench" "CONFIG_WEATHER_WAKE_TRACE=y`nCONFIG_WEATHER_FAULT_INJECT=$Inject`n" -NoNewline
    $idfArgs = @('-B', $dir, '-D', "SDKCONFIG=$dir/sdkconfig", '-D', "SDKCONFIG_DEFAULTS=sdkconfig.defaults;$dir/sdkconfig.bench")
    if ($Clean) { Invoke-idfpy @idfArgs fullclean; if ($LASTEXITCODE) { throw 'fullclean failed' } }
    Invoke-idfpy @idfArgs build
    if ($LASTEXITCODE) { throw "idf.py build failed ($LASTEXITCODE)" }
    $header = Get-Content "$dir/config/sdkconfig.h" -Raw
    if ($header -notmatch 'CONFIG_WEATHER_WAKE_TRACE 1' -or $header -notmatch "CONFIG_WEATHER_FAULT_INJECT $Inject\b") {
      throw "bench options did not reach $dir/config/sdkconfig.h"
    }
    Write-Host "Bench build '$name' in $dir (not a release: never package or ship it)."
    return
  }
  if ($Clean) { Invoke-idfpy fullclean; if ($LASTEXITCODE) { throw 'fullclean failed' } }
  Invoke-idfpy build
  if ($LASTEXITCODE) { throw "idf.py build failed ($LASTEXITCODE)" }
  # The release must not carry bench options (an edited sdkconfig would).
  $header = Get-Content 'build/config/sdkconfig.h' -Raw
  if ($header -match 'CONFIG_WEATHER_WAKE_TRACE 1' -or $header -match 'CONFIG_WEATHER_FAULT_INJECT [1-9]') {
    throw 'bench options are set in the release configuration: delete sdkconfig and build again'
  }
  Invoke-idfpy size
} finally {
  Pop-Location
}
