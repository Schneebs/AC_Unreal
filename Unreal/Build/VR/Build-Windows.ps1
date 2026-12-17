#requires -Version 7.0
param([string]$EngineRoot = 'C:\Program Files\Epic Games\UE_5.9')
$ErrorActionPreference = 'Stop'
& (Join-Path $PSScriptRoot 'Test-ReleaseVersion.ps1')
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$project = Join-Path $projectRoot 'ACUnreal.uproject'
$archive = Join-Path $projectRoot 'Saved\VRWindowsArchive'
$log = Join-Path $projectRoot ('Saved\VRWindowsBuild-' + (Get-Date -Format 'yyyyMMdd-HHmmss') + '.log')
& (Join-Path $EngineRoot 'Engine\Build\BatchFiles\RunUAT.bat') BuildCookRun `
    "-project=$project" -noP4 -platform=Win64 -clientconfig=Development `
    -build -cook -stage -pak -package -archive "-archivedirectory=$archive" -WaitForUATMutex '-ubtargs=-WaitMutex' -unattended -utf8output *> $log
$code = $LASTEXITCODE
Get-Content -LiteralPath $log -Tail 25
if ($code -ne 0) { throw "Windows packaging failed (exit $code). See $log" }
$pak = Join-Path $archive 'Windows/ACUnreal/Content/Paks/ACUnreal-Windows.pak'
$listing = & (Join-Path $EngineRoot 'Engine/Binaries/Win64/UnrealPak.exe') $pak -List
if ($LASTEXITCODE -ne 0 -or !($listing -match '"(?:Engine/Content/Certificates/ThirdParty|ACUnreal/Content/Certificates)/cacert\.pem"')) {
    throw "Cannot verify the HTTPS CA bundle in $pak"
}
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'Launch-VR.ps1'), (Join-Path $PSScriptRoot 'Launch-VR.bat'), (Join-Path $PSScriptRoot 'AC-Unreal.bat'), (Join-Path $PSScriptRoot 'AC-VR.bat'), (Join-Path $PSScriptRoot 'Update-Client.ps1') -Destination (Join-Path $archive 'Windows') -Force
& (Join-Path $PSScriptRoot 'Build-UpdateHelper.ps1') -OutputDirectory (Join-Path $archive 'Windows')
& (Join-Path $PSScriptRoot '../Decal/Build-Host.ps1') -OutputDirectory (Join-Path $archive 'Windows/ACUnreal/Binaries/Win64')
Write-Host "AC:Unreal / AC:VR Windows build ready in $archive\Windows. Build log: $log"
