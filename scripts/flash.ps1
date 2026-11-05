# Build and flash the Shrike-Fi on its USB-Serial/JTAG port.
# Usage: pwsh -File scripts\flash.ps1 [-Port COM5] [-BuildOnly]
param(
    [string]$Port = "COM5",
    [switch]$BuildOnly
)
$ErrorActionPreference = "Stop"
# ESP-IDF 5.5 needs windows-curses. That wheel does not exist for Python 3.15.
$Py312 = "C:\Python312"
if (Test-Path (Join-Path $Py312 "python.exe")) {
    $env:PATH = "$Py312;$Py312\Scripts;" + $env:PATH
}
$Idf = Join-Path $env:USERPROFILE "esp\esp-idf"
$Export = Join-Path $Idf "export.ps1"
if (-not (Test-Path $Export)) {
    throw "ESP-IDF v5.5.1 is not at $Idf. Clone it and run install.ps1 esp32s3 with Python 3.12."
}
. $Export
Set-Location (Split-Path -Parent $PSScriptRoot)
if ($BuildOnly) {
    idf.py build
    exit $LASTEXITCODE
}
idf.py -p $Port flash
exit $LASTEXITCODE
