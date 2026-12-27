param([string]$ArduinoCli)
. "$PSScriptRoot\common.ps1"
$cli = Get-ArduinoCli $ArduinoCli
Assert-File $Esptool
#Shown in Device Information. "+" means that there were changes not committed yet.
$version = Get-Date -Format 'yyyy.MM.dd HH:mm'
if (Get-Command git -ErrorAction SilentlyContinue) {
 $commit = & git -C $Root rev-parse --short HEAD
 if ($LASTEXITCODE -eq 0 -and $commit) { $version += " $commit"; if (& git -C $Root status --porcelain) { $version += '+' } }
}
Set-Content -Encoding ascii -Path (Join-Path $Root 'AVersion.h') -Value "#define FIRMWARE_VERSION `"$version`""
Write-Host "Firmware version: $version"
Invoke-Checked $cli @('compile','--fqbn','esp32:esp32:esp32:PartitionScheme=min_spiffs,FlashSize=4M','--output-dir',$Build,$Root)
Assert-Layout
Invoke-Checked $Esptool @('--chip','esp32','merge_bin','-o',(Join-Path $Build 'firmware.merged.bin'),'0x1000',(Join-Path $Build 'Esp32-Enegrgy-Collector.ino.bootloader.bin'),'0x8000',(Join-Path $Build 'Esp32-Enegrgy-Collector.ino.partitions.bin'),'0xe000',(Join-Path $Core 'tools\partitions\boot_app0.bin'),'0x10000',$Firmware)
