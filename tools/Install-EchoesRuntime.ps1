# SPDX-License-Identifier: MIT
param(
    [Parameter(Mandatory)]
    [string]$WorkRoot,
    [string]$BiosModuleReceipt
)

$ErrorActionPreference = 'Stop'

function Read-Receipt([string]$Path) {
    Get-Content -LiteralPath $Path -Raw | ConvertFrom-Json
}

function Write-Receipt([string]$Path, $Data) {
    [IO.File]::WriteAllText($Path, (ConvertTo-Json -InputObject $Data -Depth 12))
}

function Confirm-FileHash([string]$Path, [string]$Expected) {
    if ($Expected -notmatch '^[0-9a-f]{64}$' -or
        (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ne $Expected) {
        throw "SHA-256 verification failed for $Path"
    }
}

$work = (Resolve-Path -LiteralPath $WorkRoot).ProviderPath
$configPath = Join-Path $work 'echoes-build.json'
$config = Read-Receipt $configPath
if ($config.runtime -ne 'recompcore') {
    throw 'Choose an existing RecompCore launcher work directory.'
}

$bin = Join-Path $PSScriptRoot 'runtime'
$hostReceipt = Read-Receipt (Join-Path $bin 'native-build.json')
if ($hostReceipt.configuration.sdk -ne 'hle' -or
    $hostReceipt.configuration.dsp -ne 'hle' -or
    $hostReceipt.configuration.firmware_cpu -ne 'module') {
    throw 'This bundle requires the host-native HLE SDK, DSP, and BIOS module.'
}
$exe = Join-Path $bin 'gcnllr-native-reset.exe'
Confirm-FileHash $exe $hostReceipt.sha256
Confirm-FileHash (Join-Path $bin 'initial_pipeline_cache.db') $hostReceipt.pipeline_seed_sha256
foreach ($item in $hostReceipt.runtime_libraries.PSObject.Properties) {
    if ($item.Name -ne [IO.Path]::GetFileName($item.Name)) {
        throw "Invalid runtime library name: $($item.Name)"
    }
    Confirm-FileHash (Join-Path $bin $item.Name) $item.Value
}

if (!$BiosModuleReceipt) { $BiosModuleReceipt = $config.native_module }
if (!$BiosModuleReceipt) {
    throw 'Pass -BiosModuleReceipt with the receipt for your local BIOS-only HLE module.'
}
$modulePath = (Resolve-Path -LiteralPath $BiosModuleReceipt).ProviderPath
$module = Read-Receipt $modulePath
$firmware = Read-Receipt (Join-Path $work 'reference/ipl.json')
$ipl = $hostReceipt.firmware.identity.ipl
if ($firmware.identity.firmware.'ipl.bin' -ne $ipl) {
    throw 'The launcher firmware receipt must match the original IPL used by this runtime.'
}
Confirm-FileHash $module.module $module.sha256

$hostReceipt.executable = $exe
$version = $hostReceipt.sha256.Substring(0, 12)
$localReceipt = Join-Path $work "echoes-runtime-$version.json"
Write-Receipt $localReceipt $hostReceipt
$config | Add-Member -NotePropertyName native_host -NotePropertyValue $localReceipt -Force
$config | Add-Member -NotePropertyName native_module -NotePropertyValue $modulePath -Force
$change = [Guid]::NewGuid().ToString('N')
$pending = Join-Path $work "echoes-build.$change.pending"
$backup = Join-Path $work "echoes-build.$change.backup.json"
Write-Receipt $pending $config
[IO.File]::Replace($pending, $configPath, $backup)
Write-Output "Windows HLE runtime enabled for the existing Echoes launcher."
Write-Output "Previous launcher configuration saved at $backup"
