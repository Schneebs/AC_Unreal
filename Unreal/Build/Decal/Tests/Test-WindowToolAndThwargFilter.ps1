#requires -Version 7
param(
    [string]$WindowTool='C:/Games/VirindiPlugins/VirindiWindowTool/VirindiWindowTool.dll',
    [string]$ThwargFilter='C:/Program Files (x86)/Thwargle Games/ThwargLauncher/ThwargFilter.dll',
    [string]$Bridge=(Join-Path $PSScriptRoot '../../../Binaries/Win64/ACDecalHost.exe')
)
$ErrorActionPreference='Stop'
$bridgeFile=(Resolve-Path -LiteralPath $Bridge).Path
$work=New-Item -ItemType Directory -Path (Join-Path $PSScriptRoot ("../../../../TestOutput/Decal/ExtensionTests-"+[guid]::NewGuid().ToString('N')))
$driver=Join-Path $work Driver.exe
& "$env:WINDIR/Microsoft.NET/Framework/v4.0.30319/csc.exe" /nologo /platform:x86 "/out:$driver" (Join-Path $PSScriptRoot Driver.cs)
if($LASTEXITCODE){throw 'Could not compile the x86 driver.'}
Copy-Item -LiteralPath ($bridgeFile+'.config') -Destination ($driver+'.config')
function Command([string]$text){"COMMAND`t"+[Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($text))}
function Replay([string]$file,[string]$entry,[string[]]$events){
    $hash=(Get-FileHash -LiteralPath $file).Hash
    $log=Join-Path $work ($entry+'.log')
    $events | & $driver $bridgeFile (Resolve-Path -LiteralPath $file).Path test $entry > $log
    if($LASTEXITCODE){throw "$entry failed. See $log"}
    if((Get-FileHash -LiteralPath $file).Hash -ne $hash){throw "$file changed during replay"}
    Get-Content -LiteralPath $log
}
$begin="BEGIN`t43`tQWxpY2U=`tVGVzdA=="
$window=Replay $WindowTool 'VirindiWindowTool.PluginCore' @(
    'ENDREG',$begin,'ENTER','TICK','TICK','VIEWS','CHECKBAR','VERIFYBAR',
    "UIREGION`t268436993`t30`t50`t320`t150",(Command '/vwt capture LocalLayout'),
    "UIREGION`t268436993`t70`t90`t400`t240",(Command '/vwt apply LocalLayout'),'LOGOFF')
if('BAR OPEN verified' -notin $window -or "ACTION`t43`tWINDOWRECT`t268436993`t30`t50`t320,150" -notin $window){
    throw 'The original Window Tool did not reopen or restore the captured window.'
}
$filter=Replay $ThwargFilter 'ThwargFilter.FilterCore' @(
    'ENDREG',$begin,'ENTER',(Command '/tf help'),(Command '/tf test /loc'),(Command '/tf lnc set Alice'),'LOGOFF',
    "MAGROSTER`t12`t1`t2`tQUNVbnJlYWwtVGVzdA==`tVGVzdA==`t99`tWmVk`t0`t43`tQWxpY2U=`t0",
    'TICK','TICK','TICK')
$chat=$filter | Where-Object {$_ -match '^TEXT\s+(\S+)$'} | ForEach-Object {
    [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String(($_ -split "`t")[1]))
}
if(-not ($chat -match '/tf.*somecommandstring') -or "ACTION`t43`tCHATCOMMAND`t0`t0`tL2xvYw==" -notin $filter -or
   @($filter | Where-Object {$_ -eq "MAGENTER`t12`t43"}).Count -ne 1){throw "Original ThwargFilter replay failed. See $work"}
Write-Host "Window Tool capture/apply, plugin bar, ThwargFilter help, chat and character selection passed ($work)."
