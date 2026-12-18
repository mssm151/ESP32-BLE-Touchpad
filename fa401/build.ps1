#requires -Version 7
[CmdletBinding()]
param(
    [ValidateSet('All','Desktop','Firmware','Capture','Test')] [string] $Target='All',
    [string] $ArduinoCli='arduino-cli',
    [string] $ArduinoConfig,
    [string] $OutDir=(Join-Path $PSScriptRoot 'build'),
    [string] $BuildCache,
    [switch] $UsbPtp
)
$ErrorActionPreference='Stop'
$out=(New-Item -ItemType Directory -Force -Path $OutDir).FullName
$csc=Join-Path $env:SystemRoot 'Microsoft.NET/Framework64/v4.0.30319/csc.exe'
$trace=Join-Path $PSScriptRoot 'desktop\TouchTrace.cs'
function Invoke-Checked([string]$Program,[string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Program exited with $LASTEXITCODE" }
}
if ($Target -in 'All','Desktop') {
    Invoke-Checked $csc @('/nologo','/target:winexe','/optimize+','/codepage:65001',
        "/out:$out\FA401-Workbench.exe",'/reference:System.Windows.Forms.dll','/reference:System.Drawing.dll',
        (Join-Path $PSScriptRoot 'desktop\Program.cs'),$trace)
}
if ($Target -in 'All','Firmware') {
    $cliArgs=@()
    if ($ArduinoConfig) { $cliArgs+=@('--config-file',$ArduinoConfig) }
    $dataDir=(& $ArduinoCli @cliArgs config get directories.data | Out-String).Trim()
    if ($LASTEXITCODE -ne 0 -or !$dataDir) { throw 'Cannot locate Arduino data directory' }
    $original=Join-Path $dataDir 'packages/esp32/hardware/esp32/3.3.12/libraries/BLE'
    $local=Join-Path $(if ($BuildCache) { [IO.Path]::GetFullPath("$BuildCache-fa401-libs") } else { Join-Path $out '.libraries' }) 'BLE'
    $null=New-Item -ItemType Directory -Force $local
    Copy-Item -LiteralPath "$original/library.properties" -Destination $local -Force
    Copy-Item -LiteralPath "$original/src" -Destination $local -Recurse -Force
    $serviceFile=Join-Path $local 'src/BLEService.cpp'
    $source=[IO.File]::ReadAllText($serviceFile)
    $needle="if (pExisting != nullptr) {`n    pExisting->m_removed = 0;"
    $source=$source.Replace("`r`n","`n")
    if ($source.Split($needle,[StringSplitOptions]::None).Count -ne 2) { throw 'Unexpected BLEService.cpp; check ESP32 core 3.3.12' }
    # A HOGP service needs several 0x2A4D characteristics. 0x2908 differentiates them.
    $fix="if (pExisting != nullptr && (pExisting == pCharacteristic || !pCharacteristic->getUUID().equals(BLEUUID(uint16_t(0x2A4D))))) {`n    pExisting->m_removed = 0;"
    [IO.File]::WriteAllText($serviceFile,$source.Replace($needle,$fix))
    [IO.File]::AppendAllText((Join-Path $local 'src/BLEDevice.h'),"`n#define FA401_DISTINCT_HID_REPORTS 1`n")
    $cliArgs+=@('compile','--library',$local)
    $usbMode = if ($UsbPtp) { 'USBMode=default' } else { 'USBMode=hwcdc' }
    $cliArgs+=@('--fqbn',"esp32:esp32:esp32s3:FlashSize=4M,PartitionScheme=default,FlashMode=dio,$usbMode,CDCOnBoot=cdc")
    if ($BuildCache) { $cliArgs+=@('--build-path',$BuildCache) }
    $cliArgs+=@('--jobs','6','--output-dir',$out,(Join-Path $PSScriptRoot 'firmware/fa401_touchpad'))
    Invoke-Checked $ArduinoCli $cliArgs
}
if ($Target -in 'All','Capture') {
    Invoke-Checked 'g++' @('-std=c++17','-O2','-Wall','-Wextra','-Werror','-static',(Join-Path $PSScriptRoot 'tools/ptp-capture.cpp'),'-o',"$out/ptp-capture.exe",'-luser32','-lhid')
    Invoke-Checked 'g++' @('-std=c++17','-O2','-Wall','-Wextra','-Werror','-static',(Join-Path $PSScriptRoot 'tools/ptp-mode.cpp'),'-o',"$out/ptp-mode.exe",'-lhid','-lsetupapi')
}
if ($Target -eq 'Test') {
    Invoke-Checked 'g++' @('-std=c++11','-Wall','-Wextra','-Werror','-pedantic',(Join-Path $PSScriptRoot 'tests/power.cpp'),'-o',"$out/power-test.exe")
    Invoke-Checked "$out/power-test.exe" @()
    Invoke-Checked 'g++' @('-std=c++11','-Wall','-Wextra','-Werror','-pedantic',(Join-Path $PSScriptRoot 'tests/precision.cpp'),'-o',"$out/precision-test.exe")
    Invoke-Checked "$out/precision-test.exe" @()
    Invoke-Checked $csc @('/nologo','/codepage:65001',"/out:$out\trace-test.exe",(Join-Path $PSScriptRoot 'tests\TraceTest.cs'),$trace)
    Invoke-Checked "$out/trace-test.exe" @((Join-Path $PSScriptRoot 'tests/sample-trace.txt'))
    Invoke-Checked $csc @('/nologo','/codepage:65001','/main:DesktopTest',"/out:$out\desktop-test.exe",
        '/reference:System.Windows.Forms.dll','/reference:System.Drawing.dll',(Join-Path $PSScriptRoot 'tests\DesktopTest.cs'),
        (Join-Path $PSScriptRoot 'desktop\Program.cs'),$trace)
    Invoke-Checked "$out/desktop-test.exe" @((Join-Path $PSScriptRoot 'tests/sample-trace.txt'))
}
