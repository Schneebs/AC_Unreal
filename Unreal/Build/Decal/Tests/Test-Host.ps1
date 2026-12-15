#requires -Version 7
param([string]$Adapter = 'C:\Program Files (x86)\Decal 3.0\Decal.Adapter.dll',
    [string]$ViewService)
$ErrorActionPreference = 'Stop'
$compiler = Join-Path $env:WINDIR 'Microsoft.NET\Framework\v4.0.30319\csc.exe'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\..\..\TestOutput\Decal'))
New-Item -ItemType Directory -Path $root -Force | Out-Null
$fixture = Join-Path $root 'ChatFixture.dll'
$driver = Join-Path $root 'Driver.exe'
$bridge = Join-Path $PSScriptRoot '..\..\..\Binaries\Win64\ACDecalHost.exe'
& $compiler /nologo /platform:x86 /target:library "/reference:$Adapter" "/out:$fixture" (Join-Path $PSScriptRoot 'ChatFixture.cs')
if ($LASTEXITCODE) { throw 'Compile the fixture with the installed Decal SDK.' }
& $compiler /nologo /platform:x86 "/out:$driver" (Join-Path $PSScriptRoot 'Driver.cs')
if ($LASTEXITCODE) { throw 'Test driver compilation failed.' }

function ConvertTo-DecalField([string]$Text) {
    [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($Text))
}
$hash = (Get-FileHash -LiteralPath $fixture).Hash
$lines = @(
    "CHAT`t4`t$(ConvertTo-DecalField 'before login')"
    "LOGIN`t43`t$(ConvertTo-DecalField 'Alice')`t$(ConvertTo-DecalField 'Test')"
    "CHAT`t3`t$(ConvertTo-DecalField 'Héllo 你好')"
    'LOGOFF'
    "CHAT`t3`t$(ConvertTo-DecalField 'between players')"
    "LOGIN`t44`t$(ConvertTo-DecalField 'Bob')`t$(ConvertTo-DecalField 'Other')"
)
$actual = $lines | & $driver $bridge $fixture
if ($LASTEXITCODE) { throw 'Host failed to run the SDK test plugin.' }
$expected = @('startup','broadcast','broadcast','repeat','repeat','color','color','init','CHATWANT','READY','43:Alice@Test','3:Héllo 你好','logoff','44:Bob@Other','logoff','shutdown') |
    ForEach-Object { if ($_ -in 'CHATWANT','READY') { $_ } else { "TEXT`t$(ConvertTo-DecalField $_)" } }
if (($actual -join '|') -cne ($expected -join '|')) { throw "Unexpected plugin events $actual" }
if ((Get-FileHash -LiteralPath $fixture).Hash -ne $hash) { throw 'The SDK plugin changed on disk.' }
$spaced = Join-Path $root 'Détection test fixture.dll'
Copy-Item -LiteralPath $fixture -Destination $spaced -Force
& $driver $bridge $spaced discovery
if ($LASTEXITCODE) { throw 'Detected path, manual picker, or saved DLL check failed.' }
$rejection = & $driver $bridge $driver inspect 2>&1
if (!$LASTEXITCODE -or "$rejection" -notmatch 'Decal.Adapter') { throw 'Non-plugin assembly was not rejected.' }
Write-Host 'Passed SDK binding, lifecycle, chat, character switch, unchanged DLL, non-plugin rejection, and direct launch and browse paths with saved identity checks.'

