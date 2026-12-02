# Everything that can be checked without a device, in one command:
#   ./tools/check.ps1 [-Cxx path\to\g++.exe] [-SkipBuild]
# 1. release firmware build (also verifies no bench option is set),
# 2. host tests against the real sources (golden traces and frames),
# 3. Python tests of the tools (skill scripts, power capture, serial record;
#    the one-click flasher's package is only checked for freshness),
# 4. tests/golden must be unchanged.
# It never opens a serial port. Real-screen, network and power checks are
# separate (docs/BUILD.md).
param(
  [string]$Cxx = $env:WEATHER_HOST_CXX,
  [switch]$SkipBuild
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $Cxx) { $Cxx = (Get-Command g++ -ErrorAction SilentlyContinue).Source }
if (-not $Cxx) { throw 'g++ not found: pass -Cxx or set WEATHER_HOST_CXX' }
Push-Location $root
try {
  if (-not $SkipBuild) {
    Write-Host '== firmware build'
    & "$PSScriptRoot/build.ps1"
  }
  Write-Host '== host tests'
  & "$PSScriptRoot/host_tests.ps1" -Cxx $Cxx
  Write-Host '== tool tests'
  . "$PSScriptRoot/idf.ps1"   # the ESP-IDF Python (pyserial, esptool)
  foreach ($suite in @('test_skill_scripts.py', 'test_power_tools.py', 'test_serial_soak.py')) {
    if (-not (Test-Path "tools/$suite")) { continue }  # the Skill's tests are not in every checkout
    & python -X utf8 -m unittest discover -s tools -p $suite
    if ($LASTEXITCODE) { throw "tool tests failed: $suite" }
  }
  # The one-click flasher's tests read the prebuilt package, which is tied to
  # the source fingerprint. A stale package is reported, not treated as a
  # code failure: refresh it with tools/prepare_quick_flash.ps1 before use.
  $quick = & python -X utf8 -m unittest discover -s tools -p 'test_quick_flash.py' 2>&1 | Out-String
  if ($LASTEXITCODE) {
    if ($quick -match 'prepare_quick_flash') {
      Write-Warning 'quick-flash package is older than the source: run tools/prepare_quick_flash.ps1 before using the one-click flasher'
    } else {
      Write-Host $quick
      throw 'tool tests failed: test_quick_flash.py'
    }
  }
  $golden = git status --porcelain -- tests/golden
  if ($golden) { throw "tests/golden changed:`n$golden" }
  Write-Host 'All checks passed (no device was accessed).'
} finally {
  Pop-Location
}
