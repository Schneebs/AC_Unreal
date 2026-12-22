#requires -Version 7.0
param(
    [string]$DatDirectory,
    [string]$AndroidSdkRoot = (Join-Path $PSScriptRoot '../Quest/AndroidSDK'),
    [string]$JavaRoot
)

$ErrorActionPreference = 'Stop'
$sdk = (Resolve-Path -LiteralPath $AndroidSdkRoot).Path
$adb = Join-Path $sdk 'platform-tools/adb.exe'
$emulator = Join-Path $sdk 'emulator/emulator.exe'
$name = 'ACUnreal_Tab_S8_Plus'
$previousHome = $env:ANDROID_HOME
$previousAvdHome = $env:ANDROID_AVD_HOME
$env:ANDROID_HOME = $sdk
$env:ANDROID_AVD_HOME = Join-Path $sdk 'avd'
$config = Join-Path $env:ANDROID_AVD_HOME "$name.avd/config.ini"

function Get-TabletSerial {
    $devices = & $adb devices
    if ($LASTEXITCODE) { throw 'ADB could not list connected devices.' }
    foreach ($device in $devices) {
        if ($device -match '^(emulator-\d+)\s+device\s*$') {
            $candidate = $Matches[1]
            if ((& $adb -s $candidate emu avd name 2>$null) -contains $name) { return $candidate }
        }
    }
}

try {
    if (!(Test-Path -LiteralPath $config)) {
        $image = 'system-images;android-35;google_apis;x86_64'
        if (!(Test-Path -LiteralPath (Join-Path $sdk 'system-images/android-35/google_apis/x86_64/system.img'))) {
            throw "Install Android Emulator and the Google APIs x86_64 system image for API 35 in $sdk."
        }
        $toolsDir = Join-Path $sdk 'cmdline-tools/19.0'
        if (!$JavaRoot) { $JavaRoot = & (Join-Path $PSScriptRoot '../Quest/Get-AndroidJavaRoot.ps1') }
        New-Item -ItemType Directory -Path $env:ANDROID_AVD_HOME -Force | Out-Null
        'no' | & (Join-Path $JavaRoot 'bin/java.exe') "-Dcom.android.sdkmanager.toolsdir=$toolsDir" -classpath (Join-Path $toolsDir 'lib/avdmanager-classpath.jar') com.android.sdklib.tool.AvdManagerCli create avd -n $name -k $image -d medium_tablet
        if ($LASTEXITCODE) { throw "Could not create $name." }
        $hardware = [ordered]@{
            'hw.lcd.width' = 2800
            'hw.lcd.height' = 1752
            'hw.lcd.density' = 266
            'hw.ramSize' = 8192
            'hw.cpu.ncore' = 4
            'hw.gpu.enabled' = 'yes'
            'hw.gpu.mode' = 'host'
            'disk.dataPartition.size' = '8G'
            'showDeviceFrame' = 'no'
        }
        $lines = Get-Content -LiteralPath $config | Where-Object { !$hardware.Contains(($_ -split '=', 2)[0]) }
        $lines += $hardware.GetEnumerator() | ForEach-Object { "$($_.Key)=$($_.Value)" }
        Set-Content -LiteralPath $config -Value $lines -Encoding utf8NoBOM
    }

    $serial = Get-TabletSerial
    if (!$serial) {
        Start-Process -FilePath $emulator -WindowStyle Hidden -ArgumentList @('-avd', $name, '-gpu', 'host', '-feature', 'Vulkan', '-no-snapshot', '-no-boot-anim')
    }
    $deadline = [DateTime]::UtcNow.AddMinutes(3)
    do {
        $serial = Get-TabletSerial
        if ($serial -and ((& $adb -s $serial shell getprop sys.boot_completed) -eq '1')) { break }
        if ([DateTime]::UtcNow -ge $deadline) { throw "$name did not finish booting." }
        Start-Sleep -Seconds 2
    } while ($true)

    if ($DatDirectory) {
        $aapt = & (Join-Path $PSScriptRoot '../Quest/Get-AndroidAapt.ps1') $sdk
        & (Join-Path $PSScriptRoot 'Install-Android.ps1') -Serial $serial -DatDirectory $DatDirectory -AdbPath $adb -AaptPath $aapt
        return
    }
    $package = 'com.acecommunity.acunreal.mobile'
    if (!(& $adb -s $serial shell pm path $package | Select-String '^package:')) {
        throw 'The tablet is ready. Run this script with -DatDirectory and the path to the retail DATs to install the local mobile APK.'
    }
    $launch = & $adb -s $serial shell am start -W -n "$package/com.epicgames.unreal.GameActivity" 2>&1
    if ($LASTEXITCODE -ne 0 -or !($launch -match '^Status: ok\s*$')) {
        throw "Could not open AC:Unreal Mobile on $serial. $launch"
    }
    Write-Host "Opened AC:Unreal Mobile on $name ($serial)."
} finally {
    $env:ANDROID_HOME = $previousHome
    $env:ANDROID_AVD_HOME = $previousAvdHome
}
