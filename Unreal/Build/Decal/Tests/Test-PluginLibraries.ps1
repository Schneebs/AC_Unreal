#requires -Version 7
param([string]$Adapter='C:\Program Files (x86)\Decal 3.0\Decal.Adapter.dll')
$ErrorActionPreference='Stop'
$compiler="$env:WINDIR/Microsoft.NET/Framework/v4.0.30319/csc.exe"
$bridge=(Resolve-Path "$PSScriptRoot/../../../Binaries/Win64/ACDecalHost.exe").Path
$work=(New-Item -ItemType Directory -Path "$PSScriptRoot/../../../../TestOutput/Decal/Libraries-$([guid]::NewGuid().ToString('N'))").FullName
$registered=(New-Item -ItemType Directory -Path "$work/Registered").FullName
$driver=Join-Path $work 'Driver.exe'
& $compiler /nologo /platform:x86 "/out:$driver" (Join-Path $PSScriptRoot 'Driver.cs')
if($LASTEXITCODE){throw 'Driver compilation failed'}
function Build-Library([string]$Name,[string]$Code,[string[]]$References=@()) {
    Set-Content -LiteralPath "$work/$Name.cs" -Value $Code
    $refs=@($References|ForEach-Object {"/reference:$([IO.Path]::GetFullPath($_))"})
    & $compiler /nologo /platform:x86 /target:library "/out:$work\$Name.dll" @refs (Join-Path $work "$Name.cs")
    if($LASTEXITCODE){throw "Failed to build $Name"}
}
function Encode-Field([string]$Value) {[Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($Value))}

# An unrelated consumer calls a second plugin by its managed identity. The
# registered file was renamed, and its own library is beside that file.
Build-Library 'ValueLibrary' 'public class ValueLibrary { public static string Read(){return "one";} }'
Build-Library 'OtherPlugin' @'
using Decal.Adapter;
public class OtherPlugin : PluginBase {
    public static string Value(){return ValueLibrary.Read();}
    protected override void Startup(){throw new System.Exception("Duplicate startup");}
    protected override void Shutdown(){}
}
'@ @($Adapter,"$work/ValueLibrary.dll")
Build-Library 'Unrelated' @'
using Decal.Adapter;
public class Unrelated : PluginBase {
    protected override void Startup(){Host.Actions.AddChatText("peer "+OtherPlugin.Value(),3);}
    protected override void Shutdown(){}
}
'@ @($Adapter,"$work/OtherPlugin.dll")
Move-Item -LiteralPath "$work/OtherPlugin.dll" -Destination "$registered/Alternate.dll"
Move-Item -LiteralPath "$work/ValueLibrary.dll" -Destination "$registered/ValueLibrary.dll"
$record=@('REG',[guid]::NewGuid().ToString('B'),(Encode-Field 'Other plugin'),(Encode-Field 'OtherPlugin'),(Encode-Field 'Alternate.dll'),'1',(Encode-Field $registered)) -join [char]9
$catalog=@($record,'ENDREG')
$dll="$work/Unrelated.dll"
$missing='ENDREG'| & $driver $bridge $dll fingerprint - 2>&1
if(!$LASTEXITCODE -or "$missing" -notmatch 'OtherPlugin'){throw 'An undeclared search location was used'}
$initial=$catalog| & $driver $bridge $dll fingerprint - |Select-Object -Last 1
if($LASTEXITCODE -or !$initial -or $initial -notmatch '^[0-9A-F]{64}$'){throw 'Missing dependency fingerprint'}
$lines=$catalog| & $driver $bridge $dll registered Unrelated
if($LASTEXITCODE -or $lines -notcontains "TEXT`t$(Encode-Field 'peer one')"){throw "Cross-plugin call failed: $lines"}
Build-Library 'ValueLibrary' 'public class ValueLibrary { public static string Read(){return "two";} }'
Copy-Item -LiteralPath "$work/ValueLibrary.dll" -Destination "$registered/ValueLibrary.dll" -Force
$changed=$catalog| & $driver $bridge $dll fingerprint $initial 2>&1
if(!$LASTEXITCODE -or "$changed" -notmatch 'files have changed'){throw 'Transitive dependency replacement was not detected'}
$lines=$catalog| & $driver $bridge $dll registered Unrelated
if($LASTEXITCODE -or $lines -notcontains "TEXT`t$(Encode-Field 'peer two')"){throw 'Changed library was not used on fresh start'}
Write-Host 'Passed registered peer lookup, nested library calls, missing dependency and changed fingerprint checks.'
