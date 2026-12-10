$ErrorActionPreference = 'Stop'
$progress = Join-Path $PSScriptRoot '..\..\bench\runs\progress.txt'
if (Test-Path -LiteralPath $progress) { Get-Content -LiteralPath $progress -Tail 3 }
if (Get-Process sfr_cpu_diagnostic -ErrorAction SilentlyContinue) { throw 'Claude benchmark is running; wait before building.' }
Write-Output 'CPU gate: no sfr_cpu_diagnostic process is running.'
