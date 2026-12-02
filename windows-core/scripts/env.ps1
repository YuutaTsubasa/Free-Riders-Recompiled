$ErrorActionPreference = 'Stop'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsRoot = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsRoot) { throw 'Visual Studio C++ desktop tools are required.' }
if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64') {
    $vcvars = Join-Path $vsRoot 'VC\Auxiliary\Build\vcvars64.bat'
    $lines = & $env:COMSPEC /d /s /c "`"$vcvars`" >nul && set"
    if ($LASTEXITCODE) { throw 'vcvars64 failed' }
    foreach ($line in $lines) {
        if ($line -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process') }
    }
}
if ($env:LLVM_BIN) { $env:PATH = $env:LLVM_BIN + ';' + $env:PATH }
$taskTemp = Join-Path $PSScriptRoot '..\build\tmp'
New-Item -ItemType Directory -Path $taskTemp -Force | Out-Null
$env:TEMP = [IO.Path]::GetFullPath($taskTemp)
$env:TMP = $env:TEMP
$env:PYTHONUTF8 = '1'
