@echo off
setlocal
set "ACE_REPORT_FILE=%~f0"
set "ACE_REPORT_DIR=%~dp0"
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -Command "try { $source = [IO.File]::ReadAllText($env:ACE_REPORT_FILE); $body = ($source -split '(?m)^# POWERSHELL\r?$',2)[1]; & ([scriptblock]::Create($body)) -Bundle -TryOpenGL -OutputDirectory $env:ACE_REPORT_DIR } catch { Write-Host $_.Exception.Message -ForegroundColor Red; exit 1 }"
set "ACE_REPORT_RESULT=%ERRORLEVEL%"
pause
exit /b %ACE_REPORT_RESULT%
# POWERSHELL
param([string]$Serial, [string]$AdbPath, [string]$OutputDirectory, [switch]$TryOpenGL, [switch]$Bundle, [switch]$ForInstall)
$ErrorActionPreference = 'Stop'
$package = 'com.acecommunity.acunreal.mobile'
$activity = "$package/com.epicgames.unreal.GameActivity"
$runId = (Get-Date -Format 'yyyyMMdd-HHmmss') + '-' + [guid]::NewGuid().ToString('N').Substring(0,6)
$temporary = Join-Path ([IO.Path]::GetTempPath()) "ACUnreal-Diagnostics-$runId"

function File-Sha256([string]$path) {
    $algorithm = [Security.Cryptography.SHA256]::Create()
    $inputFile = [IO.File]::OpenRead($path)
    try { return [BitConverter]::ToString($algorithm.ComputeHash($inputFile)).Replace('-','') }
    finally { $inputFile.Dispose(); $algorithm.Dispose() }
}

function Find-Adb {
    if ($AdbPath) { return (Get-Item -LiteralPath $AdbPath -ErrorAction Stop).FullName }
    $found = Get-Command adb.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($found) { return $found.Source }
    foreach ($sdk in @($env:ANDROID_HOME,$env:ANDROID_SDK_ROOT,"$env:LOCALAPPDATA/Android/Sdk")) {
        if ($sdk -and (Test-Path -LiteralPath "$sdk/platform-tools/adb.exe" -PathType Leaf)) {
            return "$sdk/platform-tools/adb.exe"
        }
    }
    $cache = Join-Path $env:LOCALAPPDATA 'ACUnreal/Support/platform-tools-37.0.3'
    $expected = @{
        'adb.exe' = 'bae5ce98846b19caa74a34900850caa8b21d01976932b2ad83baeb5de5651aee'
        'AdbWinApi.dll' = 'ed20abfb8b423029a2278d3947c1a1235774afd1b0e0e08405591e6f1d237a49'
        'AdbWinUsbApi.dll' = 'ac658211ac7991ce581f4f2efff86358abdca8eb1bc0f38d7686cbf4215f7c1f'
    }
    $missing = @($expected.Keys | Where-Object {
        !(Test-Path -LiteralPath "$cache/$_" -PathType Leaf) -or (File-Sha256 "$cache/$_") -ne $expected[$_]
    })
    if (!$missing.Count) { return "$cache/adb.exe" }
    Write-Host 'Downloading Android platform-tools from Google...'
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    $archive = Join-Path $temporary 'platform-tools.zip'
    $ProgressPreference = 'SilentlyContinue'
    Invoke-WebRequest -UseBasicParsing 'https://dl.google.com/android/repository/platform-tools_r37.0.3-win.zip' -OutFile $archive -TimeoutSec 120
    if ((File-Sha256 $archive) -ne '89D108360A3BF2924D3BEA837239EDACCC22FD6FF5BEFD3787C4348A9FE4F09D') {
        throw 'The platform-tools download failed checksum verification.'
    }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::ExtractToDirectory($archive,$temporary)
    $null = New-Item -ItemType Directory -Force -Path $cache
    foreach ($name in $missing) { Copy-Item -LiteralPath "$temporary/platform-tools/$name" -Destination "$cache/$name" -Force }
    return "$cache/adb.exe"
}

function Read-Adb([string[]]$Arguments) {
    # Windows PowerShell treats ADB daemon startup messages on stderr as errors.
    $ErrorActionPreference = 'Continue'
    $lines = @(& $adb @Arguments 2>&1 | ForEach-Object { "$_" })
    if ($LASTEXITCODE) { throw "ADB failed: $($lines -join ' ')" }
    $lines
}
function Device([string[]]$Arguments) { Read-Adb (@('-s',$Serial,'shell') + $Arguments) }

