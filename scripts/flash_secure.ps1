#Requires -Version 5.1
<#
.SYNOPSIS
  Sign + encrypt-flash embed-framework app (Secure Boot v2 + Flash Encryption).

.DESCRIPTION
  Dev boards with Secure Download Mode cannot use plain `idf.py flash`.
  This script signs the app with the primary SB key and writes ota_0 at 0x20000
  with --encrypt.

.PARAMETER Port
  Serial port (default COM7).

.PARAMETER Baud
  Flash baud (default 115200 — more reliable under Secure Download Mode).

.EXAMPLE
  .\scripts\flash_secure.ps1
  .\scripts\flash_secure.ps1 -Port COM10
#>
param(
    [string]$Port = "COM7",
    [int]$Baud = 115200
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location $Root

$Py = if (Test-Path "$env:USERPROFILE\.espressif\python_env\idf5.5_py3.13_env\Scripts\python.exe") {
    "$env:USERPROFILE\.espressif\python_env\idf5.5_py3.13_env\Scripts\python.exe"
} else {
    "python"
}

$Idf = if ($env:IDF_PATH) { $env:IDF_PATH } else { "C:\esp\esp-idf-v5.5.1" }
$EspSecure = Join-Path $Idf "components\esptool_py\esptool\espsecure.py"
$EspTool = Join-Path $Idf "components\esptool_py\esptool\esptool.py"
$Key = Join-Path $env:USERPROFILE ".embed-secure-boot\sb_key_primary.pem"
$App = Join-Path $Root "build\embed-framework.bin"
$SignedDir = Join-Path $Root "build\signed"
$Signed = Join-Path $SignedDir "embed-framework-signed.bin"

if (-not (Test-Path $App)) { throw "Missing $App — run: idf.py build" }
if (-not (Test-Path $Key)) { throw "Missing signing key: $Key" }
if (-not (Test-Path $EspSecure)) { throw "Missing espsecure: $EspSecure (set IDF_PATH)" }

New-Item -ItemType Directory -Force -Path $SignedDir | Out-Null

Write-Host "Signing $App ..."
& $Py $EspSecure sign_data -k $Key -v 2 -o $Signed $App
if ($LASTEXITCODE -ne 0) { throw "sign_data failed ($LASTEXITCODE)" }

Write-Host "Encrypt-flash $Signed -> ${Port}@0x20000 ..."
& $Py $EspTool --chip esp32s3 -p $Port -b $Baud `
    --before default_reset --after hard_reset --no-stub `
    write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB `
    --encrypt 0x20000 $Signed
if ($LASTEXITCODE -ne 0) { throw "write_flash failed ($LASTEXITCODE)" }

Write-Host "OK: flashed encrypted signed app on $Port"
