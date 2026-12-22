#requires -Version 7
param(
    [string]$Adapter='C:/Program Files (x86)/Decal 3.0/Decal.Adapter.dll',
    [string]$Bridge=(Join-Path $PSScriptRoot '../../../Binaries/Win64/ACDecalHost.exe'),
    [string[]]$PluginDll=@()
)
$ErrorActionPreference='Stop'
Add-Type -Path (Join-Path (Split-Path $Bridge) 'Mono.Cecil.dll')
$retail=[Mono.Cecil.ModuleDefinition]::ReadModule((Resolve-Path -LiteralPath $Adapter).Path)
$bridgeModule=[Mono.Cecil.ModuleDefinition]::ReadModule((Resolve-Path -LiteralPath $Bridge).Path)
try {
    # Read metadata only. Plugins can also subscribe through reflection at runtime.
    $references=@{}
    $attributes=@{}
    $core=$retail.GetType('Decal.Adapter.CoreManager')
    function Find-DeclaredHook($source,[string]$name,$pluginModule){
        while($null -ne $source){
            foreach($event in $source.Events){
                if($event.Name -ceq $name){return $source.FullName+'::'+$name}
            }
            if(!$source.BaseType){break}
            $base=$source.BaseType.GetElementType().FullName
            $source=$pluginModule.GetType($base)
            if(!$source){$source=$retail.GetType($base)}
        }
    }
    foreach($file in $PluginDll){
        $module=[Mono.Cecil.ModuleDefinition]::ReadModule((Resolve-Path -LiteralPath $file).Path)
        try {
            foreach($member in $module.GetMemberReferences()){
                if($member.Name -notlike 'add_*'){continue}
                $key=$member.DeclaringType.GetElementType().FullName+'::'+$member.Name.Substring(4)
                if(!$references.ContainsKey($key)){$references[$key]=[Collections.Generic.HashSet[string]]::new()}
                [void]$references[$key].Add($module.Assembly.Name.Name)
            }
            foreach($type in $module.GetTypes()){
                foreach($method in $type.Methods){
                    foreach($attr in $method.CustomAttributes){
                        if($attr.AttributeType.FullName -cne 'Decal.Adapter.BaseEventAttribute'){continue}
                        $name=$attr.ConstructorArguments[0].Value
                        $filter=if($attr.ConstructorArguments.Count -gt 1){$attr.ConstructorArguments[1].Value}
                        if($filter){
                            $property=$core.Properties | Where-Object Name -CEQ $filter | Select-Object -First 1
                            if(!$property){continue}
                            $key=Find-DeclaredHook ($retail.GetType($property.PropertyType.FullName)) $name $module
                        }else{
                            $key=Find-DeclaredHook $type $name $module
                            if(!$key){$key=Find-DeclaredHook $core $name $module}
                        }
                        if(!$key){continue}
                        if(!$attributes.ContainsKey($key)){$attributes[$key]=[Collections.Generic.HashSet[string]]::new()}
                        [void]$attributes[$key].Add($module.Assembly.Name.Name)
                    }
                }
            }
        } finally {$module.Dispose()}
    }
    foreach($type in $retail.GetTypes()){
        if(!$type.IsPublic -and !$type.IsNestedPublic){continue}
        foreach($event in $type.Events){
            if(!$event.AddMethod.IsPublic -and !$event.AddMethod.IsFamily){continue}
            $key=$type.FullName+'::'+$event.Name
            $candidate=$bridgeModule.GetType($type.FullName)
            $found=$false
            while($null -ne $candidate){
                foreach($match in $candidate.Events){
                    if($match.Name -ceq $event.Name -and $match.EventType.FullName -ceq $event.EventType.FullName -and
                       ($match.AddMethod.IsPublic -or ($event.AddMethod.IsFamily -and $match.AddMethod.IsFamily)) -and
                       ($match.RemoveMethod.IsPublic -or ($event.RemoveMethod.IsFamily -and $match.RemoveMethod.IsFamily))){
                        $found=$true
                        break
                    }
                }
                if($found -or !$candidate.BaseType){break}
                $candidate=$bridgeModule.GetType($candidate.BaseType.GetElementType().FullName)
            }
            [pscustomobject]@{Hook=$key; SignatureAvailable=$found; DirectSubscribers=($references[$key] | Sort-Object) -join ', '; BaseEventAttributes=($attributes[$key] | Sort-Object) -join ', '}
        }
    }
} finally {$bridgeModule.Dispose();$retail.Dispose()}