$characterFixture = Join-Path $root 'CharacterFixture.dll'
& $compiler /nologo /platform:x86 /target:library "/reference:$Adapter" "/out:$characterFixture" (Join-Path $PSScriptRoot 'CharacterFixture.cs')
if ($LASTEXITCODE) { throw 'Could not compile the character snapshot fixture against the retail SDK.' }
$legacyState = (@('STATE') + (@(0) * 36)) -join [char]9
$result = @(
    "BEGIN`t43`tQWxpY2U=`tVGVzdA=="
    "$legacyState`t7`t2147549184`t1"
    "BOOK`t2`t1328"
    "POPULATION`t1234"
    'ENTER'
    'LOGOFF'
    "BEGIN`t44`tQm9i`tVGVzdA=="
    $legacyState
    'ENTER'
    'LOGOFF'
) | & $driver $bridge $characterFixture
if ($LASTEXITCODE -or $result -notcontains "READY`tWORLD" -or
    $result -notcontains "TEXT`t$(ConvertTo-DecalField 'rank=7 flags=80010000 spells=2 population=1234')" -or
    $result -notcontains "TEXT`t$(ConvertTo-DecalField 'rank=0 flags=00000000 spells=0 population=0')") {
    throw "Character-only plugin received incorrect snapshots across logins: $result"
}
Write-Host 'Verified a character-only plugin receives rank, all option bits and the spellbook before LoginComplete, including a switch to a legacy snapshot.'

$inventoryFixture=Join-Path $root 'InventoryServicesFixture.dll'
$coreInterop=Join-Path $env:WINDIR 'Microsoft.NET/assembly/GAC_MSIL/Decal.Interop.Core/v4.0_2.9.8.3__481f17d392f1fb65/Decal.Interop.Core.dll'
& $compiler /nologo /platform:x86 /target:library /reference:System.Drawing.dll "/reference:$coreInterop" "/reference:$Adapter" "/out:$inventoryFixture" (Join-Path $PSScriptRoot 'InventoryServicesFixture.cs')
if($LASTEXITCODE){throw 'Could not compile the inventory/HUD fixture against the retail SDK.'}
$result=@(
    "BEGIN`t43`tQWxpY2U=`tVGVzdA=="
    "ATTRIBUTE`t1`t200`t250`t100`t12345"
    "CHARINFO`t1700000000`t84`t25200`t3`t7`tTWFsZQ==`tQWx1dmlhbg==`t12`t5000000000`t5"
    "OBJECT`t51`tU3dvcmQ=`t1`t43`t0`t0`t0`t0`t0`t0"
    "OBJECT`t52`tU2hpZWxk`t2`t43`t0`t0`t0`t0`t0`t0"
    'ENTER'
    "INPUT`t-1`t0`tabsolute-down`t120`t220`t1"
    "INPUT`t-1`t0`tabsolute-move`t140`t240`t1"
    "INPUT`t-1`t0`tabsolute-move`t160`t260`t1"
    "INPUT`t-1`t0`tabsolute-up`t160`t260`t1"
    "IDENT`t51`tI19`t100"
    "CHAT`t3`t$(ConvertTo-DecalField 'verify ID')"
    'LOGOFF'
    "BEGIN`t44`tQm9i`tVGVzdA=="
    'ENTER';'LOGOFF'
) | & $driver $bridge $inventoryFixture
if($LASTEXITCODE){throw "Inventory services/HUD test failed: $result"}
foreach($message in 'fair ID scheduling verified','absolute HUD drag verified','ID completion and cancellation verified','inventory services reset verified'){
    if($result -notcontains "TEXT`t$(ConvertTo-DecalField $message)"){throw "Missing inventory services check: $message"}
}
Write-Host 'Verified fair ID scheduling, completion, cancellation, login reset, and stable absolute HUD dragging with retail SDK calls.'

