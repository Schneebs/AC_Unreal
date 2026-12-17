#requires -Version 7
# Run only with trusted, locally installed binaries. This exercises the original
# managed plugins in the test driver. It never connects to a game session.
param(
    [Parameter(Mandatory)][string]$Tank,
    [Parameter(Mandatory)][string]$GoArrow,
    [switch]$ReplayInGameView,
    [switch]$VerifyEditedBinding,
    [string]$MapArchive
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\..\..\TestOutput\Decal'))
$bridge = Join-Path $PSScriptRoot '..\..\..\Binaries\Win64\ACDecalHost.exe'
$tables = Join-Path $root 'tables.txt'
if (!(Test-Path -LiteralPath $tables)) { throw 'Run ACE.Plugins.Decal.FileService with -RetailDatDir and -TestDecalTables first.' }
$work = Join-Path $root ('Probe-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $work | Out-Null
$driver = Join-Path $work 'Driver.exe'
$compiler = Join-Path $env:WINDIR 'Microsoft.NET\Framework\v4.0.30319\csc.exe'
& $compiler /nologo /platform:x86 "/out:$driver" (Join-Path $PSScriptRoot 'Driver.cs')
if ($LASTEXITCODE) { throw 'Could not compile the original plugin test driver.' }
if($MapArchive){
    $cache=Join-Path $work 'GoArrow/.cache'
    New-Item -ItemType Directory -Path $cache -Force | Out-Null
    Copy-Item -LiteralPath $MapArchive -Destination (Join-Path $cache 'goarrow-maps-7ce08c9c71cea3c29.zip')
}
function New-DecalTestCommand([string]$Text) {
    "COMMAND`t$([Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($Text)))"
}

foreach ($path in @($GoArrow,$Tank)) {
    $dll = (Resolve-Path -LiteralPath $path).Path
    $hash = (Get-FileHash -LiteralPath $dll).Hash
    $isTank = $path -eq $Tank
    $name=if($isTank){'uTank2'}else{'GoArrow'}
    $records = @(
        if ($isTank) { Get-Content -LiteralPath $tables }
        "BEGIN`t43`tQWxpY2U=`tVGVzdA=="
        "STATE`t2095644713`t31`t90`t12`t45`t0`t1`t200`t500`t500`t400`t400`t350`t350`t500`t400`t350`t250`t250`t250`t250`t250`t250`t200`t200`t200`t200`t200`t200"
        "SKILL`t33`t2`t350`t300`tTGlmZSBNYWdpYw=="
        "BOOK`t1`t2"
        "ENCHANT`t1"
        "OBJECT`t43`tQWxpY2U=`t24`t0`t0`t-21.5`t-1.8`t31`t90`t12`t218103808`t1"
        "OBJECT`t51`tQmFn`t10`t43`t0`t0`t0`t0`t0`t0`t218103808`t3"
        "IDENT`t51`tI19`t5`tD10`t1.25`tP0`t2"
        'ENTER'
        'CHECKBAR'
        'VERIFYBAR'
        'VIEWS'
        # Click the same bar icon twice while the original view is visible.
        "OPEN`t1"
        'VIEWS'
        "OPEN`t1"
        'VIEWS'
        if($ReplayInGameView){
            $click=(Get-Content -LiteralPath (Join-Path $root ($name+'-view-click.txt')) -Raw).Trim()
            $click
            'VIEWS'
            "INPUT`t1`t0`tclose"
            'VIEWS'
            "OPEN`t1"
            'VIEWS'
        }
        'CHECK'
        if ($isTank) {
            "CHECKTANKDB`t0"
            'VERIFYDAT'
            Get-Content -LiteralPath (Join-Path $root 'palette.txt')
            "KEYMAP`tMovementForward`t73`tMovementStrafeLeft`t74"
            "CHECKMAPPING`tMovementForward`t73"
            "KEYMAP`tMovementForward`t85`tMovementStrafeLeft`t74"
            "CHECKMAPPING`tMovementForward`t85"
            # Match the Decal.Adapter parser on the wire including the original mask.
            "CHECKPROPERTYMAP`t$([Convert]::ToBase64String([Convert]::FromHexString('0800000000000000010000000800000002000006')))`t8`tlinks`t100663298"
            "CHECKPROPERTYMAP`t$([Convert]::ToBase64String([Convert]::FromHexString('4000000000000000010000000900000063000000')))`t64`tresources`t99"
            New-DecalTestCommand '/vt help'
            New-DecalTestCommand '/vt testspell 27'
            New-DecalTestCommand '/vt start'
            'TICK'
            New-DecalTestCommand '/vt stop'
            New-DecalTestCommand '/vt getdb'
            'TICK'
            "CHECKTANKDB`t1"
        } else {
            "CLICKQUERY`t413`t110011`t$([Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes('GoArrow_Example')))"
            "CLICKQUERY`t414`t1234`tQWxpY2U="
            New-DecalTestCommand '/goarrow help'
            New-DecalTestCommand '/goarrow to 42.0N, 33.6E'
            'TICK'
            "STATE`t2095644713`t32`t92`t12`t95`t0`t1`t200`t500`t500`t400`t400`t350`t350`t500`t400`t350`t250`t250`t250`t250`t250`t250`t200`t200`t200`t200`t200`t200"
            New-DecalTestCommand '/goarrow dereth on'
        }
        'TICK'
        if(!$isTank -and $MapArchive){'CHECKDUNGEONS'}
        if(!$isTank){'VIEWS';'CHECKHUDREPAINT'}
        "PORTAL`t1"
        "PORTAL`t0"
        "REMOVE`t51"
        if($isTank -and $VerifyEditedBinding){
            $registration=(Get-Content -LiteralPath (Join-Path $root 'vtank-key.txt') -TotalCount 1) -split "`t"
            $change=(Get-Content -LiteralPath (Join-Path $root 'edited-key.txt') -TotalCount 1) -split "`t"
            if($change[1] -ne "123.$($registration[1])"){throw 'Edited binding belongs to a different test registration'}
            "CHORD`t$($registration[1])`t$($change[2])"
            "CHECKCHORD`t$($registration[3])`t$($change[2])"
        }
        if($isTank){
            "GROUP`t43`t1"
            "FELLOW`t44`t30`t100`t90`t80`t12`t13`t14`t1`tQm9i`t1"
            "CHECKFELLOW`t1`t12"
            'WIREON'
            "WIRE`t0`t1`t$([Convert]::ToBase64String([Convert]::FromHexString('B1F700007B000000A600000000000000')))"
            "CHECKFELLOW`t0`t12"
            "WIRE`t1`t1`t$([Convert]::ToBase64String([Convert]::FromHexString('B0F700002B00000002000000A40000002C000000')))"
            "CHECKFELLOW`t0`tabsent"
        }
        'LOGOFF'
    )
    $result = $records | & $driver $bridge $dll test 2>&1 | ForEach-Object {
        if ("$_".StartsWith("TEXT`t")) { [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String("$($_)".Substring(5))) }
        else { "$_" }
    }
    $exit = $LASTEXITCODE
    $result | Set-Content -LiteralPath (Join-Path $work ((Split-Path $dll -Leaf) + '.log'))
    if ((Get-FileHash -LiteralPath $dll).Hash -ne $hash) { throw "Original DLL changed at $dll" }
    if(!$isTank -and ($result -notcontains 'CLICKWANT' -or $result -notcontains "CLICKRESULT`t413`t1" -or
        $result -notcontains "CLICKRESULT`t414`t0" -or !($result -match 'That was just an example'))){
        throw "Original GoArrow did not handle its own tagged link and pass through the other link. See $work"
    }
    if ($exit -or !($result -match '^VIEW .*tabs=[1-9]') -or !($result -contains 'BAR OPEN verified') -or
        ($result -match '^ACTION(?!\t43\tENDATTACK\t0\t0$)|did not handle|Missing(Method|Field)|TypeLoadException|InvalidCastException|^\[VTank\].*Exception "')) {
        throw "Failed compatibility checks for $dll. See $work"
    }
    $snapshots=@()
    $encoded=''
    foreach($line in $result){
        if($line -match '^VIEWPART\t1\t(.*)$'){$encoded+=$Matches[1]}
        if($line -eq "VIEWSHOW`t1"){
            $snapshots+=$encoded
            $encoded=''
        }
    }
    if(!$snapshots.Count){throw "No in-game view from $name"}
    $visibility=$result | Where-Object {$_ -in "VIEWSHOW`t1","VIEWHIDE`t1"} | Select-Object -First 3
    if(($visibility -join ',') -cne "VIEWSHOW`t1,VIEWHIDE`t1,VIEWSHOW`t1"){throw "Repeated bar clicks did not hide and restore $name. See $work"}
    $initial=[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($snapshots[0])) | ConvertFrom-Json
    if($initial.controls.Count -lt 2 -or $initial.controls[0].kind -ne 'tabs'){throw "Empty in-game view from $name"}
    if ($isTank) {
        if($result -notcontains "Verified CHECKTANKDB`t0" -or $result -notcontains "Verified CHECKTANKDB`t1" -or
            ($result -match '^\[VTank\] (Plugin version check unavailable|Unable to fetch info about the latest plugin version)') -or
            @($result -match '^\[VTank\] Checking for GameInfoDB update').Count -ne 1 -or
            @($result -match '^\[VTank\] GameInfoDB update unavailable; continuing with loaded data').Count -ne 1){
            throw "vTank offline startup or explicit /vt getdb failed. See $work"
        }
        if ($result -notcontains 'Verified retail material, species and skill lookup') {
            throw "The hosted FileService did not return the expected retail DAT entries. See $work"
        }
        $spellRange=$result | Select-String "This character's range with spell: ([0-9.]+)m\." | Select-Object -First 1
        if (!$spellRange -or [double]$spellRange.Matches[0].Groups[1].Value -le 0) {
            throw "Original vTank calculated no usable range for Flame Bolt I from the DAT. See $work"
        }
        $range = $initial.controls | Where-Object name -eq 'txtRange' | Select-Object -First 1
        if ($range.backArt -ne '4726') { throw 'vTank range edit lost its authored DAT background.' }
    } else {
        if($result -notcontains 'Verified GoArrow repeated redraw and reveal'){throw "GoArrow redraw or reveal failed. See $work"}
        if($MapArchive -and ($result -notcontains 'DUNGEONS verified original async index/map completion and aged cache reuse' -or
            ($result -match '^<\{ GoArrow.*Error \[WebException\]'))){throw "GoArrow map recovery failed. See $work"}
        if ($initial.controls.name -contains 'Label5311') { throw 'A label outside the GoArrow root notebook was drawn.' }
        $check = $initial.controls | Where-Object name -eq 'chkShowArrow' | Select-Object -First 1
        $edit = $initial.controls | Where-Object name -eq 'edtArrowCoords' | Select-Object -First 1
        if ($check.font -ne 'Times New Roman' -or $check.points -ne 8 -or !$check.bold -or
            $edit.backArt -ne '4410' -or $edit.ink -ne -1) { throw 'GoArrow lost its authored font or edit colors and artwork.' }
    }
    $snapshots[0] | Set-Content (Join-Path $root ($name+'-view.txt')) -Encoding utf8NoBOM
    if($ReplayInGameView){
        if($snapshots.Count -lt 4 -or @($result -eq "VIEWHIDE`t1").Count -lt 2){throw "Close and reopen failed for $name"}
        if ($initial.skin) {
            $reopened=[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($snapshots[3])) | ConvertFrom-Json
            if ($reopened.skin -cne $initial.skin) { throw "Reopening $name from its bar lost the saved skin." }
        }
        $changed=[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($snapshots[2])) | ConvertFrom-Json
        if($changed.controls[0].index -ne [int](($click -split "\t")[-1])){throw "Original tab did not follow the Slate click for $name"}
    }
    if ($isTank) {
        $firstKey=$result | Where-Object {$_ -match '^KEYADD\t'} | Select-Object -First 1
        if(!$firstKey){throw "Missing vTank key registration. See $work"}
        $firstKey | Set-Content -LiteralPath (Join-Path $PSScriptRoot '../../../../TestOutput/Decal/vtank-key.txt') -Encoding utf8NoBOM
        if (!($result -match '^BAR\t[1-9]\d*\t[^\t]+\t@[A-Za-z0-9+/=]{5464}$')) { throw "Missing vTank toolbar resource icon. See $work" }
        if (!($result -match '^HOTKEYS [1-9]') -or !($result -match 'Macro started') -or !($result -match 'Macro stopped') -or
            !(Test-Path -LiteralPath (Join-Path $work 'uTank2\--Alice_Test.usd'))) { throw "vTank profile or commands failed. See $work" }
    } else {
        if (!($result -match '^BAR\t[1-9]\d*\tR29BcnJvdw==\t8064$') -or
            ($result -match '^BAR\t-\d+\t[^\t]+\t@').Count -lt 3) { throw "Missing GoArrow view or HUD artwork. See $work" }
        $packed=@{}
        $hudFrames=0
        foreach($line in $result){
            if($line -match '^VIEWPART\t(-\d+)\t(.+)$'){$packed[$Matches[1]]+=$Matches[2]}
            if($line -match '^VIEWSHOW\t(-\d+)$'){
                $id=$Matches[1]
                $hud=[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($packed[$id])) | ConvertFrom-Json
                $bytes=[IO.MemoryStream]::new([Convert]::FromBase64String($hud.pixels))
                $gzip=[IO.Compression.GZipStream]::new($bytes,[IO.Compression.CompressionMode]::Decompress)
                $raw=[IO.MemoryStream]::new()
                try{$gzip.CopyTo($raw);if($raw.Length -ne $hud.bw*$hud.bh*4){throw 'Incorrect in-game HUD pixel count'}}
                finally{$raw.Dispose();$gzip.Dispose();$bytes.Dispose()}
                if(!$hudFrames){$packed[$id] | Set-Content (Join-Path $root 'GoArrow-hud.txt') -Encoding utf8NoBOM}
                $packed.Remove($id)
                ++$hudFrames
            }
        }
        if(!$hudFrames){throw "GoArrow painted no in-game HUD surfaces. See $work"}
        $settings = Get-Content -LiteralPath (Join-Path $work 'GoArrow\settings.xml') -Raw
        if (!$settings.Contains('<arrowTarget coords="42.0N, 33.6E"') -or !($result -match '^PAINT [1-9]')) {
            throw "GoArrow did not save the requested target or repaint its HUD. See $work"
        }
    }
    Write-Host ($result -match '^VIEW |^PAINT |^HOTKEYS |Macro started|Macro stopped')
}
Write-Host "Offline compatibility checks passed. Review plugin diagnostics in $work"
