param(
    [Parameter(Mandatory)]
    [ValidateSet('stock-n8r2', 'stock-n16r8', 'probe-n8r2', 'probe-n16r8', 'adc1-n8r2', 'adc1-n16r8', 'universal-n8r2', 'universal-n16r8')]
    [string] $Target,
    [switch] $Flash,
    [ValidatePattern('^COM[1-9][0-9]*$')]
    [string] $Port
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$toolRoot = Join-Path $projectRoot 'build/arduino-cli'
$cli = Join-Path $toolRoot 'arduino-cli.exe'
if (-not (Test-Path -LiteralPath $cli -PathType Leaf)) {
    $cli = (Get-Command arduino-cli -CommandType Application -ErrorAction Stop).Source
}

$env:ARDUINO_DIRECTORIES_DATA = Join-Path $toolRoot 'data'
$env:ARDUINO_DIRECTORIES_DOWNLOADS = Join-Path $toolRoot 'downloads'
$env:ARDUINO_DIRECTORIES_USER = Join-Path $toolRoot 'user'

$sketch = 'ats-mini'
$buildProfile = 'esp32s3-qspi'
$extra = @()
switch ($Target) {
    'stock-n16r8' { $buildProfile = 'open-n16r8' }
    'probe-n8r2' { $sketch = 'hardware/adc1_probe'; $buildProfile = 'probe-n8r2' }
    'probe-n16r8' { $sketch = 'hardware/adc1_probe'; $buildProfile = 'probe-n16r8' }
}
if ($Target.StartsWith('universal-')) {
    $buildProfile = $Target.Replace('universal-', 'adc1-')
    $extra = @('--build-property', 'compiler.cpp.extra_flags=-DATS_ADC1_MOD -DATS_UNIVERSAL')
} elseif ($Target.StartsWith('adc1-')) {
    $buildProfile = $Target
    $extra = @('--build-property', 'compiler.cpp.extra_flags=-DATS_ADC1_MOD')
}

if ($Flash) {
    if (-not $Port) { throw 'Specify a COM port with -Port.' }
    Write-Host 'Read docs/open/RECOVERY.md. Upload writes the bootloader, partition table and firmware.'
    Write-Host 'Confirm the module, physical wiring, partition compatibility and backup before proceeding.'
    $phrase = "$Target $Port"
    if ((Read-Host "Type $phrase to confirm") -cne $phrase) { throw 'Upload cancelled.' }
}

Push-Location -LiteralPath $projectRoot
try {
    $buildPath = Join-Path $projectRoot "build/$Target"
    & $cli compile --jobs 8 --warnings all --profile $buildProfile --build-path $buildPath @extra $sketch
    if ($LASTEXITCODE -ne 0) { throw "Compilation failed ($LASTEXITCODE)." }

    $application = Get-Item -LiteralPath (Join-Path $buildPath "$(Split-Path -Leaf $sketch).ino.bin")
    $slots = @(Get-Content -LiteralPath (Join-Path $buildPath 'partitions.csv') |
        Where-Object { $_ -match '^app[01]\s*,' } |
        ConvertFrom-Csv -Header Name, Type, SubType, Offset, Size, Flags)
    if ($slots.Count -ne 2) { throw 'Expected two OTA slots in the compiled partition table.' }
    foreach ($slot in $slots) {
        $capacity = [Convert]::ToInt64($slot.Size.Trim(), 16)
        if ($application.Length -gt $capacity) { throw "Application exceeds $($slot.Name) capacity ($capacity bytes)." }
    }
    if ($sketch -eq 'ats-mini') {
        $image = [IO.File]::ReadAllBytes($application.FullName)
        $generation = if ($Target.StartsWith('universal-')) { 130 } elseif ($Target.StartsWith('adc1-')) { 129 } else { 1 }
        $memoryVariant = if ($Target.EndsWith('n16r8')) { 1 } else { 2 }
        if ($image.Length -lt 300 -or [Text.Encoding]::ASCII.GetString($image, 288, 4) -cne 'ATSM' -or
            $image[295] -ne $generation -or $image[296] -ne $memoryVariant) {
            throw 'The compiled image metadata does not match the selected hardware profile.'
        }
    }
    Write-Host "Application fits both OTA slots ($($application.Length) bytes)."

    if ($Flash) {
        & $cli upload --profile $buildProfile --port $Port --input-dir $buildPath $sketch
        if ($LASTEXITCODE -ne 0) { throw "Upload failed ($LASTEXITCODE)." }
    }
} finally {
    Pop-Location
}