$magFixture=Join-Path $root 'MagServicesFixture.dll'
& $compiler /nologo /platform:x86 /target:library "/reference:$Adapter" "/out:$magFixture" (Join-Path $PSScriptRoot 'MagServicesFixture.cs')
if($LASTEXITCODE){throw 'Could not compile the MagTools services fixture against the retail SDK.'}
function Packet([string]$hex){[Convert]::ToBase64String([Convert]::FromHexString(($hex -replace '\s','')))}
$sdkItem="OBJECT`t51`tU3dvcmQ=`t1`t43`t0`t0`t0`t10`t0`t0`t218103826`t16`t218103843`t655368`t218103825`t4`t218103821`t512`t218103814`t4`t19`t25`t91`t10`t92`t3`tRADIUS`t2.5`tPLURAL`tU3dvcmRz"
$result=@(
    "BEGIN`t43`tQWxpY2U=`tVGVzdA=="
    $sdkItem;'ENTER'
    "IDENT`t51`tI160`t300`tI19`t40`tB3`t0`tP1`t42`tA1`t77"
    "CHAT`t3`t$(ConvertTo-DecalField 'first appraisal')"
    $sdkItem.Replace("92`t3`t","92`t0`t")
    "IDENT`t51`tI28`t100`tT0`t1700000000"
    "CHAT`t3`t$(ConvertTo-DecalField 'second appraisal')"
    "POSITION`t51`t2095644713`t0`t0`t12`t0`t0"
    "VENDOR`t55`t-1`t0`t100000`t1`t0.5`t1"
    "STOCK`t200`tTGVhZCBTY2FyYWI=`t9`t0`t0`t0`t0`t0`t0`t0`t218103808`t700`t218103834`t4096`t19`t25`tDESC`t8`t0`t0`t-1"
    'ENDVENDOR'
    "OBJECT`t200`tTGVhZCBTY2FyYWI=`t9`t55`t0`t0`t0`t0`t0`t0`t19`t25"
    "IDENT`t200`tI19`t42"
    'WIREON'
    # A real update and the subsequent world snapshot must report depletion exactly once.
    "WIRE`t1`t1`t$(Packet 'CE020000 01 33000000 6B000000 00000000')"
    ($sdkItem.Replace("92`t3`t","92`t0`t").Replace("10`t0`t0`t218103826","12`t0`t0`t218103826")+"`t218103811`t2095644713`t107`t0")
    "IDENT`t51`tI28`t100"
    "CHAT`t3`t$(ConvertTo-DecalField 'mana cleared')"
    "WIRE`t1`t1`t$(Packet 'B0F70000 2B000000 01000000 FD010000 2B000000 2C000000 00000000 00000000')"
    "WIRE`t1`t1`t$(Packet 'B0F70000 2B000000 02000000 02020000 2C000000')"
    "WIRE`t1`t1`t$(Packet 'B0F70000 2B000000 02000000 00020000 33000000 02000000 00000000')"
    "WIRE`t1`t1`t$(Packet 'B0F70000 2B000000 02000000 03020000 2C000000')"
    "WIRE`t1`t1`t$(Packet 'B0F70000 2B000000 02000000 05020000 2B000000')"
    "WIRE`t1`t1`t$(Packet 'B0F70000 2B000000 02000000 07020000 34000000 11000000')"
    "WIRE`t1`t1`t$(Packet 'B0F70000 2B000000 03000000 FF010000 01000000')"
    'LOGOFF';"BEGIN`t44`tQm9i`tVGVzdA==";'ENTER';'LOGOFF'
) | & $driver $bridge $magFixture
if($LASTEXITCODE -or $result -notcontains 'WIREWANT' -or $result -notcontains "TEXT`t$(ConvertTo-DecalField 'MagTools SDK events and actions verified')"){throw "MagTools SDK test failed: $result"}
foreach($action in 'TRADEADD,51','TRADEACCEPT,0','TRADEDECLINE,0','TRADERESET,0','TRADEEND,0','FELLOWOPEN,1','FELLOWRECRUIT,44'){
    $op,$id=$action.Split(',');if($result -notcontains "ACTION`t43`t$op`t$id`t0"){throw "Missing MagTools action $action"}
}
Write-Host 'Verified retail vendor, movement and trade events, action requests and vendor reset for MagTools.'

