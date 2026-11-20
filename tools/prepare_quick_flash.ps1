# Developer action only: update the package after firmware changes, never per device.
$ErrorActionPreference = 'Stop'
& "$PSScriptRoot/build.ps1"
if ($LASTEXITCODE) { throw 'Build failed; existing package unchanged' }
& "$PSScriptRoot/flash.ps1" -Port COM1 -CheckOnly
& python "$PSScriptRoot/flash_package.py"
if ($LASTEXITCODE) { throw 'Package preparation failed' }
