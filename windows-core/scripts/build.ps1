param([Parameter(Mandatory=$true)][string]$Xex)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\env.ps1"
Push-Location (Split-Path -Parent $PSScriptRoot)
try {
    & "$PSScriptRoot\cpu_gate.ps1"
    & cmake --preset tools
    if ($LASTEXITCODE) { throw 'tools configure failed' }
    & cmake --build --preset tools
    if ($LASTEXITCODE) { throw 'tools build failed' }
    & "$PSScriptRoot\cpu_gate.ps1"
    & python scripts/prepare.py --xex $Xex
    if ($LASTEXITCODE) { throw 'generation failed' }
    & "$PSScriptRoot\cpu_gate.ps1"
    & python scripts/finish_generation.py build/core --input-dir build/prepared
    if ($LASTEXITCODE) { throw 'generated code adaptation failed' }
    & "$PSScriptRoot\cpu_gate.ps1"
    & cmake --preset core "-DCORE_GUEST_INPUT_DIR=$((Get-Location).Path)/build/prepared" '-DCORE_IMAGE_DIR=build/prepared/image'
    if ($LASTEXITCODE) { throw 'core configure failed' }
    & cmake --build --preset core
    if ($LASTEXITCODE) { throw 'core build failed' }
    & ctest --preset core
    if ($LASTEXITCODE) { throw 'tests failed' }
} finally { Pop-Location }