function Select-Device {
    Write-Host 'Connect and unlock the tablet. Enable USB debugging and tap Allow on the tablet if prompted.'
    $deadline = [DateTime]::UtcNow.AddSeconds(90)
    do {
        $rows = @(Read-Adb @('devices','-l') | Where-Object { $_ -match '^\S+\s+device(?:\s|$)' })
        $eligible = @(foreach ($row in $rows) {
            $id = ($row -split '\s+')[0]
            if ($ForInstall) {
                $model = (Read-Adb @('-s',$id,'shell','getprop','ro.product.model') | Out-String).Trim()
                if ($model -notmatch '^(?:Meta |Oculus )?Quest\b') { $row }
            } elseif ((Read-Adb @('-s',$id,'shell','pm','list','packages',$package)) -contains "package:$package") { $row }
        })
        if ($eligible.Count -eq 1) { return ($eligible[0] -split '\s+')[0] }
        if ($eligible.Count -gt 1) {
            for ($i = 0; $i -lt $eligible.Count; $i++) { Write-Host "$($i+1). $($eligible[$i])" }
            $choice = Read-Host 'Choose your tablet number'
            if ($choice -notmatch '^\d+$' -or [int]$choice -lt 1 -or [int]$choice -gt $eligible.Count) { throw 'Invalid device number.' }
            return ($eligible[([int]$choice)-1] -split '\s+')[0]
        }
        Start-Sleep -Seconds 2
    } while ([DateTime]::UtcNow -lt $deadline)
    if ($ForInstall) { throw 'No authorized phone or tablet found. Check USB debugging and the USB data cable, then run Install-Android.cmd again.' }
    throw 'No authorized device with AC:Unreal Mobile was found. Check USB debugging, the USB data cable, and the installed app, then run this file again.'
}

function Save-Report([string]$label, [string[]]$launch, [string]$since) {
    $lines = @(
        "Capture: $label"; "PC time: $([DateTimeOffset]::Now.ToString('o'))"
        $launch
        foreach ($key in @('ro.product.manufacturer','ro.product.model','ro.build.version.release','ro.build.version.sdk','ro.soc.model','ro.product.cpu.abilist','ro.opengles.version')) {
            "$key=$(Device @('getprop',$key))"
        }
        "page_size=$(Device @('getconf','PAGE_SIZE'))"
        Device @('dumpsys','SurfaceFlinger') | Select-String '^\s*GLES:' | Select-Object -First 1 | ForEach-Object Line
        Device @('pm','list','features') | Select-String 'vulkan|reqGlEsVersion' | ForEach-Object Line
        Device @('dumpsys','package',$package) | Select-String 'versionName=|versionCode=' | ForEach-Object Line
        if ([int](Device @('getprop','ro.build.version.sdk')) -ge 30) {
            Device @('dumpsys','activity','exit-info',$package) | Select-String 'ApplicationExitInfo|reason=|timestamp=|status=|description=' | Select-Object -First 42 | ForEach-Object Line
        }
        $installed = (Device @('pm','list','packages','-U',$package)) -join ' '
        if ($installed -match "package:$([regex]::Escape($package))\s+uid:(\d+)") {
            $uid = $Matches[1]
            $window = if ($since) { @('-T',$since) } else { @('-t','5000') }
            Device (@('logcat','-d', "--uid=$uid",'-b','main','-b','crash') + $window) |
                Select-String 'AndroidRuntime.*(FATAL EXCEPTION|Caused by:|Exception|Error|\bat [\w.$]+\()|Fatal signal|Abort message|stack corruption|UnsatisfiedLinkError|dlopen failed|backtrace:|#\d+ pc |LogRHI:|LogVulkanRHI:|LogAndroid:.*(GPU|OpenGL|Vulkan)|OpenGL ES|Fatal error:|OutOfMemoryError|Engine is initialized' |
                Select-Object -Last 180 | ForEach-Object Line
        }
    )
    $path = Join-Path $reportDir "Phone-Startup-$runId-$label.txt"
    $lines | Set-Content -LiteralPath $path -Encoding UTF8
    $path
}

function Capture-Launch([string]$label, [string[]]$intent) {
    Write-Host "Starting AC:Unreal Mobile ($label). Please keep the tablet unlocked."
    $since = (Device @('date','+%s.%N') | Select-Object -First 1).Trim()
    if ($since -notmatch '^\d+\.\d+$') { $since = '' }
    $launch = @(Device (@('am','start','-S','-W','-n',$activity) + $intent))
    Start-Sleep -Seconds 15
    Save-Report $label $launch $since
}

