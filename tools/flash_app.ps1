# Writes ONLY the application (0x10000) of a build directory. The bootloader,
# partition table, NVS (0x9000) and LittleFS (0x1C0000: fonts, /config.json)
# are not touched, so Wi-Fi and page settings on the device are kept.
#   ./tools/flash_app.ps1 -Port COM23                          release build in build/
#   ./tools/flash_app.ps1 -Port COM23 -BuildDir build-bench/trace
#   ./tools/flash_app.ps1 -Port COM23 -CheckOnly               validate without opening the port
# For bench builds (./tools/build.ps1 -Bench ...), which share the release
# bootloader and partition table. Use flash.ps1 when the bootloader changed.
param(
  [Parameter(Mandatory = $true)][string]$Port,
  [string]$BuildDir = 'build',
  [int]$Baud = 460800,
  [switch]$CheckOnly
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. "$PSScriptRoot/idf.ps1"
Push-Location $root
try {
  $appPath = Join-Path $BuildDir 'weather_epaper.bin'
  if (-not (Test-Path $appPath)) { throw "No application image in $BuildDir (build first)" }
  $app = (Get-Item $appPath).Length
  if ($app -gt 0x1B0000) { throw "Application too large: $app bytes" }

  # Same layout as the device, or the image would land on the wrong partition.
  $table = & python "$env:IDF_PATH/components/partition_table/gen_esp32part.py" (Join-Path $BuildDir 'partition_table/partition-table.bin') 2>$null
  $layout = ($table | Where-Object { $_ -notmatch '^#' }) -join "`n"
  foreach ($needle in @('nvs,data,nvs,0x9000,24K', 'factory,app,factory,0x10000,1728K', 'spiffs,data,spiffs,0x1c0000,2304K')) {
    if ($layout -notmatch [regex]::Escape($needle)) { throw "Partition table mismatch, missing: $needle`n$layout" }
  }
  if ($CheckOnly) {
    Write-Host "Validation passed ($appPath, $app bytes). No device accessed."
    return
  }
  Write-Host "Writing $appPath ($app bytes) to 0x10000 on $Port; nothing else is written."
  & python -m esptool --chip esp32c3 -p $Port -b $Baud --before default_reset --after hard_reset `
    write_flash --flash_mode keep --flash_freq keep --flash_size keep 0x10000 $appPath
  if ($LASTEXITCODE) { throw "esptool failed ($LASTEXITCODE)" }
} finally {
  Pop-Location
}
