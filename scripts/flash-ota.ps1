#-Legacy uses ArduinoOTA: for firmware without ADirectOTA.h. The board then connects back to this computer.
param([Parameter(Mandatory=$true)][string]$IP,[int]$Port=0,[string]$FirmwarePath,[switch]$Legacy)
. "$PSScriptRoot\common.ps1"
if ($FirmwarePath) { $Firmware = (Resolve-Path $FirmwarePath).Path }
if (!$Port) { $Port = if ($Legacy) { 3232 } else { 3233 } }
Assert-File $Firmware
if ((Get-Item $Firmware).Length -gt 1966080) { throw 'Firmware exceeds OTA slot' }
Invoke-Checked $Esptool @('--chip','esp32','image_info',$Firmware)
$securePassword = Read-Host 'ArduinoOTA password' -AsSecureString
$password = [System.Net.NetworkCredential]::new('', $securePassword).Password
try {
 if ($Legacy) {
  Invoke-Checked 'python' @((Join-Path $Core 'tools\espota.py'),'-i',$IP,'-p',"$Port",'-a',$password,'-f',$Firmware)
 } else {
  $env:EC_OTA_PASSWORD = $password
  Invoke-Checked 'python' @((Join-Path $PSScriptRoot 'direct_ota.py'),$IP,"$Port",$Firmware)
 }
} finally { Remove-Item Env:EC_OTA_PASSWORD -ErrorAction SilentlyContinue; Remove-Variable password,securePassword -ErrorAction SilentlyContinue }