$null = New-Item -ItemType Directory -Path $temporary
try {
    $adb = Find-Adb
    if (!$Serial) { $Serial = Select-Device }
    if ($Serial -notmatch '^[A-Za-z0-9._:-]+$') { throw 'Invalid device serial.' }
    if ($ForInstall) {
        $model = (Device @('getprop','ro.product.model') | Out-String).Trim()
        if (!$model -or $model -match '^(?:Meta |Oculus )?Quest\b') { throw 'Connect an Android phone or tablet for the mobile installer.' }
        return [pscustomobject]@{AdbPath=$adb; Serial=$Serial; Model=$model}
    }
    if (!(Device @('pm','path',$package) | Select-String '^package:')) {throw 'AC:Unreal Mobile is not installed on the selected device.'}
    $reportDir = if ($Bundle) { Join-Path $temporary 'reports' } else { $OutputDirectory }
    $null = New-Item -ItemType Directory -Force -Path $reportDir
    # Record the original exit before any force-stop or new launch adds exit history.
    $before = Save-Report 'original' @()
    if (!$Bundle) { $before }
    try {
        if ($Bundle) { $null = Capture-Launch 'normal' @('-a','android.intent.action.MAIN','-c','android.intent.category.LAUNCHER') }
        if ($TryOpenGL) {
            $info = (Device @('dumpsys','package',$package)) -join "`n"
            $renderer = Get-Content -LiteralPath $before | Where-Object { $_ -match '^\s*GLES:' } | Select-Object -First 1
            $unsupportedGL = $renderer -match '\bOpenGL ES(?:-CM)?\s+(\d+)\.(\d+)\b' -and
                ([int]$Matches[1] -lt 3 -or ([int]$Matches[1] -eq 3 -and [int]$Matches[2] -lt 2))
            if ($info -match 'versionCode=(\d+)' -and [int]$Matches[1] -ge 171) {
                if ($unsupportedGL) {
                    $reason = "Skipped the OpenGL retry because this driver reports less than OpenGL ES 3.2. The normal launch uses automatic renderer selection."
                    Write-Host $reason
                    $after = Join-Path $reportDir "Phone-Startup-$runId-opengl-skipped.txt"
                    @($reason,$renderer,"versionCode=$($Matches[1])") |
                        Set-Content -LiteralPath $after -Encoding UTF8
                } else {
                    $after = Capture-Launch 'opengl' @('-a',"$package.OPENGL")
                }
                if (!$Bundle) { $after }
            } else { Write-Host 'This installed version predates the OpenGL shortcut.' }
        }
    } catch {
        if (!$Bundle) { throw }
        $_.Exception.Message | Set-Content -LiteralPath (Join-Path $reportDir 'capture-error.txt') -Encoding UTF8
        Write-Host 'The device disconnected or the retry failed. The ZIP includes the evidence collected so far.'
    }
    if ($Bundle) {
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $name = "ACUnreal-Android-Logs-$runId.zip"
        $written = $false
        $desktop = [Environment]::GetFolderPath('DesktopDirectory')
        $folders = @($OutputDirectory,$desktop,[IO.Path]::GetTempPath())
        if ([IO.Path]::GetFullPath($OutputDirectory).StartsWith([IO.Path]::GetTempPath(),[StringComparison]::OrdinalIgnoreCase)) {
            # Explorer can launch the CMD inside a temporary copy of a ZIP.
            $folders = @($desktop,$OutputDirectory,[IO.Path]::GetTempPath())
        }
        foreach ($folder in $folders | Select-Object -Unique) {
            if (!$folder) { continue }
            $zip = Join-Path $folder $name
            try {
                [IO.Compression.ZipFile]::CreateFromDirectory($reportDir,$zip)
                $written = $true
                break
            } catch [System.UnauthorizedAccessException] { continue }
              catch [System.IO.IOException] { continue }
        }
        if (!$written) {throw "Could not save the ZIP. The reports are in $reportDir"}
        Write-Host "Send this ZIP to support:`n$zip"
    }
} finally {
    if (!$Bundle -or $written -or !(Test-Path -LiteralPath "$temporary/reports")) {
        if ([IO.Path]::GetDirectoryName($temporary).TrimEnd('\') -eq [IO.Path]::GetTempPath().TrimEnd('\') -and
            [IO.Path]::GetFileName($temporary) -eq "ACUnreal-Diagnostics-$runId") {
            Remove-Item -LiteralPath $temporary -Recurse -Force -ErrorAction SilentlyContinue
        }
    }
}
