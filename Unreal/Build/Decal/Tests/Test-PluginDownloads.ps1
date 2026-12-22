#requires -Version 7
param([string]$MapArchive, [switch]$LiveDownload)
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../../../TestOutput/Decal'))
$work=Join-Path $root ('Downloads-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $work | Out-Null
$compiler=Join-Path $env:WINDIR 'Microsoft.NET/Framework/v4.0.30319/csc.exe'
$probe=Join-Path $work 'PluginDownloadProbe.exe'
$bridge=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../../Binaries/Win64/ACDecalHost.exe'))
& $compiler /nologo /platform:x86 "/out:$probe" (Join-Path $PSScriptRoot 'PluginDownloadProbe.cs')
if($LASTEXITCODE){throw 'Download test compilation failed.'}
Copy-Item -LiteralPath ($bridge+'.config') -Destination ($probe+'.config')
$source=if($LiveDownload){'--live'}else{(Resolve-Path -LiteralPath $MapArchive).Path}
& $probe $bridge $source (Join-Path $work 'GoArrow')
if($LASTEXITCODE){throw "Download checks failed. See $work"}
Write-Host "Download checks passed in $work"
