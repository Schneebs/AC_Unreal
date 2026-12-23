# Package launcher template. Copy next to the packaged ACUnreal.exe.
$ErrorActionPreference = 'Stop'
$executable = Join-Path $PSScriptRoot 'ACUnreal.exe'
if (!(Test-Path -LiteralPath $executable)) { throw 'Keep this launcher beside ACUnreal.exe in the complete Windows package.' }
$gameExecutable = Join-Path $PSScriptRoot 'ACUnreal/Binaries/Win64/ACUnreal.exe'
if (!(Test-Path -LiteralPath $gameExecutable)) { throw 'The Windows package is incomplete. Keep its ACUnreal and Engine subfolders together.' }
if (Get-Process ACUnreal -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $gameExecutable }) {
    throw 'This VR client is already running. Close that game window before launching another instance.'
}
$runtime = (Get-ItemProperty 'HKLM:/SOFTWARE/Khronos/OpenXR/1' -ErrorAction SilentlyContinue).ActiveRuntime
if (!$runtime -or $runtime -notmatch 'steam') {
    throw 'Start the Meta PC software and SteamVR. In SteamVR settings, select SteamVR as the current OpenXR runtime, then run this launcher again.'
}
Write-Host 'SteamVR must show the headset as connected before the game starts. Open the headset PC/Link connection first if needed.'
$launchId = [guid]::NewGuid().ToString('N')
$ready = [Threading.Semaphore]::new(0, 1, "Local\ACUnrealVR-$launchId-Ready")
$failed = [Threading.Semaphore]::new(0, 1, "Local\ACUnrealVR-$launchId-Failed")
try {
    $gameProcess = Start-Process -FilePath $gameExecutable -ArgumentList @('-vr', "-ACEVRLaunchId=$launchId") -WorkingDirectory $PSScriptRoot -WindowStyle Normal -PassThru
    $deadline = (Get-Date).AddSeconds(30)
    while ((Get-Date) -lt $deadline) {
        if ($ready.WaitOne(250)) { Write-Host 'VR rig active.'; return }
        if ($failed.WaitOne(0)) {
            if (!$gameProcess.HasExited) { $null = $gameProcess.CloseMainWindow() }
            throw 'SteamVR could not provide a headset. Wait until it is connected in SteamVR and launch again.'
        }
        if ($gameProcess.HasExited) { throw 'The client exited before VR initialized.' }
    }
    throw 'VR initialization was not confirmed. Check that SteamVR detects the headset, then close this client before retrying.'
} finally {
    $ready.Dispose()
    $failed.Dispose()
}
