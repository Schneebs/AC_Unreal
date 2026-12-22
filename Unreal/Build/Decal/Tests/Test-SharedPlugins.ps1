#requires -Version 7
param(
    [string]$Tank='C:/Games/VirindiPlugins/VirindiTank/utank2-i.dll',
    [string]$Huds='C:/Games/VirindiPlugins/VirindiHUDs/VirindiHUDs.dll',
    [string]$ItemTool='C:/Games/VirindiPlugins/VirindiItemTool/VirindiItemTool.dll',
    [string]$PortalDat='',
    [string]$MagTools='',
    [string]$TargetHUD='',
    [string]$Oracle=''
)
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../../../TestOutput/Decal'))
$work=Join-Path $root ('Shared-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $work | Out-Null
$bridge=(Resolve-Path (Join-Path $PSScriptRoot '../../../Binaries/Win64/ACDecalHost.exe')).Path
$compiler="$env:WINDIR/Microsoft.NET/Framework/v4.0.30319/csc.exe"
& $compiler /nologo /platform:x86 "/out:$work/Driver.exe" (Join-Path $PSScriptRoot Driver.cs)
if($LASTEXITCODE){throw 'Driver build failed'}
& $compiler /nologo /platform:x86 /r:System.Web.Extensions.dll "/out:$work/SharedDriver.exe" (Join-Path $PSScriptRoot SharedDriver.cs)
if($LASTEXITCODE){throw 'Shared driver build failed'}
Copy-Item -LiteralPath ($bridge+'.config') -Destination "$work/Driver.exe.config"
$hashes=@{};foreach($file in @($Tank,$Huds,$ItemTool,$MagTools,$TargetHUD,$Oracle)|Where-Object {$_}){$hashes[$file]=(Get-FileHash -LiteralPath $file).Hash}
& "$work/SharedDriver.exe" "$work/Driver.exe" $bridge $Tank $Huds "$root/tables.txt" $ItemTool $PortalDat $MagTools $TargetHUD $Oracle *> "$work/result.log"
$exit=$LASTEXITCODE
Get-Content "$work/result.log" -Tail 25
foreach($file in $hashes.Keys){if((Get-FileHash -LiteralPath $file).Hash -ne $hashes[$file]){throw "Original DLL changed: $file"}}
if($exit){throw "Shared plugin test failed. See $work"}
Write-Host "Shared plugin integration passed: $work"
