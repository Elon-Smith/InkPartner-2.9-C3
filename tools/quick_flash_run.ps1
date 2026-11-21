# The GUI runs this in a separate process; a failed step never reaches the next one.
param(
  [Parameter(Mandatory = $true)][ValidatePattern('^COM[1-9][0-9]*$')][string]$Port,
  [ValidateSet(115200, 460800)][int]$Baud = 460800,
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
  . "$PSScriptRoot/idf.ps1"
  $workerArgs = @("$PSScriptRoot/flash_device.py", '--port', $Port, '--baud', "$Baud", '--mode', $Mode)
  if ($CheckOnly) { $workerArgs += '--check-only' }
  & python @workerArgs
  exit $LASTEXITCODE
} catch {
  Write-Output "INK29_ERROR: $($_.Exception.Message)"
  Write-Output $_.ScriptStackTrace
  exit 1
}
