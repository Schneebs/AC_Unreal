#requires -Version 7
param([string]$Dll='C:/Games/Magtools/MagFilter.dll',
      [string]$Bridge=(Join-Path $PSScriptRoot '../../../Binaries/Win64/ACDecalHost.exe'))
$ErrorActionPreference='Stop'
$bridgeFile=(Resolve-Path -LiteralPath $Bridge).Path
$pluginFile=(Resolve-Path -LiteralPath $Dll).Path
$hash=(Get-FileHash -LiteralPath $pluginFile).Hash
$work=New-Item -ItemType Directory -Path (Join-Path $PSScriptRoot ("../../../../TestOutput/Decal/MagFilter-"+[guid]::NewGuid().ToString('N')))
$driver=Join-Path $work 'Driver.exe'
& "$env:WINDIR/Microsoft.NET/Framework/v4.0.30319/csc.exe" /nologo /platform:x86 "/out:$driver" (Join-Path $PSScriptRoot Driver.cs)
if($LASTEXITCODE){throw 'Could not compile x86 driver.'}
Copy-Item -LiteralPath ($bridgeFile+'.config') -Destination ($driver+'.config')
function Encode([string]$text){[Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($text))}
function Command([string]$text){"COMMAND`t$(Encode $text)"}
$account=Encode 'test account'
$world=Encode 'test world'
# Deliberately in server order, not display order.
$roster="11`t$account`t$world`t70`t$(Encode 'Zulu')`t0`t71`t$(Encode 'Alice')`t0`t72`t$(Encode 'Deleted')`t300"
$events=@('ENDREG'
    "MAGROSTER`t0`t0`t$roster"
    "LOGIN`t70`t$(Encode 'Zulu')`t$world"
    (Command '/mf cssmfps 17')
    (Command '/mf dlc set')
    (Command '/mf lncbi set 0')
    (Command '/mf lcmq add hello world')
    (Command '/mf alcmq wait set 0')
    (Command '/mf alcmq add /mt logoff')
    'TICK'
    'LOGOFF'
    'MAGCLEAR' # same account reconnect: discard stale roster, retain next-login queues
    "MAGROSTER`t37`t0`t$roster"
    'TICK';'TICK';'TICK'
    'MAGSTART'
    "LOGIN`t71`t$(Encode 'Alice')`t$world"
    'MAGMATERIALIZED'
    'TICK';'TICK';'TICK';'TICK';'TICK';'TICK'
    'MAGMATERIALIZED';'TICK' # normal portal, never run login queues twice
    'LOGOFF'
    "MAGROSTER`t38`t1`t$roster"
    'TICK';'TICK';'TICK';'TICK';'TICK';'TICK';'TICK';'TICK'
    (Command '/mf lcmq add stale-previous-account')
    'MAGRESET'
    "MAGROSTER`t39`t1`t11`t$(Encode 'different account')`t$world`t91`t$(Encode 'New player')`t0"
    'MAGSTART'
    "LOGIN`t91`t$(Encode 'New player')`t$world"
    'MAGMATERIALIZED';'TICK';'TICK';'TICK'
)
$result=$events | & $driver $bridgeFile $pluginFile test MagFilter.FilterCore 2>&1
$exitCode=$LASTEXITCODE
$result | Set-Content -LiteralPath (Join-Path $work 'result.log')
if($exitCode){throw "Original filter failed: $result"}
foreach($expected in @("READY`tMagFilter","MAGFPS`t17`t0","MAGENTER`t37`t71","MAGENTER`t38`t70",
    "ACTION`t71`tSAY`t0`t0`t$(Encode 'hello world')","ACTION`t71`tCHATCOMMAND`t0`t0`t$(Encode '/mt logoff')")){
    if(@($result | Where-Object {$_ -ceq $expected}).Count -ne 1){throw "Expected exactly once: $expected. See $work/result.log"}
}
if((Get-FileHash -LiteralPath $pluginFile).Hash -ne $hash){throw 'Original MagFilter DLL changed.'}
if($result -contains "ACTION`t91`tSAY`t0`t0`t$(Encode 'stale-previous-account')"){throw 'Queued command crossed accounts.'}
Write-Host "Original Mag-Filter: FPS, next/default character, immediate/delayed login queues and duplicate portal suppression passed ($work)."
