#requires -Version 7
param(
    [string]$Adapter='C:/Program Files (x86)/Decal 3.0/Decal.Adapter.dll',
    [string]$Updater='C:/Games/VirindiPlugins/VirindiAutomaticUpdatesFilter/VirindiAutomaticUpdatesFilter.dll'
)
$ErrorActionPreference='Stop'
$work=New-Item -ItemType Directory -Path (Join-Path $PSScriptRoot ("../../../../TestOutput/Decal/LocalServices-"+[guid]::NewGuid().ToString('N')))
$bin=(Resolve-Path (Join-Path $PSScriptRoot '../../../Binaries/Win64')).Path
foreach($file in 'ACDecalHost.exe','Mono.Cecil.dll','VirindiHotkeySystem.dll','VirindiViewService.dll'){
    Copy-Item -LiteralPath (Join-Path $bin $file) -Destination $work
}
Copy-Item -LiteralPath $Adapter -Destination $work
$sdk=(Resolve-Path -LiteralPath $Adapter).Path
$updaterFile=(Resolve-Path -LiteralPath $Updater).Path
$before=(Get-FileHash -LiteralPath $updaterFile).Hash
$compiler=Join-Path $env:WINDIR 'Microsoft.NET/Framework/v4.0.30319/csc.exe'
foreach($test in 'LocalHotkeyChecks','OriginalUpdaterChecks'){
    $exe=Join-Path $work ($test+'.exe')
    $references=@("/r:$work/ACDecalHost.exe","/r:$work/Mono.Cecil.dll","/r:$work/VirindiHotkeySystem.dll","/r:Retail=$sdk")
    & $compiler /nologo /platform:x86 @references "/out:$exe" (Join-Path $PSScriptRoot ($test+'.cs'))
    if($LASTEXITCODE){throw "Compilation failed for $test"}
    $run=Start-Process -FilePath $exe -ArgumentList ('"'+$updaterFile+'"') -WindowStyle Hidden -PassThru -WorkingDirectory $work.FullName -RedirectStandardOutput (Join-Path $work "$test.out") -RedirectStandardError (Join-Path $work "$test.err")
    if(!$run.WaitForExit(15000)){$run.Kill();throw "$test exceeded 15 seconds. See $work"}
    Get-Content (Join-Path $work "$test.out")
    if($run.ExitCode){throw (Get-Content (Join-Path $work "$test.err") -Raw)}
}
if((Get-FileHash -LiteralPath $updaterFile).Hash -ne $before){throw "Original filter changed during replay"}
Write-Host "Local service checks passed ($work)."
