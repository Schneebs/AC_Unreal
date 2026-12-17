#requires -Version 7
# Supply trusted original DLL paths explicitly. Capture their BAR messages,
# run the editor toolbar test with -TestDecalOriginalBars, then replay its OPEN messages.
param(
    [Parameter(Mandatory)][string[]]$PluginDll,
    [switch]$ReplayToolbar,
    [switch]$UpstreamMagCommands
)
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../../../TestOutput/Decal'))
$bridge=(Resolve-Path (Join-Path $PSScriptRoot '../../../Binaries/Win64/ACDecalHost.exe')).Path
$work=Join-Path $root ('OriginalViews-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $work | Out-Null
$driver=Join-Path $work Driver.exe
& "$env:WINDIR/Microsoft.NET/Framework/v4.0.30319/csc.exe" /nologo /platform:x86 "/out:$driver" (Join-Path $PSScriptRoot Driver.cs)
if($LASTEXITCODE){throw 'Test driver compilation failed.'}
Copy-Item -LiteralPath ($bridge+'.config') -Destination ($driver+'.config')
function Encode([string]$Value){[Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($Value))}
function Get-TreeStatsAllegiancePacket {
    $stream=[IO.MemoryStream]::new()
    $writer=[IO.BinaryWriter]::new($stream)
    function Write-Text([string]$value){
        $bytes=[Text.Encoding]::ASCII.GetBytes($value)
        $writer.Write([uint16]$bytes.Length)
        $writer.Write($bytes)
        while($stream.Position % 4){$writer.Write([byte]0)}
    }
    try{
        foreach($word in 0xF7B0,43,1,0x20,3,37,1){$writer.Write([int]$word)}
        $writer.Write([uint16]4);$writer.Write([uint16]11) # member count and hierarchy version
        $writer.Write([uint16]0);$writer.Write([uint16]16) # empty officer table
        $writer.Write([byte[]]::new(20)) # officer titles and broadcast counters
        Write-Text '';Write-Text ''
        $writer.Write([byte[]]::new(36)) # chat room and bind point
        Write-Text 'Probe Allegiance'
        $writer.Write([byte[]]::new(12)) # last naming time, lock and approved vassal
        foreach($row in @(@(0,66,9,'Probe Monarch'),@(66,67,7,'Probe Patron'),@(67,43,4,'Alice'),@(43,68,3,'Probe Vassal'))){
            if($row[0]){$writer.Write([int]$row[0])}
            foreach($word in $row[1],0,0,9){$writer.Write([int]$word)}
            $writer.Write([byte]2);$writer.Write([byte]1);$writer.Write([uint16]$row[2])
            $writer.Write([byte[]]::new(16))
            Write-Text $row[3]
        }
        [Convert]::ToBase64String($stream.ToArray())
    }finally{$writer.Dispose();$stream.Dispose()}
}
. (Join-Path $PSScriptRoot MagChatFilterCases.ps1)
$state="STATE`t2095644713`t31`t90`t12`t45`t0`t1`t200`t500`t500`t400`t400`t350`t350`t500`t400`t350`t250`t250`t250`t250`t250`t250`t200`t200`t200`t200`t200`t200"
$entries=@{SSSort='SSSort.PluginCore';VirindiSense='VirindiSense.PluginCore';VirindiReporter='VirindiReporter.PluginCore';VCS5='VCS5.PluginCore';Radar='Commander.Radar.PluginCore';SkunkVision_CSharp='SkunkVision_CSharp.Plugin'}
$bars=@()
$entries['VirindiItemTool']='VirindiItemTool.PluginCore'
$entries['Integrator2Client']='Integrator2Client.PluginCore'
$entries['VirindiHotkeySystem']='VirindiHotkeySystem.PluginCore'
$entries['VirindiGlobalInventory']='VirindiGlobalInventory.PluginCore'
$entries['MagTools']='MagTools.PluginCore'
$entries['TreeStats']='TreeStats.PluginCore'
$entries['TargetHUD']='TargetHUD.PluginCore'
$entries['ACPlus']='ACPlus.PluginCore'
$entries['ChaosHelper']='ChaosHelper.PluginCore'
$clicks=@{}
if($ReplayToolbar){
    foreach($line in Get-Content -LiteralPath (Join-Path $root 'registered-clicks.txt')){
        $name,$action=$line -split "`t",2
        $clicks[$name]=$action
    }
}
foreach($path in $PluginDll){
    $file=(Resolve-Path -LiteralPath $path).Path
    $name=[IO.Path]::GetFileNameWithoutExtension($file)
    if(!$entries.ContainsKey($name)){throw "No original interaction test for $name"}
    $hash=(Get-FileHash -LiteralPath $file).Hash
    if($name -eq 'ChaosHelper'){
        $retailIni=Join-Path (Split-Path $file) 'chaoshelper.ini'
        $iniHash=(Get-FileHash -LiteralPath $retailIni).Hash
    }
    $filterDecisions=@{}
    $events=@(
        'ENDREG'
        if($name -in 'SSSort','VirindiGlobalInventory','MagTools','Integrator2Client','TreeStats','ACPlus'){Get-Content (Join-Path $root tables.txt)}
        "BEGIN`t43`tQWxpY2U=`tVGVzdA=="
        "$state`t5100000000`t0`t100"
        if($name -in 'VirindiGlobalInventory','TreeStats'){
            "CHARINFO`t1700000000`t84`t25200`t3`t7`t$(Encode 'Male')`t$(Encode 'Aluvian')`t12`t5000000000`t5`t230"
            foreach($id in 1..6){"ATTRIBUTE`t$id`t200`t250`t100`t12345"}
            "SKILL`t33`t2`t350`t300`t$(Encode 'Life Magic')`t20`t54321`t10"
            "VITALDETAIL`t2`t450`t500`t500`t100`t4321"
        }
        if($name -eq 'TreeStats'){
            # Login property maps with zero integers and one character name, as read by the beta.
            $properties=[Convert]::FromHexString('9100000000000000000000000000000001000000010000000500416C69636500')
            "PROPERTIES`t$([Convert]::ToBase64String($properties))"
            "VITALDETAIL`t4`t400`t400`t400`t100`t4321"
            "VITALDETAIL`t6`t350`t350`t350`t100`t4321"
            "ALLEGIANCE`t37`tM:66:1:2:9:$(Encode 'Probe Monarch')`tP:67:2:1:7:$(Encode 'Probe Patron')`tV:68:3:2:3:$(Encode 'Probe Vassal')"
        }
        "OBJECT`t43`tQWxpY2U=`t24`t0`t0`t-21.5`t-1.8`t31`t90`t12`t218103808`t1"
        'ENTER'
        if($name -eq 'TreeStats'){
            'WIREON'
            "WIRE`t1`t1`t$(Get-TreeStatsAllegiancePacket)"
        }
        'TICK'
        if($name -eq 'ACPlus'){
            "COMMAND`t$(Encode '/ac+')"
            "CHECKACPLUS`topen`t0"
            "OPEN`t-1"
            "CHECKACPLUS`tclosed`t0"
            "$state`t5100001234`t0`t100"
            if($ReplayToolbar){$clicks[$name]}else{"OPEN`t-1"}
            "CHECKACPLUS`topen`t1234"
        }elseif($ReplayToolbar){
            if($clicks[$name] -notmatch '^OPEN\t[1-9][0-9]*$'){throw "Missing Slate click for $name"}
            'HIDEBAR'
            $clicks[$name]
        }else{'CHECKBAR'}
        if($name -ne 'ACPlus'){'VERIFYBAR'}
        'VIEWS'
        switch($name){
            'ChaosHelper' {
                "UI`tchoice-name`tConfigFiles`tchaoshelper_config.txt"
                "UI`trow`tPopoutList`tPorts"
                "UI`tselect`tPopoutList`tPorts`t1"
                'VIEWS'
                "UI`tclick`tPorts_Button_01"
                if([Reflection.AssemblyName]::GetAssemblyName($file).Version -ge [Version]'2.2.6.0'){
                    "UI`ttab`tnbMain`t1"
                    'VIEWS'
                    "UI`tpointer-center`tEmotes_ToggleButton_07"
                    "UI`tpointer-center`tEmotes_ToggleButton_07"
                }
                "COMMAND`t$(Encode '/ch setprofile chaoshelper_config.txt')"
                'CHECKBAR'
                'VERIFYBAR'
                'VIEWS'
                "UI`trow`tPopoutList`tPorts"
                "UI`tedit`tChatCommand`t/a"
                "UI`tclick`tChatCommandSet"
                'CHECKBAR'
                'VERIFYBAR'
                'VIEWS'
                "UI`tclick`tSaveIni"
            }
            'TreeStats' {
                "UI`tclick`tbtnAddCharacter"
                "UI`tclick`tbtnRemoveCharacter"
                "COMMAND`t$(Encode '/treestats add')"
                "COMMAND`t$(Encode '/treestats rem')"
                'CHECKTREESTATS'
            }
            'Integrator2Client' {'CHECK'}
            'TargetHUD' {
                "COMMAND`t$(Encode '/thud reload')"
                "OBJECT`t78`t$(Encode 'Probe Mosswart')`t5`t0`t0`t-21.5`t-1.8`t31`t90`t12`t218103808`t1"
                $selected=$state.Split("`t");$selected[6]='78';$selected -join "`t"
                'CHECKTARGETHUD'
            }
            'MagTools' {
                'CHECK'
                "OBJECT`t52`t$(Encode 'Probe Sword')`t1`t43`t0`t0`t0`t0`t0`t0`t218103817`t0`t218103818`t43`t218103819`t1048576"
                "OBJECT`t53`t$(Encode 'Pack Item')`t1`t43`t0`t0`t0`t0`t0`t0`t218103817`t0`t218103810`t43"
                "MAGTEST`texport`tstart"
                "IDENT`t52`tI10`t1048576"
                "MAGTEST`texport`tworn"
                "OBJECT`t52`t$(Encode 'Probe Sword')`t1`t43`t0`t0`t0`t0`t0`t0`t218103817`t1`t218103810`t43"
                "IDENT`t52`tI10`t1048576"
                "MAGTEST`texport`tstart"
                "MAGTEST`texport`tempty"
                "MAGTEST`tsettingsimport"
                "MAGTEST`tchatsize"
                "MAGTEST`twindow"
                foreach($cmd in 'send enter','send pause','send f4','send f12','send cntrl+a','movement w 200','jump 100','click 31 23'){
                    "COMMAND`t$(Encode ('/mt '+$cmd))"
                }
                if($UpstreamMagCommands){
                    "OBJECT`t78`t$(Encode 'Probe Monster')`t5`t0`t0`t-21.5`t-1.8`t31`t90`t12`t218103808`t1"
                    $combat=$state.Split("`t");$combat[6]='78';$combat[7]='2';$combat -join "`t"
                    "COMMAND`t$(Encode '/mt send del')"
                    "COMMAND`t$(Encode '/mt attack_melee')"
                }
                'TICK'
                if($UpstreamMagCommands){"MAGTEST`twindowcheck`tupstream"}else{"MAGTEST`twindowcheck"}
                "OBJECT`t51`t$(Encode 'Clay Figurine')`t16`t43`t0`t0`t0`t0`t0`t0`t218103817`t1"
                "OBJECT`t75`t$(Encode 'Test Merchant')`t12`t0`t0`t-21.5`t-1.8`t32`t90`t12`t218103808`t1"
                "OBJECT`t77`t$(Encode 'Test Friend')`t24`t0`t0`t-21.5`t-1.8`t32`t90`t12`t218103808`t1"
                "COMMAND`t$(Encode '/mt cast 27 on Test Friend')"
                "COMMAND`t$(Encode '/mt fellow recruit Test Friend')"
                foreach($cmd in @('selectp Figurine','usei Clay Figurine','give Clay Figurine to Test Merchant','drop Clay Figurine',
                    'face 90','combatstate melee','trade add Clay Figurine','trade accept','trade decline','trade reset','trade end',
                    'fellow create Probe Fellowship','fellow open','fellow close','fellow quit','fellow disband','click ok','click yes','click no',
                    'opt set misc.maxfps 35')){
                    "COMMAND`t$(Encode ('/mt '+$cmd))"
                }
                'TICK'
                New-MagChatFilterEvents $filterDecisions
                "OBJECT`t199`t$(Encode 'Lead Scarab')`t9`t43`t0`t0`t0`t0`t0`t0`t218103808`t700"
                "VENDOR`t75`t-1`t0`t100000`t1`t0.5`t1"
                "STOCK`t200`t$(Encode 'Lead Scarab')`t9`t0`t0`t0`t0`t0`t0`t0`t218103808`t700`t218103834`t4096`t19`t25`tDESC`t8`t0`t0`t-1"
                'ENDVENDOR'
                foreach($cmd in 'vendor addbuy Lead Scarab 4','vendor clearbuy','vendor addbuyp Scarab 2','vendor buy',
                    'vendor addsell Clay Figurine','vendor clearsell','vendor addsellp Figurine','vendor sell'){
                    "COMMAND`t$(Encode ('/mt '+$cmd))"
                }
                "COMMAND`t$(Encode '/mt logout')"
            }
            'VirindiGlobalInventory' {
                'CHECKVGIDATA'
                "UI`tclick`tchkEnableThisCharEverything"
                'TICK'
                "OBJECT`t51`t$(Encode 'Probe Sword')`t1`t43`t100663298`t0`t0`t0`t0`t0`t218103808`t1"
                "IDENT`t51`tI19`t100`tI28`t8"
                'TICK'
                "UI`tedit`ttxtFilter_Name`tProbe"
                "UI`tclick`tcmdSearch"
                'TICK'
                "UI`trow`tlstResults`tProbe Sword"
                'CHECK'
            }
            'VirindiHotkeySystem' {
                $binding=if($ReplayToolbar){(Get-Content -LiteralPath (Join-Path $root 'brokered-key.txt') -TotalCount 1)}else{
                    "BIND`t123.7`t$(Encode 'Probe plugin')`t$(Encode 'Probe binding')`t$(Encode 'Probe action')`t65`t1"
                }
                $parts=$binding -split "`t"
                $keyName=[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($parts[3]))
                $binding
                if(!$ReplayToolbar){
                    $binding # replay the same token
                    $binding.Replace("123.7","124.8") # replacement arrives before the old token drops
                }
                'TICK'
                "UI`tselect`tlstKeys`t$keyName"
                "UI`tclick`tcmdUnsetKey"
                'TICK'
                "UI`tselect`tlstKeys`t$keyName"
                "UI`tclick`tcmdSetKey"
                "UI`tkey`tlstKeys`t66"
                'TICK'
                if(!$ReplayToolbar){
                    "UNBIND`t123.7"
                    "CHECKEDITORKEY`tProbe plugin`tProbe binding`t66"
                    "BIND`t125.9`t$(Encode 'Another plugin')`t$($parts[3])`t$($parts[4])`t67`t1"
                    "UNBIND`t124.8"
                    "CHECKEDITORKEY`tProbe plugin`tProbe binding`t-1"
                    "CHECKEDITORKEY`tAnother plugin`tProbe binding`t67"
                    $binding
                    "CHECKEDITORKEY`tProbe plugin`tProbe binding`t66"
                    "SEEDEDITORKEY`tEditor owner`tOwned binding`t68"
                    "BIND`t126.1`t$(Encode 'Editor owner')`t$(Encode 'Owned binding')`t$($parts[4])`t65`t1"
                    "UNBIND`t126.1"
                    "CHECKEDITORKEY`tEditor owner`tOwned binding`t68"
                }
            }
            'VirindiItemTool' {
                "UI`ttab`tNotebook1`t1"
                'CHECK'
            }
            'SkunkVision_CSharp' {
                "UI`tclick`tchkSlope"
                "UI`tclick`tchkWater"
                "UI`tclick`tchkLight"
            }
            'VirindiSense' {
                "UI`tedit`ttxtNewName`tProbe Mosswart"
                "UI`tclick`tcmdAdd"
                "UI`trow`tlstSetup`tProbe Mosswart"
                "OBJECT`t97`t$(Encode 'Probe Mosswart')`t5`t0`t0`t-21.5`t-1.8`t32`t91`t12`t218103808`t1"
                "UI`ttab`tNotebook1`t0"
                'VIEWS'
                "RESIZE`t420`t490"
                "RESIZE`t220`t290"
            }
            'VirindiReporter' {
                "$state`t5100001234`t0`t100"
                "UI`tclick`tcmdReport"
                "UI`tclick`tcmdReportA"
                "UI`tclick`tcmdReportF"
            }
            'VCS5' {
                'CHATMODE'
                "UI`tedit`tiWindows`t1"
                "UI`tedit`tiAction`t0"
                "UI`tedit`tiPattext`tProbe Mosswart"
                "UI`tchoice-name`tiChangecolor`tFilter"
                "UI`tclick`tbChange"
                "UI`trow`tfilterlist`tProbe Mosswart"
                "CHATQUERY`t301`t3`t0`t0`t$(Encode 'Probe Mosswart')"
                "CHATQUERY`t302`t3`t0`t0`t$(Encode 'Nearby Drudge')"
                "UI`tedit`tiPattext`tProbe Drudge"
                "UI`tedit`tiWindows`t3"
                "UI`tedit`tiAction`t0"
                "UI`tchoice-name`tiChangecolor`tWhite"
                "UI`tclick`tbChange"
                "CHATQUERY`t303`t3`t0`t0`t$(Encode 'Probe Drudge')"
            }
            'Radar' {
                "OBJECT`t97`t$(Encode 'Probe Mosswart')`t5`t0`t0`t-21.5`t-1.8`t32`t91`t12`t218103808`t1"
                "UI`tclick`tRescan"
                "UI`trow`tMonsterList`tProbe Mosswart"
            }
            'SSSort' {
                foreach($id in 51,52){
                    "OBJECT`t$id`t$(Encode "Stone $id")`t16`t43`t0`t0`t0`t0`t0`t0`t218103817`t$($id-51)"
                    $mana=if($id -eq 51){300}else{100}
                    "IDENT`t$id`tI107`t$mana"
                }
                "COMMAND`t$(Encode '/sort mode mana')"
                "UI`tclick`tbtnMainPack"
                'TICK'
                "OBJECT`t52`t$(Encode 'Stone 52')`t16`t43`t0`t0`t0`t0`t0`t0`t218103817`t0"
            }
        }
        'LOGOFF'
    )
    $result=$events | & $driver $bridge $file test $entries[$name] 2>&1 | ForEach-Object {
        if("$_".StartsWith("TEXT`t")){[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String("$_".Substring(5)))}else{"$_"}
    }
    $exit=$LASTEXITCODE
    $log=Join-Path $work ($name+'.log')
    $result | Set-Content -LiteralPath $log
    if($name -eq 'VirindiSense'){
        $parts=@{}
        $skin=$null
        $captured=$false
        $expanded=$false
        foreach($line in $result){
            $f=$line -split [char]9,3
            if($f[0] -eq 'VIEWPART'){$parts[$f[1]]+=$f[2]}
            if($f[0] -ne 'VIEWSHOW'){continue}
            $frame=[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($parts[$f[1]]))|ConvertFrom-Json -AsHashtable
            $parts.Remove($f[1])
            if($frame.skin){$skin=$frame.skin}
            $list=$frame.controls|Where-Object name -eq 'lstDetected'
            if($list -and $list.rows.Count -and ($list.rows[0].art -contains '4600')){
                if($frame.w -eq 420){
                    $expanded=$list.w -ge 420 -and $list.h -ge 440 -and $list.widths[0] -gt 70
                    continue
                }
                if($skin){$frame.skin=$skin}
                Encode ($frame|ConvertTo-Json -Depth 50 -Compress) | Set-Content -LiteralPath (Join-Path $root 'VirindiSense-view.txt') -Encoding utf8NoBOM
                $captured=$true
            }
        }
        if(!$captured -or !$expanded){throw "Missing original or expanded Virindi Sense detection list. See $log"}
    }
    $expected=switch($name){
        'ACPlus' {'^Verified AC\+ open with 1234 earned XP$'}
        'ChaosHelper' {"^ACTION\t43\tCHATCOMMAND\t0\t0\t$(Encode '/f !portal')$"}
        'TreeStats' {'Now tracking Test-Alice\.'}
        'TargetHUD' {'^Verified TargetHUD monster selection and debuff database$'}
        'Integrator2Client' {'^VIEW Virindi Integrator2 - (Connecting|Disconnected) tabs=4$'}
        'MagTools' {'^VIEW Mag-Tools tabs=[1-9][0-9]*$'}
        'VirindiGlobalInventory' {'^VIEW Virindi Global Inventory tabs=[1-9]$'}
        'VirindiHotkeySystem' {"^KEYSET\t$([regex]::Escape($parts[1]))\t66$"}
        'SkunkVision_CSharp' {'^TERRAIN\t7\t'}
        'VirindiItemTool' {'^VIEW Virindi Item Tool tabs=[3-9]$'}
        'SSSort' {'^ACTION\t43\tPACK\t52\t43\t0\t0$'}
        'VirindiReporter' {"You've made 1,234 XP"}
        default {'^ROW verified Probe Mosswart$'}
    }
    if($exit -or ($name -ne 'ACPlus' -and $result -notcontains 'BAR OPEN verified') -or !($result -match $expected) -or
       ($result -match 'Missing(Method|Field)|TypeLoadException|InvalidCastException') -or (Get-FileHash -LiteralPath $file).Hash -ne $hash){
        throw "$name failed. See $log"
    }
    if($name -eq 'VirindiReporter'){
        $reports=@($result | Where-Object {$_ -match '^ACTION\t43\tCHATCOMMAND\t0\t0\t'} | ForEach-Object {
            [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String(($_ -split "`t")[-1]))
        })
        if($result -notcontains "READY`tVirindiReporter" -or $reports.Count -ne 2 -or
           $reports[0] -notlike "/a You've made 1,234 XP *" -or $reports[1] -notlike "/f You've made 1,234 XP *" -or
           $result -match 'compatibility unavailable for outgoing chat'){
            throw "Expected one allegiance report and one fellowship report from the original buttons. See $log"
        }
    }
    if($name -eq 'ChaosHelper'){
        $saved=Get-Content -LiteralPath (Join-Path $work 'ChaosHelper/chaoshelper.ini')
        if($saved -notcontains 'sendchatcommand:/a' -or (Get-FileHash -LiteralPath $retailIni).Hash -ne $iniHash -or
            ($result -match '^BAR\t').Count -lt 2){throw "Profile reload or isolated settings save failed. See $log"}
    }
    if($name -eq 'ChaosHelper' -and [Reflection.AssemblyName]::GetAssemblyName($file).Version -ge [Version]'2.2.6.0'){
        foreach($command in '/say *kneel*','/say *nod*'){
            if($result -notcontains "ACTION`t43`tCHATCOMMAND`t0`t0`t$(Encode $command)"){throw "Missing toggle action $command. See $log"}
        }
        $parts=@{}
        $frames=@(foreach($line in $result){
            $f=$line -split "`t",3
            if($f[0] -eq 'VIEWPART'){$parts[$f[1]]+=$f[2]}
            if($f[0] -ne 'VIEWSHOW'){continue}
            $frame=[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($parts[$f[1]]))|ConvertFrom-Json
            $parts.Remove($f[1])
            $frame.controls | Where-Object { $_.name -eq 'Emotes_ToggleButton_07' -and $_.kind -eq 'canvas' } | ForEach-Object pixels
        })
        if($frames.Count -lt 5 -or !$frames[0] -or $frames[0] -ceq $frames[2] -or $frames[0] -cne $frames[-1]){
            throw "The custom toggle did not repaint and return to its original appearance. See $log"
        }
    }
    if($name -eq 'VirindiGlobalInventory' -and ($result -notcontains 'VGI original character snapshot verified' -or
        $result -notcontains 'ROW verified Probe Sword')){throw "GlobalInventory did not track character/item data. See $log"}
    if($name -eq 'TreeStats'){
        $json=$result -cmatch '^TREESTATS\t'
        if($json.Count -ne 1 -or @($result -match 'No longer tracking Test-Alice\.').Count -ne 2 -or
            @($result -match 'Now tracking Test-Alice\.').Count -ne 2 -or $result -notcontains "READY`tTreeStats"){throw "Missing TreeStats report, control or command event. See $log"}
        $stats=($json[0] -split "`t",2)[1] | ConvertFrom-Json
        if($stats.name -cne 'Alice' -or $stats.server -cne 'Test' -or $stats.total_xp -ne 5100000000 -or
            $stats.attribs.strength.base -ne 200 -or $stats.vitals.health.base -ne 450 -or
            $stats.skills.life_magic.base -ne 300 -or $stats.skills.life_magic.training -cne 'Trained' -or
            $stats.skills.arcane_lore.training -cne 'Unusable'){
            throw "Incorrect TreeStats character report. See $log"
        }
        if($stats.monarch.name -cne 'Probe Monarch' -or $stats.monarch.followers -ne 37 -or
             $stats.patron.name -cne 'Probe Patron' -or $stats.vassals[0].name -cne 'Probe Vassal'){
            throw "Incorrect TreeStats allegiance data. See $log"
        }
    }
    if($name -eq 'VCS5'){
        foreach($decision in "CHATWANT","CHATRESULT`t301`t1`t0","CHATRESULT`t302`t0`t0","CHATRESULT`t303`t1`t0"){
            if($result -cnotcontains $decision){throw "Missing original VCS5 decision $decision. See $log"}
        }
        $replacement=@($result -ceq "CHATOUT`t2`t3`t$(Encode 'Probe Drudge')")
        if($replacement.Count -ne 1 -or $result -cmatch ("^CHATOUT\t.*\t"+[regex]::Escape((Encode 'Probe Mosswart'))+'$')){
            throw "Incorrect original VCS5 replacement or routing. See $log"
        }
    }
    if($name -eq 'MagTools'){
        if($result -notcontains 'Verified Mag equipment export worn' -or $result -notcontains 'Verified Mag equipment export empty' -or
            $result -notcontains "ACTION`t43`tID`t52`t0"){throw "Equipment export or appraisal failed. See $log"}
        if($result -notcontains 'Original MagTools scoped viewport input verified'){throw "No game-window input verification. See $log"}
        if($result -notcontains 'Isolated Mag retail settings and profile import verified'){throw "No profile import verification. See $log"}
        foreach($action in @('CHATSIZE 1 0','CHATSIZE 0 0','CAST 27 77','FELLOWRECRUIT 77 0','SELECT 51 0','USE 51 0','GIVE 51 75','DROP 51 0','FACE 90000 0','MODE 2 0',
            'TRADEADD 51 0','TRADEACCEPT 0 0','TRADEDECLINE 0 0','TRADERESET 0 0','TRADEEND 0 0',
            'BUY 75 0 200:2','SELL 75 0 51:1',
            ('FELLOWCREATE 0 0 '+(Encode 'Probe Fellowship')),'FELLOWOPEN 1 0','FELLOWOPEN 0 0',
            'FELLOWQUIT 0 0','FELLOWQUIT 1 0','DIALOG 0 0','DIALOG 1 0','DIALOG 2 0','LOGOUT 0 0')){
            if($result -cnotcontains ("ACTION`t43`t"+$action.Replace(' ',"`t"))){throw "Missing original /mt action: $action. See $log"}
        }
        foreach($decision in $filterDecisions.Values){
            if($result -cnotcontains $decision.Result){throw "Incorrect filter decision for $($decision.Case), expected $($decision.Result). See $log"}
        }
        Write-Host "Verified $($filterDecisions.Count) chat and status decisions through the 29 original filter controls."
        if(!($result -match '^MAGFPS\t35\t')){throw "Missing original MaxFPS setting. See $log"}
    }
    if(!$ReplayToolbar -and $name -eq 'VirindiHotkeySystem'){
        if ($result -notcontains "KEYSET`t124.8`t66" -or $result -notcontains "KEYSET`t126.1`t68" -or
            @($result -ceq "KEYSET`t123.7`t65").Count -ne 1 -or @($result -cmatch '^EDITOR KEY verified ').Count -ne 5){
            throw "Duplicate registration, remap, or key ownership check failed. See $log"
        }
    }
    if($ReplayToolbar -and $name -eq 'VirindiHotkeySystem'){
        $returned=$result | Where-Object {$_ -match $expected} | Select-Object -Last 1
        $returned | Set-Content -LiteralPath (Join-Path $root 'edited-key.txt') -Encoding utf8NoBOM
    }
    $barPattern=if($name -eq 'ACPlus'){'^BAR\t-1\t'}else{'^BAR\t[1-9][0-9]*\t'}
    $record=$result | Where-Object {$_ -match $barPattern} | Select-Object -First 1
    if($name -eq 'ACPlus' -and ($record -cne "BAR`t-1`t$(Encode 'AC+')`t100690410" -or $result -notcontains "READY`tACPlus" -or $result -notcontains 'LOGOFFCOMPLETE')){
        throw "Missing AC+ command registration, original HUD bar icon, or logoff acknowledgement. See $log"
    }
    if(!$record){throw "Missing toolbar registration from $name"}
    $art=($record -split "`t",4)[3]
    if($name -eq 'Integrator2Client' -and ($art -ne '9255' -or $result -match 'no such table|Unhandled Exception')){
        throw "Integrator failed to initialize its private profile or toolbar icon. See $log"
    }
    if($name -in 'Radar','VirindiHotkeySystem' -or ($name -in 'TreeStats','ChaosHelper' -and $art.StartsWith('@'))){
        if(!$art.StartsWith('@') -or [Convert]::FromBase64String($art.Substring(1)).Length -ne 4096){throw "Missing original $name bitmap"}
    }elseif($art -notmatch '^[1-9][0-9]*$'){throw "Missing original portal icon for $name"}
    $bars+="$name`t$record"
    Write-Host "$name passed ($log)"
}
if(!$ReplayToolbar){$bars | Set-Content -LiteralPath (Join-Path $root 'registered-bars.txt') -Encoding utf8NoBOM}
