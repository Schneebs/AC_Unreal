#requires -Version 5.1
param(
    [string]$Serial,
    [string]$DatDirectory,
    [string]$Apk,
    [string]$AdbPath,
    [string]$AaptPath
)
$ErrorActionPreference = 'Stop'
$package = 'com.acecommunity.acunreal.mobile'
$manifestPath = Join-Path $PSScriptRoot 'android-manifest.json'
if (Test-Path -LiteralPath $manifestPath -PathType Leaf) {
    $manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    if ($manifest.package -cne $package -or [int]$manifest.versionCode -lt 1) { throw 'Invalid Android setup manifest.' }
    $Apk = Join-Path $PSScriptRoot ("AC-Unreal-Android-v{0}.apk" -f [int]$manifest.versionCode)
    if (!(Test-Path -LiteralPath $Apk -PathType Leaf) -or (Get-Item -LiteralPath $Apk).Length -ne $manifest.bytes -or
        (Get-FileHash -LiteralPath $Apk -Algorithm SHA256).Hash -ne $manifest.sha256) { throw 'APK missing or checksum mismatch. Extract the complete Android USB setup ZIP again.' }
    $transfer = Join-Path $PSScriptRoot 'Quest-DataTransfer.ps1'
} else {
    $findAapt = Join-Path $PSScriptRoot '../Quest/Get-AndroidAapt.ps1'
    if (!$AaptPath -and (Test-Path -LiteralPath $findAapt -PathType Leaf)) {
        $AaptPath = & $findAapt (Join-Path $PSScriptRoot '../Quest/AndroidSDK')
    }
    if (!$AaptPath -or !(Test-Path -LiteralPath $AaptPath -PathType Leaf)) { throw 'Android setup files are missing. Extract the complete Windows USB setup ZIP, then run Install-Android.cmd.' }
    if (!$Apk) { $Apk = Join-Path $PSScriptRoot 'Packaged/Android_Multi/ACUnreal-arm64.apk' }
    $metadata = & $AaptPath dump badging ([IO.Path]::GetFullPath($Apk)) | Out-String
    if ($LASTEXITCODE -ne 0 -or $metadata -notmatch "package: name='com\.acecommunity\.acunreal\.mobile'") {
        throw 'Choose the AC:Unreal Mobile APK.'
    }
    $transfer = Join-Path $PSScriptRoot '../Quest/Sharing/Quest-DataTransfer.ps1'
}
. $transfer
function Invoke-Adb {
    param([string[]]$Arguments)
    $ErrorActionPreference = 'Continue'
    $result = @(& $AdbPath @Arguments 2>&1 | ForEach-Object { [string]$_ })
    if ($LASTEXITCODE -ne 0) { throw "ADB failed: $result" }
    $result
}
function Wait-QuestConnection {
    param([string]$RequestedSerial)
    $deadline = [DateTime]::UtcNow.AddSeconds(90)
    do {
        $devices = @(Invoke-Adb -Arguments @('devices'))
        if ($devices -match ('^' + [regex]::Escape($RequestedSerial) + '\s+device\s*$')) { return }
        Start-Sleep -Seconds 2
    } while ([DateTime]::UtcNow -lt $deadline)
    throw 'USB connection lost. Reconnect the device and run Install-Android.cmd again.'
}
if (!$DatDirectory) {
    $default = "C:\Turbine\Asheron's Call"
    if (Test-Path -LiteralPath (Join-Path $default 'client_portal.dat') -PathType Leaf) { $DatDirectory = $default }
    else {
        Add-Type -AssemblyName System.Windows.Forms
        $dialog = New-Object System.Windows.Forms.OpenFileDialog
        try {
            $dialog.Title = "Select client_portal.dat from your Asheron's Call installation"
            $dialog.Filter = 'Asheron''s Call game data|client_portal.dat'
            if ($dialog.ShowDialog() -ne 'OK') { Write-Host 'Setup cancelled.'; return }
            $DatDirectory = Split-Path $dialog.FileName -Parent
        } finally { $dialog.Dispose() }
    }
}
foreach ($name in @('client_portal.dat','client_cell_1.dat','client_local_English.dat')) {
    $file = Join-Path $DatDirectory $name
    if (!(Test-Path -LiteralPath $file -PathType Leaf) -or (Get-Item -LiteralPath $file).Length -eq 0) { throw "Missing DAT: $file" }
}
$deviceSelection = @{}
if ($Serial) { $deviceSelection.Serial = $Serial }
$target = & (Join-Path $PSScriptRoot 'Diagnose-Android.ps1') -ForInstall -AdbPath $AdbPath @deviceSelection
$AdbPath = $target.AdbPath
$Serial = $target.Serial
$deviceArgs = @('-s',$Serial)
Write-Host "Installing AC:Unreal Mobile on $($target.Model). Using game files from $DatDirectory."
$api = (Invoke-Adb -Arguments ($deviceArgs + @('shell','getprop','ro.build.version.sdk')) | Out-String).Trim()
$abis = (Invoke-Adb -Arguments ($deviceArgs + @('shell','getprop','ro.product.cpu.abilist')) | Out-String).Trim()
if ([int]$api -lt 29 -or $abis -notmatch 'arm64-v8a') { throw 'This build requires Android 10 or newer with ARM64 application support.' }
Invoke-Adb -Arguments ($deviceArgs + @('install','-r',[IO.Path]::GetFullPath($Apk))) | Out-Host
$diagnostics = Join-Path $PSScriptRoot 'Logs/Install'
New-Item -ItemType Directory -Force -Path $diagnostics | Out-Null
# Shared transfer verifies size/SHA256 before replacing each DAT, retains settings,
# and uses $package above; it never touches the Quest application.
Install-QuestData -DatDirectory $DatDirectory -DiagnosticDirectory $diagnostics -RecoveryCommand 'Install-Android.cmd'
$launch = & $AdbPath @deviceArgs shell am start -W -n "$package/com.epicgames.unreal.GameActivity" 2>&1
$launchExitCode = $LASTEXITCODE
$launch | Out-Host
if ($launchExitCode -eq 0 -and ($launch -join "`n") -match '(?m)^Status: ok\s*$') {
    for ($second = 0; $second -lt 15; $second++) {
        Start-Sleep -Seconds 1
        $appProcess = & $AdbPath @deviceArgs shell pidof $package
        if ($LASTEXITCODE -ne 0 -or !$appProcess) { break }
    }
    if ($second -eq 15) { Write-Host 'The game process stayed open for 15 seconds.'; return }
}
$report = & (Join-Path $PSScriptRoot 'Diagnose-Android.ps1') -Serial $Serial -AdbPath $AdbPath -OutputDirectory $diagnostics
throw "The app failed to start or closed during startup. Phone diagnostic report: $report"
