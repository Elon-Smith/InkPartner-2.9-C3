# Command-line entry for the same worker the GUI runs; a failed step never reaches the next one.
param(
  [Parameter(Mandatory = $true)][ValidatePattern('^COM[1-9][0-9]*$')][string]$Port,
  [ValidateSet(115200, 460800, 921600, 1500000, 2000000)][int]$Baud = 921600,
  # ship: brand page + IO0-only sleep (default); test: straight into setup.
  [ValidateSet('ship', 'test')][string]$Mode = 'ship',
  [switch]$CheckOnly
)
$ErrorActionPreference = 'Stop'
$PSStyle.OutputRendering = 'PlainText'
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$OutputEncoding = [Console]::OutputEncoding
$env:PYTHONIOENCODING = 'utf-8'
$env:PYTHONUNBUFFERED = '1'
try {
  # The ESP-IDF venv Python holds the pinned esptool; calling it directly skips
  # the full IDF activation. Fall back to activation only when it is not found.
  $python = $env:WEATHER_IDF_PYTHON
  if (-not $python) {
    $python = Get-ChildItem 'C:\Espressif\tools\python' -Directory -Filter 'v5.5*' -ErrorAction SilentlyContinue |
      Sort-Object { [version]($_.Name.TrimStart('v')) } -Descending |
      ForEach-Object { Join-Path $_.FullName 'venv\Scripts\python.exe' } |
      Where-Object { Test-Path $_ } | Select-Object -First 1
  }
  if (-not $python) {
    . "$PSScriptRoot/idf.ps1"
    $python = 'python'
  }
  $workerArgs = @("$PSScriptRoot/flash_device.py", '--port', $Port, '--baud', "$Baud", '--mode', $Mode)
  if ($CheckOnly) { $workerArgs += '--check-only' }
  & $python @workerArgs
  exit $LASTEXITCODE
} catch {
  Write-Output "INK29_ERROR: $($_.Exception.Message)"
  Write-Output $_.ScriptStackTrace
  exit 1
}
