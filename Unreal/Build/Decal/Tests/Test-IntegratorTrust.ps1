# Run in 32-bit Windows PowerShell with the installed retail SDK.
param(
    [string]$Tank='C:/Games/VirindiPlugins/VirindiTank/utank2-i.dll',
    [string]$Integrator='C:/Games/VirindiPlugins/VirindiIntegrator2/Integrator2Client.dll',
    [string]$Sdk='C:/Program Files (x86)/Decal 3.0'
)
$ErrorActionPreference='Stop'
if([IntPtr]::Size -ne 4){throw 'Use the 32-bit .NET Framework PowerShell for the installed retail DLLs.'}
Add-Type -Path (Resolve-Path (Join-Path $PSScriptRoot '../../../Binaries/Win64/Mono.Cecil.dll'))
$installed=@{}
$plugins=Split-Path -Parent (Split-Path -Parent $Integrator)
foreach($path in (Join-Path $Sdk 'Decal.Adapter.dll'),(Join-Path $Sdk 'Decal.FileService.dll'),
    (Join-Path $plugins 'VirindiViewService/VirindiViewService.dll'),(Join-Path $plugins 'VirindiHotkeySystem/VirindiHotkeySystem.dll')){
    $assembly=[Reflection.Assembly]::LoadFrom($path)
    $installed[$assembly.GetName().Name]=$assembly
}
$resolver=[ResolveEventHandler]{param($sender,$eventArgs);return $installed[($eventArgs.Name -split ',')[0]]}
[AppDomain]::CurrentDomain.add_AssemblyResolve($resolver)
try{
    # Find the original trust anchor used to check signkeys.txt. Both checks
    # below run vTank's own verifier against the files from this installation.
    $module=[Mono.Cecil.ModuleDefinition]::ReadModule($Tank)
    try{
        $loader=$module.GetType('uTank2.PluginCore').Methods | Where-Object {
            $_.HasBody -and $_.Body.Instructions.Operand -contains 'signkeys.txt.signature.txt'
        }
        $anchor=[string]($loader.Body.Instructions | Where-Object {
            $_.OpCode.Code -eq 'Ldstr' -and $_.Operand -like '*~AQAB'
        } | Select-Object -ExpandProperty Operand -First 1)
    }finally{$module.Dispose()}
    $type=[Reflection.Assembly]::LoadFrom($Tank).GetType('uTank2.PluginCore',$true)
    $verifiers=$type.GetMethods([Reflection.BindingFlags]'NonPublic,Instance') | Where-Object {
        $_.Name -eq 'a' -and $_.GetParameters().Count -eq 3 -and $_.ReturnType -eq [bool]
    }
    $fileCheck=$verifiers | Where-Object {$_.GetParameters()[0].ParameterType -eq [IO.FileStream]}
    $pluginCheck=$verifiers | Where-Object {$_.GetParameters()[0].ParameterType -eq [Reflection.Assembly]}
    $instance=[Runtime.Serialization.FormatterServices]::GetUninitializedObject($type)
    $table=Join-Path (Split-Path -Parent $Tank) 'signkeys.txt'
    $stream=[IO.File]::OpenRead($table)
    try{
        $signature=[IO.File]::ReadAllText($table+'.signature.txt').Trim()
        if(!$fileCheck.Invoke($instance,@($stream,$signature,$anchor))){throw 'vTank rejected its installed key table.'}
    }finally{$stream.Dispose()}
    $keys=[IO.File]::ReadAllLines($table)
    $plugin=[Reflection.Assembly]::LoadFrom($Integrator)
    $signature=[IO.File]::ReadAllText([IO.Path]::ChangeExtension($Integrator,'signature.txt')).Trim()
    for($i=0;$i -lt $keys.Length-1;$i+=2){
        if($pluginCheck.Invoke($instance,@($plugin,$signature,$keys[$i]))){
            if($pluginCheck.Invoke($instance,@($plugin,'invalid',$keys[$i]))){throw 'Invalid signature was accepted.'}
            Write-Output ("Original vTank accepted the installed Integrator2 signature. Granted permission mask "+$keys[$i+1]+".")
            return
        }
    }
    throw 'No authorized key matched the installed Integrator2 DLL and signature.'
}finally{[AppDomain]::CurrentDomain.remove_AssemblyResolve($resolver)}
