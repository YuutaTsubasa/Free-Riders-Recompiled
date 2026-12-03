# Exercise the production log-drain loop without launching a process or opening a window.
$ErrorActionPreference='Stop'
$workspace=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$parseErrors=$null;$tokens=$null
$ast=[System.Management.Automation.Language.Parser]::ParseFile((Join-Path $workspace 'tools\logic_rate_run.ps1'),[ref]$tokens,[ref]$parseErrors)
if($parseErrors){throw $parseErrors[0]}
$inputs=@{Seed='fixture-seed';Image='fixture-image';Assets='fixture-assets';CacheSource='fixture-cache'}
$bindRate=[scriptblock]::Create($ast.ParamBlock.Extent.Text+"`nreturn `$Rate")
foreach($rateValue in 1..4){
 if((& $bindRate -Name fixture -Rate $rateValue @inputs) -ne $rateValue){throw "Rate $rateValue binding failed"}
}
foreach($rateValue in @(0,5)){
 $rejected=$false
 try{$null=& $bindRate -Name fixture -Rate $rateValue @inputs}catch{$rejected=$true}
 if(-not $rejected){throw "Unsupported rate accepted: $rateValue"}
}
$bindInputs=[scriptblock]::Create($ast.ParamBlock.Extent.Text+"`nreturn @{Seed=`$Seed;Image=`$Image;Assets=`$Assets;CacheSource=`$CacheSource}")
$bound=& $bindInputs -Name fixture -Rate 1 @inputs
foreach($key in $inputs.Keys){
 if($bound[$key] -cne $inputs[$key]){throw "Explicit $key input lost"}
 $parameter=$ast.ParamBlock.Parameters | Where-Object {$_.Name.VariablePath.UserPath -eq $key}
 if($parameter.DefaultValue -or $parameter.Extent.Text -notmatch 'Mandatory=\$true'){throw "$key must be explicit"}
}
# Exercise only pre-launch input copying with independent files inside this worktree.
$fixture=Join-Path $workspace ('build\delivery-part2\runner-'+[guid]::NewGuid().ToString('N'))
foreach($sub in @('seed','image','assets','cache\shader-cache','cache\pipeline-cache')){
 $path=Join-Path $fixture $sub
 $null=New-Item -ItemType Directory -Path $path -Force
 [IO.File]::WriteAllText((Join-Path $path 'fixture.txt'),'synthetic')
}
$Seed=Join-Path $fixture 'seed';$Image=Join-Path $fixture 'image';$Assets=Join-Path $fixture 'assets';$CacheSource=Join-Path $fixture 'cache'
$root=Join-Path $fixture 'runs';$directory=Join-Path $root 'fixture';$route=Join-Path $workspace 'scripts\input\dolphin_full_race.txt'
$begin=$ast.Extent.Text.IndexOf('$seed=(Resolve-Path')
$end=$ast.Extent.Text.IndexOf('$saved=@{}')
if($begin -lt 0 -or $end -le $begin){throw 'Missing pre-launch input setup'}
. ([scriptblock]::Create($ast.Extent.Text.Substring($begin,$end-$begin)))
foreach($path in @((Join-Path $directory 'save\fixture.txt'),(Join-Path $cache 'shader-cache\fixture.txt'),(Join-Path $cache 'pipeline-cache\fixture.txt'))){
 if([IO.File]::ReadAllText($path) -cne 'synthetic'){throw "Explicit input copy failed: $path"}
}
if($image -ne (Join-Path $fixture 'image') -or $assets -ne (Join-Path $fixture 'assets')){throw 'Explicit launch inputs changed'}
foreach($name in @('Resolve-LogicRateRoute','Resolve-LogicRateTrace')){
 $function=$ast.Find({param($node) $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq $name},$true)
 if(-not $function){throw "Missing production function $name"}
 . ([scriptblock]::Create($function.Extent.Text))
}
if((Resolve-LogicRateRoute $workspace '') -ne (Join-Path $workspace 'scripts\input\dolphin_full_race.txt')){throw 'Default route changed'}
if((Resolve-LogicRateRoute $workspace 'scripts\input\grand_prix_race.txt') -ne (Join-Path $workspace 'scripts\input\grand_prix_race.txt')){throw 'GP route override failed'}
foreach($bad in @('..\outside.txt','scripts\input')){
 $rejected=$false
 try{$null=Resolve-LogicRateRoute $workspace $bad}catch{$rejected=$true}
 if(-not $rejected){throw "Invalid route accepted: $bad"}
}
$traceDirectory=Join-Path $workspace 'build\round4-compare\runner'
$trace='file=operator.csv;speed=50;windows=6.25-7.15,43.3-44.0,61.9-62.4'
$expected='file='+(Join-Path $traceDirectory 'logic-trace.csv')+';speed=50;windows=6.25-7.15,43.3-44.0,61.9-62.4'
if((Resolve-LogicRateTrace $trace $traceDirectory) -ne $expected){throw 'Trace thresholds/windows lost'}
if((Resolve-LogicRateTrace '' $traceDirectory) -or (Resolve-LogicRateTrace '0' $traceDirectory) -ne '0'){throw 'Disabled trace changed'}
foreach($bad in @('file=;windows=1-2','windows=1-2','file=a;file=b;windows=1-2')){
 $rejected=$false
 try{$null=Resolve-LogicRateTrace $bad $traceDirectory}catch{$rejected=$true}
 if(-not $rejected){throw "Malformed trace accepted: $bad"}
}
$setting=$ast.Find({param($node) $node -is [System.Management.Automation.Language.AssignmentStatementAst] -and $node.Left.Extent.Text -eq '$settings'},$true)
$publication=$ast.Find({param($node) $node -is [System.Management.Automation.Language.ForEachStatementAst] -and $node.Condition.Extent.Text -eq '$settings.Keys'},$true)
if(-not $setting -or -not $publication){throw 'Missing settings construction/publication'}
$settingsCode=[scriptblock]::Create($ast.Extent.Text.Substring($setting.Extent.StartOffset,$publication.Extent.StartOffset-$setting.Extent.StartOffset))
$directory=$traceDirectory;$cache=$traceDirectory;$route='fixture.txt'
foreach($Rate in 1..4){
foreach($enabled in @($false,$true)){
 $InputAsLive=$enabled;$trace=if($enabled){$expected}else{''}
 . $settingsCode
 if($settings.ContainsKey('CORE_INPUT_AS_LIVE') -ne $enabled -or $settings.ContainsKey('CORE_LOGIC_TRACE') -ne $enabled){throw 'InputAsLive/trace opt-in failed'}
 if($enabled -and ($settings.CORE_INPUT_AS_LIVE -ne '1' -or $settings.CORE_LOGIC_TRACE -ne $expected)){throw 'Explicit settings lost'}
 if($settings.CORE_INPUT_SCRIPT -ne $route){throw 'Route missing from launch settings'}
 if($settings.CORE_LOGIC_RATE -cne "$Rate"){throw "Rate $Rate missing from launch settings"}
}
}
$loops=@($ast.FindAll({param($node) $node -is [System.Management.Automation.Language.WhileStatementAst]},$true))
if($loops.Count -ne 1){throw 'Expected one runner polling loop'}
$poll=[scriptblock]::Create($loops[0].Extent.Text)
$directory=Join-Path $workspace 'build\round4-compare\runner'
$null=New-Item -ItemType Directory -Force -Path $directory
function Start-Sleep {}
foreach($finishFirst in @($false,$true)){
 $errorLog=Join-Path $directory "finish-$finishFirst.txt"
 [IO.File]::WriteAllText($errorLog,'')
 $process=[pscustomobject]@{polls=0;path=$errorLog;finishFirst=$finishFirst;waits=0}
 $process | Add-Member ScriptProperty HasExited {
  ++$this.polls
  if($this.polls -eq 1){[IO.File]::AppendAllText($this.path,"LOGIC_TELEMETRY finish run=1 game_ms=30000`n")}
  if(-not $this.finishFirst -or $this.polls -eq 2){
   [IO.File]::AppendAllText($this.path,"BOOT stop=measurement-complete pc=0x824B1588`n")
   return $true
  }
  return $false
 }
 $process | Add-Member ScriptMethod WaitForExit {++$this.waits}
 $finish=$null;$offset=0L;$pending='';$cleanStop=$false;$Timeout=30;$deadline=(Get-Date).AddSeconds($Timeout)
 . $poll
 if($finish -ne 'LOGIC_TELEMETRY finish run=1 game_ms=30000' -or -not $cleanStop -or $process.waits -ne 1){
  throw "Failed drain after process exit (finishFirst=$finishFirst)"
 }
 if($finishFirst -and $process.polls -ne 2){throw 'Runner stopped before the clean process exit'}
}
'logic-rate runner x1/x2/x3/x4 route/trace/exit/log-drain fixtures: ok'
