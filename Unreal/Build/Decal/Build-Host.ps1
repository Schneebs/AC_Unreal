param([string]$OutputDirectory = (Join-Path $PSScriptRoot '..\..\Binaries\Win64'))
$ErrorActionPreference = 'Stop'
$output = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $output -Force | Out-Null
$project = Join-Path $PSScriptRoot 'ACDecalHost.csproj'
& dotnet restore $project --locked-mode --source 'https://api.nuget.org/v3/index.json'
if ($LASTEXITCODE) { throw 'Could not restore Decal host dependencies.' }
& dotnet build $project -c Release --no-restore --nologo
if ($LASTEXITCODE) { throw 'Could not build the Windows Decal compatibility host.' }
foreach ($file in 'ACDecalHost.exe','ACDecalHost.exe.config','Mono.Cecil.dll','VirindiViewService.dll','VirindiHotkeySystem.dll') {
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot "bin\Release\net48\$file") -Destination $output -Force
}
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'Mono.Cecil.LICENSE.txt') -Destination $output -Force
