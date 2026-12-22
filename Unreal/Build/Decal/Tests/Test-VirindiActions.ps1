#requires -Version 7
param(
    [Parameter(Mandatory)][string]$Tank,
    [Parameter(Mandatory)][string]$ItemTool,
    [string]$RetailRoute,
    [string]$RetailMeta,
    [string]$RetailLoot,
    [switch]$CheckAunLoot,
    [switch]$CheckRatLoot,
    [ValidateSet('Prompt','Give')][string]$AunTurnIn='Prompt',
    [string]$HostExe = (Join-Path $PSScriptRoot '../../../Binaries/Win64/ACDecalHost.exe')
)
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../../../TestOutput/Decal'))
$hostExe=(Resolve-Path -LiteralPath $HostExe).Path
$work=Join-Path $root ('VirindiActions-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $work | Out-Null
$driver=Join-Path $work Driver.exe
& "$env:WINDIR/Microsoft.NET/Framework/v4.0.30319/csc.exe" /nologo /platform:x86 "/out:$driver" (Join-Path $PSScriptRoot Driver.cs)
if($LASTEXITCODE){throw 'Test driver compilation failed.'}
Copy-Item -LiteralPath ($hostExe+'.config') -Destination ($driver+'.config')
function Field([string]$value){[Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($value))}
function Probe($name,$path,$events,$type){
    $originalHash=(Get-FileHash -LiteralPath $path).Hash
    $parameters=@($hostExe,(Resolve-Path $path).Path,'test')
    if($type){$parameters+=$type}
    $result=$events|& $driver @parameters 2>&1|ForEach-Object {
        if("$_".StartsWith("TEXT"+[char]9)){[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String("$($_)".Substring(5)))}
        else{"$_"}
    }
    $status=$LASTEXITCODE
    if((Get-FileHash -LiteralPath $path).Hash -ne $originalHash){throw "Original DLL changed at $path"}
    $result|Set-Content (Join-Path $work "$name.log")
    if($status){throw "$name failed. $($result|Select-Object -Last 6) See $work"}
    $result
}
function State([int]$selection,[int]$vendor=0,[int]$mode=8,[int]$cell=2095644713){
    (@('STATE',$cell,31,90,12,45,$selection,$mode,200)+(1..21|ForEach-Object{350})+@(0,0,0,$vendor)) -join [char]9
}
$state=State 52
$lootName=if($RetailLoot){[IO.Path]::GetFileName($RetailLoot)}else{'Example.utl'}
if($CheckAunLoot -and (!$RetailMeta -or !$RetailLoot)){throw 'Supply AunRalirea.met and AunRalirea.utl for the loot replay.'}
if($CheckRatLoot -and !$RetailLoot){throw 'Supply a Gardener LootSnobV4 profile for the rat tail replay.'}
$begin='BEGIN',43,(Field 'Alice'),(Field 'Test') -join [char]9
$player='OBJECT',43,(Field 'Alice'),24,0,0,-21.5,-1.8,31,90,12,218103808,1,'DESC',0,0,4 -join [char]9
$events=@(
    Get-Content (Join-Path $root tables.txt)
    $begin
    $state+[char]9+'0'+[char]9+'0'+[char]9+'89500'
    foreach($skill in 31..34){'SKILL',$skill,3,495,470,(Field 'Magic') -join [char]9}
    'BOOK',2,1328 -join [char]9
    'AURAS',1005,'4325:1:1:400:5400:-10:1000:43:32768:1:45','4400:1:156:350:5400:-10:1000:43:32768:1:45','4418:1:195:400:5400:-5365:1000:43:32768:1:45' -join [char]9
    $player
    'OBJECT',71,(Field 'Side Pack'),10,43,0,0,0,0,0,0,218103810,43,218103812,24,218103834,512,'DESC',16385,0,0 -join [char]9
    'OBJECT',72,(Field 'Iron Scarab'),9,71,0,0,0,0,0,0,218103810,71,218103814,15,218103834,4096,'DESC',20480,0,0 -join [char]9
    'OBJECT',74,(Field 'Mana Scarab'),9,71,0,0,0,0,0,0,218103810,71,218103814,10,218103834,4096,'DESC',20480,0,0 -join [char]9
    'OBJECT',75,(Field 'Drudge Skulker'),5,0,0,0,0,32,91,12,218103811,2095644713,218103834,16,'DESC',0,0,16 -join [char]9
    'IDENT',75,'C0','8:33:91:1:2:3:4:5:6:7:8:9:10:0:0' -join [char]9
    'PACKLIST',43,'51:0','71:1' -join [char]9
    'PACKLIST',71,'72:0','74:0' -join [char]9
    'OBJECT',51,(Field 'Lead Scarab'),9,43,0,-21.5,-1.8,31,90,12,218103808,700,218103810,43,218103814,20,218103834,4096,'DESC',20480,0,0 -join [char]9
    'OBJECT',52,(Field 'Test Wand'),31,43,0,-21.5,-1.8,31,90,12,218103808,145,218103810,43,218103822,16777216,218103834,32768,'DESC',16384,0,0 -join [char]9
    'ENTER';'TICK';'CHECKBAR';'VERIFYBAR';'VIEWS'
    'PHASE hunt equip'
    State 75 -mode 1
    'HUNTGEAR',0,'waiting' -join [char]9
    'OBJECT',52,(Field 'Test Wand'),31,43,0,-21.5,-1.8,31,90,12,218103808,145,218103818,43,218103819,16777216,218103822,16777216,218103834,32768,'DESC',229376,0,0 -join [char]9
    'HUNTGEAR',52,'waiting' -join [char]9
    State 75 -mode 8
    'HUNTGEAR',52,'ready' -join [char]9
    'PHASE end hunt equip'
    'HUNTHANDS'
    $state
    'ITEMTIMER',52,4400,1200 -join [char]9
    'ITEMTIMER',52,4418,0 -join [char]9
    'TRACK','aura',4400,350 -join [char]9
    'TRACK','aura',4418,400,-5370 -join [char]9
    'BOOK',4400 -join [char]9
    'CHECKBUFF',4400,4400 -join [char]9
    'PLANSELF',4400,0 -join [char]9
    'BOOK',4418 -join [char]9
    'CHECKBUFF',4418,4418 -join [char]9
    'PLANSELF',4418,4418 -join [char]9
    'AURAS',1005,'4325:1:1:400:5400:-10:1000:43:32768:1:45' -join [char]9
    'BOOK',4400 -join [char]9
    'PLANSELF',4400,4400 -join [char]9
    'BOOK',2,1328 -join [char]9
    'UI','tab','MainTabs',2 -join [char]9
    'UI','slide','slMyHP',73 -join [char]9
    'VIEWS'
    'PHASE route commands'
    'ROUTECOMMAND','/mt use Drudge Skulker' -join [char]9
    'ROUTECOMMAND','/mt give Iron Scarab to Drudge Skulker' -join [char]9
    'ROUTECOMMAND','/hom' -join [char]9
    'ROUTECOMMAND','/mp' -join [char]9
    'ROUTECOMMAND','/s Turn in Clay Figurine' -join [char]9
    'ROUTECOMMAND','/f Fellowship check' -join [char]9
    'ROUTECOMMAND','/myquest AunRalirea' -join [char]9
    'ROUTECOMMAND','/mt face 135' -join [char]9
    'ROUTECOMMAND','/mt usep on sca' -join [char]9
    'ROUTECOMMAND','/og summon off' -join [char]9
    'ROUTECOMMAND','/og summon on' -join [char]9
    'ROUTECOMMAND','/mt give Missing item to Drudge Skulker' -join [char]9
    'PHASE end route commands'
    'UI','tab','MainTabs',3 -join [char]9
    'UI','edit','txtNewMonster','Probe Mosswart' -join [char]9
    'UI','click','cmdNewMonster' -join [char]9
    'VIEWS'
    'RESIZE',824,250 -join [char]9
    'UI','tab','MainTabs',1 -join [char]9
    'UI','tab','MainTabs',3 -join [char]9
    'RESIZE',1112,506 -join [char]9
    'UI','tab','MainTabs',4 -join [char]9
    'UI','tab','MainTabs',1 -join [char]9
    'UI','click','cShowAdvanced' -join [char]9
    'FOCUSVIEW','Virindi Tank Advanced Options' -join [char]9
    'UI','select','lFilterList','Misc',0 -join [char]9
    'UI','select','lFilterList','Recharge',0 -join [char]9
    'UI','select','lOptionList','AutoCram',0 -join [char]9
    'UI','select','lOptionList','AutoCram',0 -join [char]9
    'RESIZE',648,476 -join [char]9
    'UI','select','lOptionList','AutoCram',0 -join [char]9
    'UI','select','lOptionList','AutoCram',0 -join [char]9
    'RESIZE',392,276 -join [char]9
    'FOCUSVIEW'
    'UI','click','cShowAdvanced' -join [char]9
    'UI','tab','MainTabs',3 -join [char]9
    'RESIZE',856,186 -join [char]9
    $state+[char]9+'5'+[char]9+'72'
    'CHECKBUSY',5,72 -join [char]9
    $state
    'CHECKBUSY',0,0 -join [char]9
    'UI','edit','txtRange','5' -join [char]9
    'UI','tab','MainTabs',1 -join [char]9
    'UI','click','cSettingsShowAll' -join [char]9
    'VIEWS'
    'UI','choice-name','cmbLootSet',$lootName -join [char]9
    if($RetailLoot){'LOOTRULES',[int](Get-Content -LiteralPath $RetailLoot -TotalCount 3)[2] -join [char]9}
    if($RetailRoute){
        'UI','choice-name','cmbNavSet','Imported.nav' -join [char]9
        'UI','tab','MainTabs',7 -join [char]9
        'VIEWS'
        'UI','tab','MainTabs',1 -join [char]9
    }
    if($RetailMeta){
        'UI','choice-name','cmbMetaSet','Imported.met' -join [char]9
        'UI','tab','MainTabs',8 -join [char]9
        'VIEWS'
        'UI','tab','MainTabs',1 -join [char]9
    }
    if($CheckAunLoot){
        $corpse=[int]0x80F939B3
        $figurine=[int]0x80FD1C06
        'COMMAND',(Field '/vt setmetastate Default2.1') -join [char]9
        'OBJECT',$corpse,(Field 'Corpse of Aun Ralirea'),27,0,0,0,0,32,91,12,218103808,21,218103834,512,'DESC',0,0,8213 -join [char]9
        'LOOTOPEN',$corpse,"${figurine}:0" -join [char]9
        'TRACK','corpse',0,$corpse -join [char]9
        'OBJECT',$figurine,(Field 'Clay Figurine'),4,$corpse,0,0,0,0,0,0,218103808,10960,218103810,$corpse,218103834,8,'DESC',16384,0,18 -join [char]9
        'IDENT',$figurine,'I19',1 -join [char]9
        'PHASE first Aun pickup'
        'LOOTSTEP'
        'PHASE end first Aun pickup'
        'TRACK','stack','Clay Figurine',0 -join [char]9
        # Reopen with identical contents, as when retrying a failed pickup.
        'LOOTCLOSE',$corpse -join [char]9
        'TRACK','corpse',0,0 -join [char]9
        'METASTEP','Default2.1','Default2' -join [char]9
        'LOOTOPEN',$corpse,"${figurine}:0" -join [char]9
        'TRACK','corpse',0,$corpse -join [char]9
        'IDENT',$figurine,'I19',1 -join [char]9
        'PHASE Aun loot'
        'LOOTSTEP'
        'TRACK','stack','Clay Figurine',0 -join [char]9
        'OBJECT',$figurine,(Field 'Clay Figurine'),4,71,0,0,0,0,0,0,218103808,10960,218103810,71,218103834,8,'DESC',16384,0,18 -join [char]9
        'TRACK','stack','Clay Figurine',1 -join [char]9
        'LOOTCLOSE',$corpse -join [char]9
        'TRACK','corpse',0,0 -join [char]9
        'METASTEP','TurnIn' -join [char]9
        'PHASE end Aun loot'
        'PHASE Aun hand-in'
        'METASTEP','TurnIn' -join [char]9
        'CHATWAYPOINT','/mp' -join [char]9
        # Replay arrival after travel with no waypoints pending at the hand-in cell.
        'UI','choice-name','cmbNavSet','Example.nav' -join [char]9
        State 52 -cell 247070755
        'METASTEP','TurnIn' -join [char]9
        $arantah=[int]0x81023257
        'OBJECT',$arantah,(Field 'Hea Arantah'),37,0,0,0,0,33,92,12,218103808,10978,218103811,247070755,218103834,16,'DESC',0,0,4 -join [char]9
        $waypoint=if($AunTurnIn -eq 'Give'){'/mt give Clay Figurine to Hea Arantah'}else{'/s Turn in Clay Figurine'}
        'CHATWAYPOINT',$waypoint -join [char]9
        'TRACK','stack','Clay Figurine',1 -join [char]9
        'METASTEP','TurnIn' -join [char]9
        # A dispatched action does not change inventory. Replay the server removing the gift.
        'REMOVE',$figurine -join [char]9
        'TRACK','stack','Clay Figurine',0 -join [char]9
        'METASTEP','Finished' -join [char]9
        'PHASE end Aun hand-in'
        $state
    }
    foreach($sample in 'East','West'){
        'UI','choice-name','cmbNavSet',"$sample.nav" -join [char]9
        'UI','tab','MainTabs',7 -join [char]9
        'VIEWS'
        'UI','tab','MainTabs',1 -join [char]9
        'UI','choice-name','cmbMetaSet',"$sample.met" -join [char]9
        'METASTEP','Default' -join [char]9
        'UI','tab','MainTabs',8 -join [char]9
        'VIEWS'
        'UI','tab','MainTabs',1 -join [char]9
    }
    'UI','tab','MainTabs',4 -join [char]9
    'UI','click','cmdNewWeapon' -join [char]9
    'VIEWS'
    'TRACK','looter',0,1 -join [char]9
    'TRACK','aura',4325,400 -join [char]9
    'TRACK','health',75,91 -join [char]9
    'TRACK','stack','Iron Scarab',15 -join [char]9
    'OBJECT',72,(Field 'Iron Scarab'),9,43,0,0,0,0,0,0,218103810,43,218103814,9,218103834,4096,'DESC',20480,0,0 -join [char]9
    'TRACK','stack','Iron Scarab',9 -join [char]9
    'CHECKBUFF',2,1328 -join [char]9
    State 75
    'POSITION',75,2095644713,0,0,36.1,90,12 -join [char]9
    'RANGEMETERS',5.1 -join [char]9
    'POSITION',75,2095644713,0,0,35.9,90,12 -join [char]9
    'RANGEMETERS',4.9 -join [char]9
    'POSITION',75,2095644713,0,0,34,90,16 -join [char]9
    'RANGEMETERS',5 -join [char]9
    'POSITION',75,2095644713,0,0,32,91,12 -join [char]9
    'CHECKCOMBAT'
    # Start at Bobo's first Waterfall point, facing east of its next waypoint.
    # Supply signed Decal cell IDs and local AC meters through the normal snapshot.
    $routeCell=[int]0xF36D0030
    $routeState=(State 0).Split([char]9)
    $routeState[1],$routeState[2],$routeState[3],$routeState[4],$routeState[5]=[string]$routeCell,'126.68545','171.94063','12.005','310'
    $routeState -join [char]9
    'POSITION',43,$routeCell,-14.0335807,92.9778560,126.68545,171.94063,12.005 -join [char]9
    'CHECKROUTETURN','92.8980782826741','-13.9830312093099' -join [char]9
    $player
    $state
    'PHASE active'
    'COMMAND',(Field '/vt start') -join [char]9
    'TICK';'TICK';'TICK'
    'MONITOR',75 -join [char]9
    'HEALTH',75,'0.5' -join [char]9
    'MONSTERHP',10 -join [char]9
    'HEALTH',76,'1' -join [char]9
    'MONSTERHP',10 -join [char]9
    'CHECKGEOMETRY'
    'PHASE removed'
    'AURAS',1020 -join [char]9
    'TRACK','aura',4325,0 -join [char]9
    'AURAS',1020,'4325:1:1:400:5400:-15:1020:43:32768:1:45' -join [char]9
    'TRACK','aura',4325,400 -join [char]9
    'AURAS',1020 -join [char]9
    'BOOK',557,4530 -join [char]9
    'CHECKBUFF',557,4530 -join [char]9
    'BOOK';'CHECKBUFF',2,0 -join [char]9
    'BOOK',2 -join [char]9
    'CHECKBUFF',2,2 -join [char]9
    'IDENT',52,'I19',25 -join [char]9
    'VIEWS'
    'COMMAND',(Field '/vt forcebuff') -join [char]9
    'TICK';'TICK';'TICK'
    'CAST',2,43 -join [char]9
    'CHAT',17,(Field 'You say, "Malar Cazael"') -join [char]9
    'CHAT',7,(Field 'You cast Strength Self I on yourself, but it is surpassed by Incantation of Strength Self') -join [char]9
    'AURAS',1030,'4325:1:1:400:5400:-15:1030:43:32768:1:45' -join [char]9
    'PHASE acknowledged'
    # Exercise the macro beyond its four spell-result timer ticks.
    1..12 | ForEach-Object { 'TICK' }
    'PHASE finished'
    'COMMAND',(Field '/vt stop') -join [char]9
    'LOGOFF'
)
# Feed disposable profile names through the production seeder and original profile pickers.
$fixture=New-Item -ItemType Directory -Path (Join-Path $work 'Retail')
$local=New-Item -ItemType Directory -Path (Join-Path $work 'uTank2')
# Original vTank stores item expirations on its character-age clock (89500 / 0.895 = 100000).
[IO.File]::WriteAllLines((Join-Path $fixture 'Alice_Test.ast'),@('1','Spells','4','SpellID','EndTime','Target','CastTime','n','n','n','n','2',
    'i','4400','i','101200','i','52','i','95800','i','4418','i','99000','i','52','i','93600'))
if($RetailRoute){Copy-Item -LiteralPath $RetailRoute -Destination (Join-Path $fixture 'Imported.nav')}
if($RetailMeta){Copy-Item -LiteralPath $RetailMeta -Destination (Join-Path $fixture 'Imported.met')}
foreach($ext in 'usd','nav','met','utl'){
    [IO.File]::WriteAllText((Join-Path $fixture "Example.$ext"),'')
}
[IO.File]::WriteAllLines((Join-Path $fixture 'Example.utl'),@('UTL','1','0'))
[IO.File]::WriteAllLines((Join-Path $fixture 'Example.nav'),@('uTank2 NAV 1.2','1','0'))
if($RetailLoot){Copy-Item -LiteralPath $RetailLoot -Destination (Join-Path $fixture $lootName) -Force}
foreach($sample in 'East','West'){
    [IO.File]::WriteAllLines((Join-Path $fixture "$sample.nav"),@('uTank2 NAV 1.2','1','1','4','-1.8','-21.5','0.1','0',"/echo Route $sample"))
    [IO.File]::WriteAllLines((Join-Path $fixture "$sample.met"),@('1','CondAct','5','CType','AType','CData','AData','State','n','n','n','n','n','1','i','1','i','2','i','0','s',"/echo Meta $sample",'s','Default'))
}
[IO.File]::WriteAllText((Join-Path $fixture 'Shared.nav'),'retail route')
[IO.File]::WriteAllText((Join-Path $local 'Shared.nav'),'saved route')
# A returning player already has private route and loot choices and a previously generated empty macro.
$cdfName='World_Returning.cdf'
$generated='--Returning_World.usd'
$selected='--Returning_World_Melee.usd'
$choices=@('uTank2 CDF 1.0',$generated,'Private.nav','Private.utl','Private.met')
[IO.File]::WriteAllLines((Join-Path $local $cdfName),$choices)
[IO.File]::WriteAllLines((Join-Path $fixture $cdfName),@('uTank2 CDF 1.0',$selected,'Retail.nav','Retail.utl','Retail.met'))
$emptyProfile=@('BuffedItems','2','ID','Name','i','s','0','AssistItems','2','Name','Type','s','i','0','GemFoodItems','2','Name','Type','s','i','0')
[IO.File]::WriteAllLines((Join-Path $local $generated),$emptyProfile)
$configuredProfile=$emptyProfile.Clone()
$configuredProfile[6]='1'
[IO.File]::WriteAllLines((Join-Path $fixture $selected),$configuredProfile)
$oldSeed=$env:AC_TEST_TANK_PROFILES
try{
    $env:AC_TEST_TANK_PROFILES=$fixture.FullName
    $tankRun=Probe 'tank' $Tank $events
}finally{$env:AC_TEST_TANK_PROFILES=$oldSeed}
$before=[IO.File]::ReadAllLines((Join-Path $local ($cdfName+'.before-retail-import')))
$after=[IO.File]::ReadAllLines((Join-Path $local $cdfName))
if(($before -join '|') -ne ($choices -join '|')){throw 'Original character profile was not backed up.'}
$choices[1]=$selected
if(($after -join '|') -ne ($choices -join '|')){throw 'Incorrect profile recovered or other private settings changed.'}
if([IO.File]::ReadAllText((Join-Path $local 'Shared.nav')) -ne 'saved route' -or
   [IO.File]::ReadAllText((Join-Path $local 'Retail Shared.nav')) -ne 'retail route'){throw "Profile import overwrote a route or omitted its retail copy."}
$profileFrame=$false
$wandListed=$false
$vitalsVerified=$false
$monsterSizes=@{}
$resizedViews=@{}
$advancedCompact=$advancedHelp=$false
$routeRows=@()
$metaRows=@()
$routeCount=$metaCount=0
$parts=@{}
foreach($line in $tankRun){
    $f=$line -split [char]9,3
    if($f[0] -eq 'VIEWPART'){$parts[$f[1]]+=$f[2]}
    if($f[0] -ne 'VIEWSHOW'){continue}
    $frame=$parts[$f[1]]
    $json=[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($frame))|ConvertFrom-Json
    $parts.Remove($f[1])
    if($json.title -eq 'Virindi Tank Advanced Options'){
        if($json.h -eq 188 -and $json.controls.name -notcontains 'txtInfo'){$advancedCompact=$true}
        $help=$json.controls|Where-Object name -eq 'txtInfo'
        if($help -and $help.text -and $help.y+$help.h -le $json.h){$advancedHelp=$true}
        $options=$json.controls | Where-Object name -eq 'lOptionList'
        $groups=$json.controls | Where-Object name -eq 'lFilterList'
        $edit=$json.controls | Where-Object name -eq 'txtEditbox'
        $extraW=$json.w-392
        $extraH=$json.h-$(if($json.controls.name -contains 'txtInfo'){272}else{188})
        if(!$json.resizable -or $options.w -ne (260+$extraW) -or $options.h -ne (160+$extraH) -or
           $options.widths[0] -ne (180+$extraW) -or $groups.x -ne (268+$extraW) -or $groups.h -ne (180+$extraH) -or
           $edit.y -ne (168+$extraH) -or $edit.w -ne $options.w){throw "Advanced Options did not reflow at $($json.w)x$($json.h). See $work"}
        if($options.rows.Count -ge 18){
            $resizedViews["Advanced$($json.w)"]=$true
            [IO.File]::WriteAllText((Join-Path $work "advanced-$($json.w).txt"),$frame)
        }
    }
    if($json.w -eq 1112){
        $choice=$json.controls | Where-Object name -eq 'cmbSettingsSet'
        $next=$json.controls | Where-Object name -eq 'bSettingsSaveAs'
        if($choice){
            if($choice.w -le 140 -or $next.x -lt ($choice.x+$choice.w) -or $choice.menuHeight -ne 506){throw "Profile dropdown did not expand cleanly. See $work"}
            $resizedViews.Profiles=$true
        }
        $items=$json.controls | Where-Object name -eq 'lstBuffItems'
        if($items){
            if($items.h -le 300 -or $items.widths[0] -le 320){throw "Items list did not expand. See $work"}
            $resizedViews.Items=$true
        }
    }
    $heal=$json.controls | Where-Object name -eq 'slMyHP'
    if($heal -and $heal.value -eq 73){
        $sliders=@($json.controls | Where-Object kind -eq 'slider')
        $percent=$json.controls | Where-Object name -eq 'lblVitals_H_Self'
        if($sliders.Count -ne 9 -or @($sliders|Where-Object {$_.w -ne 144 -or $_.h -ne 16 -or $_.min -ne 0 -or $_.max -ne 100}).Count -or $percent.text -ne '73%'){
            throw "Wrong Vitals control geometry, range or updated percentage. See $work"
        }
        $vitalsVerified=$true
    }
    foreach($control in $json.controls){
        if($control.name -eq 'lstMonsters' -and ($control.rows | Where-Object {$_[14].text -eq 'Probe Mosswart'})){
            $edit=$json.controls | Where-Object name -eq 'txtNewMonster'
            if($control.w -ne $json.w -or $control.widths.Count -ne 23 -or $control.clip -or
               $control.y+$control.h+4 -ne $edit.y -or $edit.y+$edit.h+4 -ne $json.h){
                throw "Monsters list occupies $($control.w)x$($control.h) inside $($json.w)x$($json.h). See $work"
            }
            $monsterSizes["$($json.w)x$($json.h)"]=$true
            if($json.w -eq 1112 -and ($control.widths[0] -ne 13 -or $control.widths[14] -le 120 -or $control.h -le 300)){
                throw "Expanded Monsters list has incorrect cell geometry. See $work"
            }
        }
        if($control.name -eq 'lstWaypoints'){
            $routeCount=[Math]::Max($routeCount,$control.rows.Count)
            $fixtureRow=@($control.rows|ForEach-Object { $_.text }|Where-Object {$_ -match '/echo Route (East|West)$'})
            if($fixtureRow){$routeRows+=$fixtureRow;[IO.File]::WriteAllText((Join-Path $work "route-$($routeRows.Count).txt"),$frame)}
        }
        if($control.name -eq 'lstMetaRules'){
            if($control.widths[4] -lt 250 -or $control.widths[5] -ne $control.widths[4]){throw 'Meta rule columns do not share the available list width.'}
            $metaCount=[Math]::Max($metaCount,$control.rows.Count)
            $fixtureRow=@($control.rows|ForEach-Object { $_.text }|Where-Object {$_ -match '/echo Meta (East|West)$'})
            if($fixtureRow){$metaRows+=$fixtureRow;[IO.File]::WriteAllText((Join-Path $work "meta-$($metaRows.Count).txt"),$frame)}
        }
    }
    $choices=@($json.controls|Where-Object { $_.kind -eq 'choice' -and ($_.items -match 'Example') })
    if($choices.Count -eq 4){$profileFrame=$true}
    foreach($list in $json.controls | Where-Object name -eq 'lstBuffItems'){
        foreach($row in $list.rows){if($row.text -contains 'Test Wand'){$wandListed=$true}}
    }
}
if(!($tankRun -match ('Load profile .*'+[regex]::Escape($lootName)+' successful'))){throw "Classic Looter did not load $lootName. See $work"}
if($CheckAunLoot){
    foreach($phase in 'first Aun pickup','Aun loot'){
        $loot=$tankRun[([array]::IndexOf($tankRun,"PHASE $phase")+1)..([array]::IndexOf($tankRun,"PHASE end $phase")-1)]
        if($loot -notcontains ('ACTION',43,'USE',([int]0x80FD1C06),0 -join [char]9)){throw "Classic Looter did not request the Clay Figurine during $phase. See $work"}
    }
    $handin=$tankRun[([array]::IndexOf($tankRun,'PHASE Aun hand-in')+1)..([array]::IndexOf($tankRun,'PHASE end Aun hand-in')-1)]
    $sent=@($handin -match '^ACTION\t43\t(CHATCOMMAND|GIVE)\t')
    $expected=@(
        'ACTION',43,'CHATCOMMAND',0,0,(Field '/mp') -join [char]9
        if($AunTurnIn -eq 'Give'){'ACTION',43,'GIVE',([int]0x80FD1C06),([int]0x81023257) -join [char]9}
        else{'ACTION',43,'CHATCOMMAND',0,0,(Field '/s Turn in Clay Figurine') -join [char]9}
    )
    if(($sent -join '|') -ne ($expected -join '|')){throw "Unexpected commands from Aun Ralirea's loaded turn-in route. See $work"}
}
if($CheckRatLoot){
    $ratEvents=@(
        Get-Content (Join-Path $root tables.txt)
        $begin;$state;$player;'ENTER'
        'LOOTRULES',[int](Get-Content -LiteralPath $RetailLoot -TotalCount 3)[2] -join [char]9
        'COMMAND',(Field '/vt opt set EnableLooting true') -join [char]9
        'COMMAND',(Field '/vt opt set LootOnlyRareCorpses false') -join [char]9
        'PHASE Rat cave'
        $cell=2095644713
        foreach($rat in @('Red','Brown','Other')){
            $id=@{Red=801;Brown=802;Other=803}[$rat]
            'OBJECT',$id,(Field "Corpse of $rat Rat"),27,0,0,-21.5,-1.8,31,91,12,218103808,21,218103811,$cell,218103834,512,'DESC',0,0,8213 -join [char]9
        }
        'IDENT',803,'S16',(Field 'Killed by Someone Else.') -join [char]9
        foreach($rat in @('Red','Brown')){
            $id=if($rat -eq 'Red'){801}else{802}
            $tail=$id+10
            'IDENT',$id,'S16',(Field 'Killed by Alice.') -join [char]9
            'OPENNEXTCORPSE'
            if($rat -eq 'Brown'){'WIREON'}
            'LOOTOPEN',$id,"${tail}:0" -join [char]9
            if($rat -eq 'Brown'){
                'WIRE',1,1,[Convert]::ToBase64String([Convert]::FromHexString('B0F700002B000000000000009601000022030000010000002C03000000000000')) -join [char]9
                'TRACK','pendingloot',0,1 -join [char]9
            }
            'TRACK','corpse',0,$id -join [char]9
            'OBJECT',$tail,(Field "$rat Rat Tail"),8,$id,0,0,0,0,0,0,218103810,$id,218103834,128,'DESC',16384,0,18 -join [char]9
            if($rat -eq 'Brown'){
                # The separately delivered CreateObject omits the owner. ViewContents
                # supplies it, and the real DLL must observe both messages in order.
                $create='45F700002C030000110000000000000000000000' + ('0100' * 9) + '0000' +
                    '000000000E0042726F776E20526174205461696C620E00008000000012000000'
                'WIRE',1,1,[Convert]::ToBase64String([Convert]::FromHexString($create)) -join [char]9
                'TRACK','pendingloot',0,0 -join [char]9
            }
            'IDENT',$tail,'I19',1 -join [char]9
            if($rat -eq 'Brown'){
                'WIRE',1,1,[Convert]::ToBase64String([Convert]::FromHexString('B0F700002B00000001000000C90000002C0300000100000001000000010020001300000001000000')) -join [char]9
            }
            'LOOTSTEP'
            if($rat -eq 'Brown'){'STORAGEBEGIN'}
            'OBJECT',$tail,(Field "$rat Rat Tail"),8,43,0,0,0,0,0,0,218103810,43,218103834,128,'DESC',16384,0,18 -join [char]9
            if($rat -eq 'Brown'){
                # ACE's PutObjectInContainer receipt for item 812 moving to player 43.
                'WIRE',1,1,[Convert]::ToBase64String([Convert]::FromHexString('B0F700002B00000001000000220000002C0300002B0000000000000000000000')) -join [char]9
                'STORAGEEND'
            }
            'CLOSELOOTEDCORPSE'
            'LOOTCLOSE',$id -join [char]9
            if($rat -eq 'Brown'){
                'WIRE',1,1,[Convert]::ToBase64String([Convert]::FromHexString('B0F700002B000000020000005200000022030000')) -join [char]9
            }
        }
        'NOELIGIBLECORPSE'
        'PHASE end Rat cave'
        'LOGOFF'
    )
    $ratRun=Probe 'rats' $Tank $ratEvents
    $actions=$ratRun[([array]::IndexOf($ratRun,'PHASE Rat cave')+1)..([array]::IndexOf($ratRun,'PHASE end Rat cave')-1)] -match '^ACTION\t43\tUSE\t'
    $expected=foreach($id in 801,802){
        "ACTION`t43`tUSE`t$id`t0"
        "ACTION`t43`tUSE`t$($id+10)`t0"
        "ACTION`t43`tUSE`t$id`t$id"
    }
    if(($actions -join '|') -ne ($expected -join '|')){throw "Unexpected open, pickup or close sequence: $actions. See $work"}
    Write-Host 'Original vTank opened both owned corpses, picked up both matching tails, and skipped the other kill.'
}
$start=[array]::IndexOf($tankRun,'PHASE route commands')
$end=[array]::IndexOf($tankRun,'PHASE end route commands')
$commands=@($tankRun[($start+1)..($end-1)] | Where-Object {$_ -like "ACTION`t*"})
$expectedCommands=@(
    "ACTION`t43`tUSE`t75`t0";"ACTION`t43`tGIVE`t72`t75"
    foreach($line in '/hom','/mp','/s Turn in Clay Figurine','/f Fellowship check','/myquest AunRalirea'){
        'ACTION',43,'CHATCOMMAND',0,0,(Field $line) -join [char]9
    }
    "ACTION`t43`tFACE`t135000`t0";"ACTION`t43`tUSE`t72`t0"
)
foreach($sample in 'East','West'){
    $message='ACTION',43,'CHATCOMMAND',0,0,(Field "/echo Meta $sample") -join [char]9
    if($tankRun -notcontains $message){throw "Original $sample meta did not dispatch its chat command. See $work"}
}
if(!($tankRun -match 'Set option summonpets = False') -or !($tankRun -match 'Set option summonpets = True')){
    throw "The meta could not change vTank's summon setting. See $work"
}
$hunt=($tankRun[([array]::IndexOf($tankRun,'PHASE hunt equip')+1)..([array]::IndexOf($tankRun,'PHASE end hunt equip')-1)] -match '^ACTION\t43\t(USE|MODE|CAST)\t')
if(($hunt -join ';') -ne ("ACTION`t43`tUSE`t52`t0;ACTION`t43`tMODE`t8`t0;ACTION`t43`tCAST`t27`t75")){
    throw "Original vTank hunt did not equip, enter magic combat, and cast on the target in order. Got $hunt. See $work"
}
foreach($action in @("WIELDHAND`t80`t0","WIELDHAND`t81`t1","ACTIVATE`t52`t75","ACTIVATE`t52`t43")){
    if($tankRun -notcontains "ACTION`t43`t$action"){throw "Missing Decal equipment action $action. See $work"}
}
if(($commands -join '|') -ne ($expectedCommands -join '|')){throw "Unexpected vTank route commands: $($commands -join ', '). See $work"}
foreach($mask in @(1,2,8,16)){
    if($tankRun -notcontains ('ACTION',43,'LOCOMOTION',$mask,0 -join [char]9)){throw "Original vTank movement $mask missing. See $work"}
}
if(@($tankRun | Where-Object {$_ -eq ('ACTION',43,'LOCOMOTION',0,0 -join [char]9)}).Count -lt 2){throw "Both movement releases must reach the bridge. See $work"}
foreach($action in @(('ACTION',43,'QUERYHEALTH',75,0 -join [char]9),('ACTION',43,'ATTACK',75,2,'0.75' -join [char]9),('ACTION',43,'ENDATTACK',0,0 -join [char]9),('ACTION',43,'CAST',1328,43 -join [char]9))){
    if($tankRun -notcontains $action){throw "Missing native vTank combat request $action. See $work"}
}
$melee=$tankRun[([array]::IndexOf($tankRun,'MELEE begin')+1)..([array]::IndexOf($tankRun,'MELEE end')-1)]
if(!($melee -match '^ACTION\t43\tSELECT\t75\t0$') -or !($melee -match '^ACTION\t43\tATTACK\t75\t[1-3]\t')){
    throw "The original vTank melee controller did not select and attack the monster. See $work"
}
if(!$wandListed){throw "The appraised wand did not appear in the original Items list. See $work"}
if(!$vitalsVerified){throw "The original Vitals slider did not update. See $work"}
if(!$advancedCompact -or !$advancedHelp){throw "Advanced Options did not collapse empty help space and restore selected descriptions. See $work"}
if(!$monsterSizes['856x186'] -or !$monsterSizes['824x250']){throw "Missing original or resized Monsters list. See $work"}
if(!$monsterSizes['1112x506'] -or !$resizedViews.Items -or !$resizedViews.Profiles -or
   !$resizedViews.Advanced392 -or !$resizedViews.Advanced648){throw "Missing expanded or restored data views. See $work"}
if(!($tankRun -match '^ACTION\t43\tLOCOMOTION\t(8|9|10|11)\t0\t302360$')){throw "The original Waterfall waypoint did not send its northwest bearing and left key. See $work"}
if(!$profileFrame){throw "Missing macro, route, loot or meta in the original profile dropdowns. See $work"}
if($RetailRoute -and $routeCount -ne [int](Get-Content -LiteralPath $RetailRoute -TotalCount 3)[2]){throw "Missing waypoints in imported route. See $work"}
if($RetailMeta -and $metaCount -ne [int](Get-Content -LiteralPath $RetailMeta -TotalCount 14)[13]){throw "Missing rules in imported meta. See $work"}
if(($routeRows -join '|') -ne '(1) Chat command: /echo Route East|(1) Chat command: /echo Route West' -or
   ($metaRows -join '|') -ne 'Chat Command: /echo Meta East|Chat Command: /echo Meta West'){
    throw "Switching profiles did not replace the rendered route waypoints and meta rules. See $work"
}
if($tankRun -notcontains 'BUFF verified 1328' -or $tankRun -notcontains 'BUFF verified 2'){throw "vTank failed to select the learned buff. See $work"}
if($tankRun -notcontains ('ACTION',43,'CAST',2,43 -join [char]9)){throw "Original vTank did not request the self buff. See $work"}
$active=$tankRun[([array]::IndexOf($tankRun,'PHASE active')+1)..([array]::IndexOf($tankRun,'PHASE removed')-1)]
if($active -match '^ACTION\t43\tCAST\t(2|1328)\t'){throw "Original vTank repeated a superseded strength buff. See $work"}
$afterBuff=$tankRun[([array]::IndexOf($tankRun,'PHASE acknowledged')+1)..([array]::IndexOf($tankRun,'PHASE finished')-1)]
if($afterBuff -match '^ACTION\t43\tCAST\t2\t'){throw "Original vTank kept recasting after the active buff arrived. See $work"}
$recipient='OBJECT',44,(Field 'Bob'),24,0,0,-21.5,-1.8,31,91,12,218103808,1 -join [char]9
$gift='OBJECT',52,(Field 'Test Stone'),16,43,0,-21.5,-1.8,31,90,12,218103808,700,218103810,43,218103814,1,218103834,128,'DESC',20480,0,0 -join [char]9
$toolEvents=@(
    'ENDREG';$begin;$state;$player;$recipient;$gift
    'OBJECT',53,(Field 'Pyreal'),16,43,0,0,0,0,0,0,218103808,273,218103810,43,218103814,5000,218103834,128,'DESC',20480,0,0 -join [char]9
    'ENTER';'TICK';'CHECKBAR';'VERIFYBAR';'VIEWS'
    State 44
    'UI','click','SetTarget' -join [char]9
    $state
    'UI','click','SetItemName' -join [char]9
    'UI','click','Go' -join [char]9
    'TICK';'TICK'
    'UI','click','Go' -join [char]9
    'VENDOR',55,-1,0,100000,1,0.5,1.2 -join [char]9
    'STOCK',200,(Field 'Lead Scarab'),9,0,0,0,0,0,0,0,218103808,700,218103834,4096,19,25,'DESC',8,0,0,-1 -join [char]9
    'ENDVENDOR'
    State 200 55
    'UI','tab','Notebook1',1 -join [char]9
    'UI','click','SetBuyItem' -join [char]9
    'UI','edit','txtBuyCount',1 -join [char]9
    'UI','click','GoBuy' -join [char]9
    'TICK';'VIEWS';'CHECK';'LOGOFF'
)
$doorEvents=@(
    Get-Content (Join-Path $root tables.txt)
    $begin;$state;$player
    # Start the plugin next to an open, appraised, usable door. Only bit 4 changes.
    'OBJECT',78,(Field 'Door'),26,0,0,-21.5,-1.8,31,91,12,218103811,2095644713,218103843,32,'DESC',16,0,4096,'PHYSICS',5 -join [char]9
    'IDENT',78,'B3',0 -join [char]9
    'ENTER'
    'COMMAND',(Field '/vt opt set OpenDoors true') -join [char]9
    'COMMAND',(Field '/vt opt set EnableNav true') -join [char]9
    'CHECKDOOR','open','bootstrap' -join [char]9
    'WIREON'
    'PHYSICS',78,1 -join [char]9
    'CHECKDOOR','closed' -join [char]9
    'PHYSICS',78,5 -join [char]9
    'CHECKDOOR','open' -join [char]9
    'CHECKDOOR','open' -join [char]9
    'PHYSICS',78,1 -join [char]9
    'CHECKDOOR','closed','use' -join [char]9
    'PHYSICS',78,5 -join [char]9
    # The original handler also sees ACE's On movement message for this use.
    'WIRE',1,1,[Convert]::ToBase64String([Convert]::FromHexString('4CF700004E000000000001000100000000003D00020000000B000000')) -join [char]9
    'CHECKDOOR','open' -join [char]9
    'LOGOFF'
)
$doorRun=Probe 'door' $Tank $doorEvents
if(@($doorRun -eq "ACTION`t43`tUSE`t78`t0").Count -ne 1){throw "Expected one use from vTank's door rule. See $work"}
Write-Host "Original vTank used the closed door once and skipped the open door on repeated checks."
$salvageEvents=@(
    Get-Content (Join-Path $root tables.txt)
    $begin;State 0;$player
    'OBJECT',91,(Field 'Ust'),40,43,0,0,0,0,0,0,218103810,43,218103834,536870912,'DESC',16384,0,0 -join [char]9
    'OBJECT',92,(Field 'Salvage test item'),8,43,0,0,0,0,0,0,218103810,43,218103834,128,'DESC',16384,0,0 -join [char]9
    'PACKLIST',43,'91:0','92:0' -join [char]9
    'ENTER'
    'COMMAND',(Field '/vt opt set EnableLooting true') -join [char]9
    'COMMAND',(Field '/vt opt set CombineSalvage false') -join [char]9
    'SALVAGESTEP',92 -join [char]9
    'LOGOFF'
)
$salvageRun=Probe 'salvage' $Tank $salvageEvents
$actions=@($salvageRun -match "^ACTION\s+43\s+(USE|SALVAGEADD|SALVAGE)\s")
$expected=@("ACTION`t43`tUSE`t91`t0","ACTION`t43`tSALVAGEADD`t92`t0","ACTION`t43`tSALVAGE`t0`t0")
if(($actions -join '|') -cne ($expected -join '|')){throw "Original salvage rule did not use, stage, and submit in order. See $work"}
Write-Host "Original vTank opened the Ust, staged its loot decision and submitted once."
function Stone([int]$id,[int]$outline){
    $record=@('OBJECT',$id,(Field 'Major Mana Stone'),16,43,0,0,0,0,0,0,218103810,43,218103834,524288)
    if($outline){$record+=218103824,$outline}
    ($record+@('DESC',16384,0,0)) -join [char]9
}
$manaEvents=@(
    Get-Content (Join-Path $root tables.txt)
    $begin;State 89;$player
    Stone 87 1;Stone 88 0
    'OBJECT',91,(Field 'Test Launcher'),9,43,0,0,0,0,0,0,218103810,43,218103834,256,218103825,4,218103826,16,218103843,655368,92,3,91,10,218103821,512,5,33426,'PLURAL',(Field 'Test Launchers'),'RADIUS',2.5,'WORK',7.25,'DESC',0x012C4D31,0,0 -join [char]9
    'PACKLIST',43,'87:0','88:0','91:0' -join [char]9
    'ENTER'
    'ITEMHEADER',91 -join [char]9
    'MANASTONES','configure',87,'full' -join [char]9
    'MANASTONES','check',88,'empty' -join [char]9
    Stone 87 0
    'MANASTONES','check',87,'empty' -join [char]9
    Stone 87 1
    'MANASTONES','check',87,'full' -join [char]9
    'COMMAND',(Field '/vt opt set RefillWornMana true') -join [char]9
    'COMMAND',(Field '/vt opt set RefillWornMana-Item-ManaPercent 50') -join [char]9
    'OBJECT',89,(Field 'Looted Ring'),4,43,0,0,0,0,0,0,218103810,43,218103824,1,218103834,8,'DESC',16512,0,0 -join [char]9
    'IDENT',89,'I107',1,'I108',100 -join [char]9
    'OBJECT',90,(Field 'Worn Ring'),4,43,0,0,0,0,0,0,218103810,43,218103834,8,'DESC',16384,0,0 -join [char]9
    'OBJECT',90,(Field 'Worn Ring'),4,43,0,0,0,0,0,0,218103818,43,218103819,65536,218103834,8,'DESC',163840,0,0 -join [char]9
    'MANASTONES','refill','skip' -join [char]9
    'IDENT',90,'I107',100,'I108',100 -join [char]9
    'MANASTONES','refill','skip' -join [char]9
    'IDENT',90,'I107',5,'I108',100 -join [char]9
    'MANASTONES','refill','use' -join [char]9
    'IDENT',90,'I108',100 -join [char]9
    'MANASTONES','refill','skip' -join [char]9
    'IDENT',89,'I105',1,'I107',5000,'I108',6000 -join [char]9
    'COMMAND',(Field '/vt opt set ManaTankMinimumMana 2000') -join [char]9
    'MANASTONES','drain',89 -join [char]9
    'OBJECT',76,(Field 'Corpse of Chicken'),27,0,0,0,0,32,91,12,218103808,21,218103834,512,'DESC',0,0,8213 -join [char]9
    'WIREON'
    # PublicUpdatePropertyInt: stone 87, UiEffects, clear the magical bit.
    'WIRE',1,1,[Convert]::ToBase64String([Convert]::FromHexString('CE02000001570000001200000000000000')) -join [char]9
    'MANASTONES','check',87,'empty' -join [char]9
    # Castle corpse, one drop. Deliver the native projection before the matching
    # network callback, including when the item's description omits its owner.
    $chicken=[int]0x80F0E129
    $open='WIRE',1,1,[Convert]::ToBase64String([Convert]::FromHexString('B0F700002B00000001000000960100004C0000000100000029E1F08000000000')) -join [char]9
    $create='45F7000029E1F080110000000000000000000000' + ('0100' * 9) + '0000' +
        '000000000700436869636B656E0000006500CB112000000000000000'
    'LOOTOPEN',76,"${chicken}:0" -join [char]9
    $open
    'TRACK','corpse',0,76 -join [char]9
    'TRACK','pendingloot',0,1 -join [char]9
    'OBJECT',$chicken,(Field 'Chicken'),6,76,0,0,0,0,0,0,218103808,101,218103810,76,218103834,32,'DESC',0,0,0 -join [char]9
    'WIRE',1,1,[Convert]::ToBase64String([Convert]::FromHexString($create)) -join [char]9
    'TRACK','pendingloot',0,0 -join [char]9
    'LOOTCLOSE',76 -join [char]9
    'WIRE',1,1,[Convert]::ToBase64String([Convert]::FromHexString('B0F700002B00000002000000520000004C000000')) -join [char]9
    'TRACK','corpse',0,0 -join [char]9
    'LOOTOPEN',76,"${chicken}:0" -join [char]9
    $open
    'TRACK','corpse',0,76 -join [char]9
    'TRACK','pendingloot',0,0 -join [char]9
    'LOGOFF'
)
$manaRun=Probe 'mana' $Tank $manaEvents
if($manaRun -notcontains 'Original vTank item headers verified'){throw "Original vTank did not receive item headers. See $work"}
$refills=@($manaRun -match '^ACTION\t43\t(SELECT|ACTIVATE|APPLY)\t')
if(($refills -join '|') -ne ("ACTION`t43`tSELECT`t43`t0|ACTION`t43`tACTIVATE`t87`t43|ACTION`t43`tSELECT`t89`t0|ACTION`t43`tAPPLY`t88`t89")){
    throw "Unexpected worn mana target or restored selection: $refills. See $work"
}
Write-Host "Original vTank distinguished filled and empty stones and recharged worn gear with looted gear selected."
$toolRun=Probe 'itemtool' $ItemTool $toolEvents 'VirindiItemTool.PluginCore'
if($toolRun -notcontains ('ACTION',43,'MOVE',52,44 -join [char]9)){throw "The Item Tool Give tab did not request the selected transfer. See $work"}
if($toolRun -notcontains ('ACTION',43,'BUY',55,0,'200:1' -join [char]9)){throw "The Item Tool Buy tab did not request one unit of the selected stock. See $work"}
if($toolRun -notcontains ('READY'+[char]9+'VIT') -or $toolRun -notcontains 'BAR OPEN verified' -or !($toolRun -match '^VIEW Virindi Item Tool tabs=[1-9]')){throw "Item Tool did not open its original view. See $work"}
Write-Host "Original Item Tool gift and purchase passed. Original vTank passed route and meta file switches ($routeCount waypoints, $metaCount rules), busy-state updates, inventory, buff and combat checks. Logs: $work"