if($ViewService) {
    $registered=Join-Path $root 'RegisteredFixture.dll'
    & $compiler /nologo /platform:x86 /target:library "/reference:$Adapter" "/reference:$ViewService" "/out:$registered" (Join-Path $PSScriptRoot 'RegisteredFixture.cs')
    if($LASTEXITCODE){throw 'Could not compile the registered plugin fixture with the retail SDKs.'}
    $name=ConvertTo-DecalField 'Registered fixture'
    $type=ConvertTo-DecalField 'RegisteredEntry'
    $assembly=ConvertTo-DecalField 'RegisteredFixture.dll'
    function Bytes([string]$hex){[Convert]::ToBase64String([Convert]::FromHexString(($hex -replace '\s','')))}
    $result=@("REG`t{11111111-1111-1111-1111-111111111111}`t$name`t$type`t$assembly`t0`t",
        "KEYMAP`tMovementForward`t73`tMovementStrafeLeft`t74","REGIONS`t1280`t720`t12`t30`t950`t600",
        "ENDREG","OPEN`t1","OPEN`t-1","REGIONS`t1440`t900`t20`t32`t1100`t640",
        "BEGIN`t43`tQWxpY2U=`tVGVzdA==","$legacyState`t7`t2147549184`t1","SKILL`t33`t2`t350`t300`tTWFnaWM=`t12`t12345`t5",
        "PROPERTIES`t$(Bytes 'FF000000 00000000 01000000 13000000 4D000000 01000000 04000000 FEFFFFFFFFFFFFFF 01000000 05000000 01000000 01000000 06000000 000000000000F83F 01000000 07000000 02004869 01000000 08000000 02000006 01000000 09000000 63000000 01000000 0A000000 0100647D 0000803F 00000040 00004040 0000803F 00000000 00000000 00000000')",
        "LOGINVECTORS`t$(Bytes '01000000 01000000 41000000 03000000 0A000000 20000000 02000000 0B000000 21000000 64000000')",
        "LOGINOPTIONS`t$(Bytes '69040000 00000180 01000000 02000000 63000000 00000000 01000000 BC020000 00000000 00000000 00000000 00000000 00000000 00000000 00000000 01000001 07000000 2A000000 33000000 01000080')",
        "OBJECT`t99`tQXJtb3I=`t2`t43`t0`t0`t0`t0`t0`t0`tDESC`t0`t0`t0`tMODEL`t$(Bytes '11010101 0200 03000204 0102000500 070900 0000')","ENTER",
        "IDENT`t99`tQ4`t18446744073709551614`tR8`t100663552`tH0`t1:2:3:4:5:6:7:8","DEATH`tRHJ1ZGdl",
        "GROUP`t43`t1","FELLOW`t44`t30`t100`t90`t80`t12`t13`t14`t1`tQm9i`t1","WIREON",
        "WIRE`t0`t0`t$(Bytes 'B1F70000 7B000000 A6')","WIRE`t0`t1`t$(Bytes '000000 00000000')",
        "WIRE`t1`t1`t$(Bytes 'B0F70000 2B000000 01000000 C0020000 2C000000 00000000 00000000 1E000000 64000000 5A000000 50000000 0B000000 0D000000 0E000000 01000000 0300426F62000000 01000000')",
        "WIRE`t1`t1`t$(Bytes 'B0F70000 2B000000 02000000 A4000000 2C000000')",
        "WIRE`t1`t1`t$(Bytes '78563412 FEED')","LOGOFF") |
        & $driver $bridge $registered registered RegisteredEntry
    if($LASTEXITCODE -or $result -notcontains "TEXT`t$(ConvertTo-DecalField 'toolbar click')"){
        throw 'Registered class selection, registry enumeration or toolbar dispatch failed.'
    }
    Write-Host 'Verified the registered class, registry-free lookup, view reopen and HUD click against the retail SDKs.'
    foreach($message in 'skill and chat snapshot','login attributes vitals and options','complete armor appraisal','character death','initial keymap and client rectangles',
        'resized viewport','typed login qualities','all eight login quality tables','create appearance and palette slice','panel 1 seq 0','panel 0 seq 123',
        'fellow Create 43','fellow Recruit 44','fellow health 12','fellow health 11','fellow Dismiss 44','unknown raw extension','processed buffer matches wire'){
        if(@($result -ceq "TEXT`t$(ConvertTo-DecalField $message)").Count -ne 1){throw "Expected exactly one SDK callback for $message"}
    }
    Write-Host 'Verified login skills, chat focus, armor appraisal fields, and death callbacks in a non-vTank plugin.'
    Write-Host 'Verified raw messages in both directions, fellowship bootstrap and changes, model and login data, key mappings, and viewport resize.'
    $xpState=$legacyState.Split([char]9)
    $xpState[30]='5100000000'
    $before=$xpState -join [char]9
    $xpState[30]='5100000123'
    $after=$xpState -join [char]9
    $details="CHARINFO`t0`t0`t0`t0`t0`t`t`t0`t100`t0"
    $result=@('ENDREG',"REGIONS`t1440`t900`t20`t32`t1100`t640","BEGIN`t43`tQWxpY2U=`tVGVzdA==",
        $before,$details,"CHARCLASS`t$(ConvertTo-DecalField 'Warrior')","BOOK`t27","SHORTCUTS`t-123`t0",
        "SKILL`t33`t2`t350`t300`tTWFnaWM=`t20`t54321`t10","ATTRIBUTE`t1`t200`t220`t100`t1000`t10","VITALDETAIL`t2`t400`t325`t420`t75`t123",
        "OBJECT`t51`tQQ==`t1`t43`t0`t0`t0`t0`t0`t0","OBJECT`t52`tQg==`t2`t43`t0`t0`t0`t0`t0`t0",
        "OBJECT`t53`tQw==`t1`t77`t0`t0`t0`t0`t0`t0",'ENTER',
        $after,$after,$details.Replace("`t100`t0","`t90`t0"),"SHORTCUTS`t0`t42","SHORTCUTS`t0`t42",
        "ATTRIBUTE`t1`t200`t225`t100`t1000`t10",'WIREON',"WIRE`t1`t1`t$(Bytes 'B0F70000 2B000000 01000000 C7010000 00000000')",
        "WIRE`t1`t1`t$(Bytes '78563412 FEED')",'LOGOFF') | & $driver $bridge $registered registered RegisteredFilter
    $received=@($result | Where-Object { $_.StartsWith("TEXT`t") } | ForEach-Object {
        [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($_.Substring(5)))
    })
    $expected='filter viewport','filter login snapshot','filter inventory selection','Total XP 123','Unassigned XP -10','Delete shortcut 0 -123 now 0',
        'Add shortcut 1 42 now 42','changed Attribute 1','action complete','registered filter received packet'
    if($LASTEXITCODE -or ($received -join '|') -cne ($expected -join '|')){throw "Incorrect registered FilterBase lifecycle or events: $received"}
    Write-Host 'Verified an original-SDK network filter receives login data, viewport, XP, shortcuts, attribute changes, use completion and raw traffic.'
}

$parity=New-Item -ItemType Directory -Force -Path (Join-Path $root 'MessageParity')
Copy-Item -LiteralPath $Adapter,$bridge -Destination $parity.FullName -Force
$probe=Join-Path $parity.FullName 'MessageParity.exe'
& $compiler /nologo /platform:x86 /r:System.Xml.Linq.dll "/r:Retail=$Adapter" "/r:Unreal=$bridge" "/out:$probe" (Join-Path $PSScriptRoot MessageParity.cs)
if($LASTEXITCODE){throw 'Could not compile the retail message comparison.'}
& $probe (Join-Path (Split-Path -Parent $Adapter) messages.xml)
if($LASTEXITCODE){throw 'Message parsing differs from the installed Decal SDK.'}
