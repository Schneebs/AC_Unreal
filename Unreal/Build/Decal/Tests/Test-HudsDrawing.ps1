#requires -Version 7
$ErrorActionPreference='Stop'
$work=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../../../TestOutput/Decal/HudsDrawing'))
New-Item -ItemType Directory -Path $work -Force | Out-Null
$bin=(Resolve-Path (Join-Path $PSScriptRoot '../../../Binaries/Win64')).Path
Copy-Item -LiteralPath (Join-Path $bin 'VirindiViewService.dll') -Destination $work -Force
& "$env:WINDIR/Microsoft.NET/Framework/v4.0.30319/csc.exe" /nologo /platform:x86 "/reference:$work/VirindiViewService.dll" "/out:$work/HudsDrawingChecks.exe" (Join-Path $PSScriptRoot 'HudsDrawingChecks.cs')
if($LASTEXITCODE){throw 'HUD drawing checks failed to compile'}
& "$work/HudsDrawingChecks.exe"
if($LASTEXITCODE){throw 'HUD drawing checks failed'}
