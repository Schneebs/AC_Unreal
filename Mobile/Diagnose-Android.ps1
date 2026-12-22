#requires -Version 5.1
[CmdletBinding(DefaultParameterSetName='Report')]
param(
    [Parameter(Mandatory, ParameterSetName='Report')][Parameter(ParameterSetName='Install')][string]$Serial,
    [string]$AdbPath,
    [string]$OutputDirectory = (Join-Path $PSScriptRoot 'Logs/Install'),
    [Parameter(ParameterSetName='Report')][switch]$TryOpenGL,
    [Parameter(Mandatory, ParameterSetName='Install')][switch]$ForInstall
)
# The standalone player tool embeds the same PowerShell collector.
$source = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'Collect-Android-Logs.cmd'))
$body = ($source -split '(?m)^# POWERSHELL\r?$',2)[1]
$repoAdb = Join-Path $PSScriptRoot '../Quest/AndroidSDK/platform-tools/adb.exe'
if (!$AdbPath -and (Test-Path -LiteralPath $repoAdb -PathType Leaf)) { $AdbPath = $repoAdb }
& ([scriptblock]::Create($body)) -Serial $Serial -AdbPath $AdbPath -OutputDirectory $OutputDirectory -TryOpenGL:$TryOpenGL -ForInstall:$ForInstall
