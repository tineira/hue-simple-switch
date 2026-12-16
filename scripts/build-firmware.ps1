<#
.SYNOPSIS
  Builds the hue-simple-switch firmware with arduino-cli, the way CI does, on this PC.

.DESCRIPTION
  Never uploads: flashing a board is a separate step (README, "Setup").
  - Runs: arduino-cli compile --profile xiao-c6 --export-binaries --build-property upload.maximum_size=1966080 .
    (the profile in sketch.yaml pins the FQBN and Arduino-ESP32 core 3.3.12; partitions.csv is min_spiffs).
  - Outputs (.bin, .bootloader.bin, .partitions.bin, .merged.bin, boot_app0.bin, .elf, .map) land in
    build/esp32.esp32.XIAO_ESP32C6, the folder CI stages the installer from.
  - config.h is gitignored. When it is missing, it is copied from config.example.h (SERIAL_DEBUG 0).
  - Uses the Arduino data and user folders of this process (ARDUINO_DIRECTORIES_DATA / _USER, else arduino-cli's
    defaults). remote-build.ps1 sets them on the build PC; the global arduino-cli config is never changed.
  scripts/remote-build.ps1 runs this same script on a build PC.

.EXAMPLE
  pwsh -NoProfile -File scripts/build-firmware.ps1
  pwsh -NoProfile -File scripts/build-firmware.ps1 -Clean
#>
[CmdletBinding()]
param(
    # Build everything again (arduino-cli --clean).
    [switch]$Clean,
    # Folder for arduino-cli's objects (--build-path). Default: arduino-cli's own temp folder.
    # remote-build.ps1 gives a short one on the build PC.
    [string]$ObjPath
)

$ErrorActionPreference = 'Stop'
$started = Get-Date
$root = Split-Path -Parent $PSScriptRoot
$out = Join-Path $root 'build\esp32.esp32.XIAO_ESP32C6'

if (-not (Get-Command arduino-cli -ErrorAction SilentlyContinue)) { throw 'build-firmware: arduino-cli is not on PATH' }
$config = Join-Path $root 'config.h'
if (-not (Test-Path $config)) {
    Copy-Item (Join-Path $root 'config.example.h') $config
    Write-Host 'build-firmware: config.h was missing; copied config.example.h'
}

$cliArgs = @('compile', '--profile', 'xiao-c6', '--export-binaries',
    '--build-property', 'upload.maximum_size=1966080', '--warnings', 'default')
if ($Clean) { $cliArgs += '--clean' }
if ($ObjPath) { $cliArgs += @('--build-path', $ObjPath) }
$cliArgs += $root

# Never leave an older .bin that looks like this build's output.
if (Test-Path $out) { Get-ChildItem -LiteralPath $out -File | Remove-Item -Force }
Write-Host "build-firmware: arduino-cli $($cliArgs -join ' ')"
$ErrorActionPreference = 'Continue'
& arduino-cli @cliArgs 2>&1 | ForEach-Object { Write-Host "$_" }
$code = $LASTEXITCODE
$ErrorActionPreference = 'Stop'

$secs = [int]((Get-Date) - $started).TotalSeconds
if ($code -ne 0) {
    if (Test-Path $out) { Get-ChildItem -LiteralPath $out -File | Remove-Item -Force }
    Write-Host "build-firmware: FAILED (arduino-cli exit code $code, $secs s)"
} else {
    Write-Host "build-firmware: OK ($out, $secs s)"
}
exit $code
