# Builds the firmware with ESP-IDF 5.5. Output: build/ (never flashes).
#   ./tools/build.ps1                     incremental release build
#   ./tools/build.ps1 -Clean              full rebuild
#   ./tools/build.ps1 -Bench trace        bench build with IP29_WAKE lines, in build-bench/trace/
#   ./tools/build.ps1 -Bench inject -Inject 1..5
#                                         bench build that provokes one fault (see Kconfig
#                                         WEATHER_FAULT_INJECT), in build-bench/inject<N>/
#   ./tools/build.ps1 -Bench diag         IP29_WAKE lines plus the INFO log (NTP step and
#                                         learned clock rate), in build-bench/diag/
#   ./tools/build.ps1 -Bench offline      as diag, and the saved network goes "missing" once
#                                         the clock is set and a first clock rate is learned
#                                         (WEATHER_BENCH_OFFLINE); the station then scans for
#                                         a network name that does not exist
#   ./tools/build.ps1 -Bench offline-now  as offline, but missing right after the first
#                                         weather download (WEATHER_BENCH_OFFLINE_NOW)
# Bench builds have their own directory and sdkconfig, so the release
# configuration in build/ never picks their options up. Flash them with
# ./tools/flash_app.ps1 (application area only).
param(
  [switch]$Clean,
  [ValidateSet('', 'trace', 'inject', 'diag', 'offline', 'offline-now')][string]$Bench = '',
  [ValidateRange(0, 5)][int]$Inject = 0
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. "$PSScriptRoot/idf.ps1"
Push-Location $root
try {
  if ($Bench) {
    if ($Bench -eq 'inject' -and $Inject -eq 0) { throw '-Bench inject needs -Inject 1..5' }
    if ($Bench -ne 'inject' -and $Inject -ne 0) { throw '-Inject only goes with -Bench inject' }
    $name = if ($Bench -eq 'inject') { "inject$Inject" } else { $Bench }
    $dir = "build-bench/$name"
    New-Item -ItemType Directory -Force $dir | Out-Null
    # Trace lines are on in every bench build: they are how the result is read.
    $options = "CONFIG_WEATHER_WAKE_TRACE=y`nCONFIG_WEATHER_FAULT_INJECT=$Inject`n"
    $offline = $Bench -in 'offline', 'offline-now'
    if ($Bench -eq 'diag' -or $offline) { $options += "CONFIG_WEATHER_DIAGNOSTICS=y`n" }
    if ($offline) { $options += "CONFIG_WEATHER_BENCH_OFFLINE=y`n" }
    if ($Bench -eq 'offline-now') { $options += "CONFIG_WEATHER_BENCH_OFFLINE_NOW=y`n" }
    Set-Content "$dir/sdkconfig.bench" $options -NoNewline
    $idfArgs = @('-B', $dir, '-D', "SDKCONFIG=$dir/sdkconfig", '-D', "SDKCONFIG_DEFAULTS=sdkconfig.defaults;$dir/sdkconfig.bench")
    if ($Clean) { Invoke-idfpy @idfArgs fullclean; if ($LASTEXITCODE) { throw 'fullclean failed' } }
    Invoke-idfpy @idfArgs build
    if ($LASTEXITCODE) { throw "idf.py build failed ($LASTEXITCODE)" }
    $header = Get-Content "$dir/config/sdkconfig.h" -Raw
    if ($header -notmatch 'CONFIG_WEATHER_WAKE_TRACE 1' -or $header -notmatch "CONFIG_WEATHER_FAULT_INJECT $Inject\b" -or
        ($offline -ne ($header -match 'CONFIG_WEATHER_BENCH_OFFLINE 1')) -or
        (($Bench -eq 'offline-now') -ne ($header -match 'CONFIG_WEATHER_BENCH_OFFLINE_NOW 1'))) {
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
  if ($header -match 'CONFIG_WEATHER_WAKE_TRACE 1' -or $header -match 'CONFIG_WEATHER_FAULT_INJECT [1-9]' -or
      $header -match 'CONFIG_WEATHER_BENCH_OFFLINE(_NOW)? 1') {
    throw 'bench options are set in the release configuration: delete sdkconfig and build again'
  }
  Invoke-idfpy size
} finally {
  Pop-Location
}
