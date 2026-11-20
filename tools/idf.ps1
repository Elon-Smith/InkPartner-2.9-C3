# Loads the ESP-IDF 5.5 environment into this PowerShell process.
# Dot-source from the other tools:  . "$PSScriptRoot/idf.ps1"
param(
  [string]$IdfProfile = $env:WEATHER_IDF_PROFILE
)
$ErrorActionPreference = 'Stop'
if (-not $IdfProfile) {
  $IdfProfile = 'C:\Espressif\tools\Microsoft.v5.5.5.PowerShell_profile.ps1'
}
if (-not $env:IDF_PATH -or -not (Get-Command Invoke-idfpy -ErrorAction SilentlyContinue)) {
  if (-not (Test-Path $IdfProfile)) {
    throw "ESP-IDF activation script not found: $IdfProfile (set WEATHER_IDF_PROFILE)"
  }
  . $IdfProfile | Out-Null
}
$version = & python "$env:IDF_PATH/tools/idf.py" --version 2>$null
if ($version -notmatch 'v5\.5') { throw "ESP-IDF 5.5 required, found: $version" }
