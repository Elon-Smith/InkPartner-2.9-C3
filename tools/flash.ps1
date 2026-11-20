# Writes bootloader (0x0), partition table (0x8000) and application (0x10000).
# NVS (0x9000) and LittleFS (0x1C0000: fonts and /config.json) are never
# written, so Wi-Fi/weather settings and fonts on the device are kept.
#   ./tools/flash.ps1 -Port COM8 [-Monitor]
#   ./tools/flash.ps1 -Port COM8 -CheckOnly  validates artifacts without opening the port
param(
  [Parameter(Mandatory = $true)][string]$Port,
  [int]$Baud = 460800,
  [switch]$Monitor,
  [switch]$CheckOnly
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. "$PSScriptRoot/idf.ps1"
Push-Location $root
try {
  $flashArgs = Get-Content build/flash_args -ErrorAction Stop
  $images = $flashArgs | Where-Object { $_ -match '^0x' }
  $expected = @('0x0 bootloader/bootloader.bin', '0x8000 partition_table/partition-table.bin', '0x10000 weather_epaper.bin')
  if (Compare-Object ($images | Sort-Object) ($expected | Sort-Object)) {
    throw "Unexpected flash images (build first): $($images -join '; ')"
  }
  $app = (Get-Item build/weather_epaper.bin).Length
  if (0x10000 + $app -gt 0x1C0000 -or $app -gt 0x1B0000) { throw "Application too large: $app bytes" }

  # The generated table must keep NVS and LittleFS where the device has them.
  $table = & python "$env:IDF_PATH/components/partition_table/gen_esp32part.py" build/partition_table/partition-table.bin 2>$null
  $layout = ($table | Where-Object { $_ -notmatch '^#' }) -join "`n"
  foreach ($needle in @('nvs,data,nvs,0x9000,24K', 'factory,app,factory,0x10000,1728K', 'spiffs,data,spiffs,0x1c0000,2304K')) {
    if ($layout -notmatch [regex]::Escape($needle)) { throw "Partition table mismatch, missing: $needle`n$layout" }
  }
  if ($CheckOnly) {
    Write-Host "Flash validation passed (app $app bytes); NVS and LittleFS untouched. No device accessed."
    return
  }
  Write-Host "Flashing $Port (app $app bytes); NVS and LittleFS untouched."
  Invoke-idfpy -p $Port -b $Baud flash
  if ($LASTEXITCODE) { throw "flash failed ($LASTEXITCODE)" }
  if ($Monitor) { Invoke-idfpy -p $Port monitor }
} finally {
  Pop-Location
}
