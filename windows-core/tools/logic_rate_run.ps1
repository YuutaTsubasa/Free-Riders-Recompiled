# Operator-run only: this script launches the game. Do not run during an agent turn.
param([Parameter(Mandatory=$true)][ValidatePattern('^[A-Za-z0-9_-]+$')][string]$Name,
 [Parameter(Mandatory=$true)][ValidateSet(1,2,3,4)][int]$Rate,
 [string]$Exe='', [int]$Timeout=1200, [string]$Route='', [switch]$InputAsLive,
 [Parameter(Mandatory=$true)][ValidateNotNullOrEmpty()][string]$Seed,
 [Parameter(Mandatory=$true)][ValidateNotNullOrEmpty()][string]$Image,
 [Parameter(Mandatory=$true)][ValidateNotNullOrEmpty()][string]$Assets,
 [Parameter(Mandatory=$true)][ValidateNotNullOrEmpty()][string]$CacheSource)
$ErrorActionPreference='Stop'
function Resolve-LogicRateRoute([string]$Root,[string]$Value){
 if(-not $Value){$Value='scripts\input\dolphin_full_race.txt'}
 if(-not [IO.Path]::IsPathRooted($Value)){$Value=Join-Path $Root $Value}
 $full=[IO.Path]::GetFullPath($Value)
 if(-not $full.StartsWith($Root.TrimEnd('\')+'\',[StringComparison]::OrdinalIgnoreCase)){throw 'Input route must be inside this worktree'}
 $item=Get-Item -LiteralPath $full
 if($item.PSIsContainer){throw 'Input route must be a file'}
 return $item.FullName
}
function Resolve-LogicRateTrace([string]$Value,[string]$Directory){
 if(-not $Value -or $Value -eq '0'){return $Value}
 $fields=$Value.Split(';')
 $files=@($fields | Where-Object {$_ -cmatch '^file='})
 if($files.Count -ne 1 -or $files[0].Length -eq 5){throw 'CORE_LOGIC_TRACE requires exactly one nonempty file= field'}
 return (($fields | ForEach-Object {if($_ -cmatch '^file='){'file='+(Join-Path $Directory 'logic-trace.csv')}else{$_}}) -join ';')
}
$workspace=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..')).TrimEnd('\')
if(-not $Exe){$Exe=Join-Path $workspace 'build\l-off\core_logic_rate.exe'}
$Exe=(Resolve-Path -LiteralPath $Exe).Path
if(-not $Exe.StartsWith($workspace+'\',[StringComparison]::OrdinalIgnoreCase)){throw 'Executable must be inside this worktree'}
if($Timeout -lt 30){throw 'Timeout must be at least 30 seconds'}
if(Get-Process core*,xenia* -ErrorAction SilentlyContinue){throw 'A game or replay process is already running'}
$root=Join-Path $workspace 'build\logic-rate-runs'
$directory=Join-Path $root $Name
if(Test-Path -LiteralPath $directory){throw "Run exists; choose a new Name: $directory"}
$route=Resolve-LogicRateRoute $workspace $Route
$trace=Resolve-LogicRateTrace $env:CORE_LOGIC_TRACE $directory
$seed=(Resolve-Path -LiteralPath $Seed).Path
$image=(Resolve-Path -LiteralPath $Image).Path
$assets=(Resolve-Path -LiteralPath $Assets).Path
$CacheSource=(Resolve-Path -LiteralPath $CacheSource).Path
foreach($path in @($route,$seed,$image,$assets)){if(-not(Test-Path -LiteralPath $path)){throw "Missing input: $path"}}
$null=New-Item -ItemType Directory -Path $directory
Copy-Item -LiteralPath $seed -Destination (Join-Path $directory 'save') -Recurse
$cache=Join-Path $root 'runtime-cache'
$null=New-Item -ItemType Directory -Path $cache -Force
foreach($sub in @('shader-cache','pipeline-cache')){
 $destination=Join-Path $cache $sub
 if(-not(Test-Path -LiteralPath $destination)){
  $source=Join-Path $CacheSource $sub
  if(-not(Test-Path -LiteralPath $source)){throw "Missing warm cache: $source"}
  Copy-Item -LiteralPath $source -Destination $destination -Recurse
 }
}
$saved=@{}
Get-ChildItem Env: | Where-Object Name -like 'CORE_*' | ForEach-Object {$saved[$_.Name]=$_.Value;Remove-Item "Env:$($_.Name)"}
$process=$null; $finish=$null; $failure=$null; $offset=0L; $pending=''; $cleanStop=$false; $began=Get-Date
try {
 $settings=@{
  CORE_RENDER_BACKEND='d3d12'; CORE_RACE_MODE='1'; CORE_RUN_SECONDS='0'; CORE_RACE_TICKS='0'; CORE_STALL_SECONDS='0'
  CORE_PROFILE='1'; CORE_PACING_HZ='60'; CORE_VSYNC='0'; CORE_LIVE_INTERP='off'; CORE_RESOLUTION_SCALE='100'; CORE_MSAA='2'
  CORE_ANISOTROPY='0'; CORE_SHADOW_SCALE='follow'; CORE_TRANSPARENCY_AA='0'; CORE_RADIAL_BLUR='1'
  CORE_LOGIC_RATE="$Rate"; CORE_LOGIC_TELEMETRY=(Join-Path $directory 'logic.csv'); CORE_INPUT_SCRIPT=$route
  CORE_FRAME_LOG=(Join-Path $directory 'frames.csv'); CORE_SAVE_DIRECTORY=(Join-Path $directory 'save')
  CORE_SHADER_CACHE=(Join-Path $cache 'shader-cache\live.cache'); CORE_SHADER_ASSET_INDEX_LOCAL=(Join-Path $cache 'shader-cache\assets.index')
  CORE_PSO_MANIFEST=(Join-Path $cache 'pipeline-cache\live.manifest'); CORE_PSO_LIBRARY=(Join-Path $cache 'pipeline-cache\live.psolib')
  CORE_PSO_GAP_FILE=(Join-Path $directory 'pso-gaps.txt')
 }
 if($InputAsLive){$settings.CORE_INPUT_AS_LIVE='1'}
 if($trace){$settings.CORE_LOGIC_TRACE=$trace}
 foreach($key in $settings.Keys){Set-Item "Env:$key" $settings[$key]}
 $settings | ConvertTo-Json | Set-Content -Encoding UTF8 -LiteralPath (Join-Path $directory 'environment.json')
 @{exe=$Exe;exe_sha256=(Get-FileHash -LiteralPath $Exe).Hash;route=$route;route_sha256=(Get-FileHash -LiteralPath $route).Hash;seed=$seed} |
  ConvertTo-Json | Set-Content -Encoding UTF8 -LiteralPath (Join-Path $directory 'inputs.json')
 $errorLog=Join-Path $directory 'err.txt'
 $process=Start-Process -FilePath $Exe -ArgumentList "`"$image`"","`"$assets`"" -WorkingDirectory $directory -PassThru -RedirectStandardOutput (Join-Path $directory 'out.txt') -RedirectStandardError $errorLog
 $null=$process.Handle # ExitCode stays empty unless the handle was read while the process ran.
 $deadline=(Get-Date).AddSeconds($Timeout)
 while($true){
  $exited=$process.HasExited
  if($exited){$process.WaitForExit()}
  if(Test-Path -LiteralPath $errorLog){
   $file=[IO.File]::Open($errorLog,'Open','Read','ReadWrite,Delete')
   try {$null=$file.Seek($offset,'Begin');$reader=New-Object IO.StreamReader($file);$pending+=$reader.ReadToEnd();$offset=$file.Position}
   finally {$file.Dispose()}
   $match=[regex]::Match($pending,'LOGIC_TELEMETRY finish [^\r\n]*[\r\n]')
   if($match.Success){$finish=$match.Value.Trim()}
   if($pending -match 'BOOT stop=measurement-complete(?:\s|$)'){$cleanStop=$true}
   if($pending.Length -gt 8192){$pending=$pending.Substring($pending.Length-8192)}
  }
  # Drain the last log bytes even when the completed-step observer has already exited.
  if($exited){break}
  if((Get-Date) -ge $deadline){throw "No clean completion before timeout ($Timeout seconds); retain this incomplete run"}
  Start-Sleep -Milliseconds 100
 }
 if(-not $finish){throw "No authoritative finish before exit/timeout ($Timeout seconds); retain this incomplete run"}
 if(-not $cleanStop -or $process.ExitCode -ne 0){throw 'Authoritative finish observed without a clean measurement-complete exit'}
} catch {$failure=$_.Exception.Message;throw}
finally {
 if($process -and -not $process.HasExited){$null=$process.CloseMainWindow();if(-not $process.WaitForExit(20000)){$process.Kill();$process.WaitForExit()}}
 @{finish=$finish;failure=$failure;wall_s=((Get-Date)-$began).TotalSeconds;exit_code=$(if($process){$process.ExitCode}else{$null})} |
  ConvertTo-Json | Set-Content -Encoding UTF8 -LiteralPath (Join-Path $directory 'result.json')
 Get-ChildItem Env: | Where-Object Name -like 'CORE_*' | ForEach-Object {Remove-Item "Env:$($_.Name)"}
 foreach($key in $saved.Keys){Set-Item "Env:$key" $saved[$key]}
}
Write-Output "$Name $finish"
