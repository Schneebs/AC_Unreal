<#
.SYNOPSIS
  Copies your AC:Unreal profile (settings, saved logins, journal, plugins) from one install to another,
  by default from the standard AC:Unreal into AC:Unreal (Leaftide).

.DESCRIPTION
  Each install keeps its own profile in <install>\ACUnreal\Saved, so a new Leaftide install starts
  empty. This copies:
    Config     GameUserSettings.ini, Input.ini, ACEVR.ini (graphics, keys, VR)
    Login      saved logins and server list
    Journal, SaveGames
    ClientPlugins  installed plugins, their settings and profiles (linked plugin folders stay links)
  It skips logs, crash-reporter files and the mesh cache (it rebuilds itself; -IncludeMeshCache copies it).

  Files already in the destination are backed up to Saved\ProfileBackups\<time> before they are
  replaced. Files only the destination has are kept. Close the destination game first.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File Copy-ACUnrealProfile.ps1
  Finds both installs, shows what it will copy and asks before copying.
.EXAMPLE
  Copy-ACUnrealProfile.ps1 -From "D:\Games\ACUnreal" -To "$env:LOCALAPPDATA\Programs\ACUnreal-Leaftide" -Yes
.EXAMPLE
  Copy-ACUnrealProfile.ps1 -Reverse
  Copies from Leaftide back to the standard AC:Unreal.
#>
[CmdletBinding()]
param(
    # Install folder (the one holding ACUnreal.exe) to copy from. Default: the standard AC:Unreal.
    [string]$From,
    # Install folder to copy into. Default: AC:Unreal (Leaftide).
    [string]$To,
    # Swap the default direction: Leaftide to the standard AC:Unreal.
    [switch]$Reverse,
    # Also copy Saved\ACEClient\MeshCache (large; rebuilt automatically when missing).
    [switch]$IncludeMeshCache,
    # Show what would be copied and stop.
    [switch]$DryRun,
    # Do not ask before copying.
    [switch]$Yes,
    # Wait for Enter before closing (for the Start menu shortcut and the installer's checkbox).
    [switch]$Pause
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2.0
if ($Pause) {
    # Rerun without -Pause so the window stays open after success or failure alike.
    $forward = @{} + $PSBoundParameters; $forward.Remove('Pause') | Out-Null
    try { & $PSCommandPath @forward } catch { Write-Host "Not copied: $($_.Exception.Message)" -ForegroundColor Red }
    Read-Host 'Press Enter to close' | Out-Null
    return
}

$StockAppId = '{1A8CDD07-D4C5-4F9E-9788-08636A6D7C31}'
$LeaftideAppId = '{0D1A32D9-72C7-482B-AE29-FB3D03B4557E}'
$ConfigFiles = @('GameUserSettings.ini', 'Input.ini', 'ACEVR.ini')
$Folders = @('Login', 'Journal', 'SaveGames', 'ClientPlugins')

function Find-Install([string]$AppId, [string]$DefaultName) {
    foreach ($hive in 'HKCU:', 'HKLM:') {
        $key = "$hive\Software\Microsoft\Windows\CurrentVersion\Uninstall\${AppId}_is1"
        $location = Get-ItemProperty -LiteralPath $key -Name InstallLocation -ErrorAction SilentlyContinue |
            Select-Object -ExpandProperty InstallLocation -ErrorAction SilentlyContinue
        if ($location -and (Test-Path -LiteralPath (Join-Path $location 'ACUnreal.exe'))) { return $location.TrimEnd('\') }
    }
    $default = Join-Path $env:LOCALAPPDATA "Programs\$DefaultName"
    if (Test-Path -LiteralPath (Join-Path $default 'ACUnreal.exe')) { return $default }
    return $null
}

function Resolve-Install([string]$Path, [string]$Role) {
    if (!$Path) { throw "Could not find the $Role install. Pass -$Role with the folder that holds ACUnreal.exe." }
    $full = [IO.Path]::GetFullPath($Path).TrimEnd('\')
    if (!(Test-Path -LiteralPath (Join-Path $full 'ACUnreal.exe'))) {
        throw "$full is not an AC:Unreal install folder (no ACUnreal.exe). Pass -$Role with the folder that holds ACUnreal.exe."
    }
    return $full
}

$here = $PSScriptRoot
$stock = Find-Install $StockAppId 'ACUnreal'
$leaftide = Find-Install $LeaftideAppId 'ACUnreal-Leaftide'
# Run from inside a Leaftide install: that install is the default destination.
if ($here -and (Test-Path -LiteralPath (Join-Path $here 'ACUnreal.exe')) -and $here -ne $stock) { $leaftide = $here.TrimEnd('\') }
if (!$From) { $From = if ($Reverse) { $leaftide } else { $stock } }
if (!$To) { $To = if ($Reverse) { $stock } else { $leaftide } }
$From = Resolve-Install $From 'From'
$To = Resolve-Install $To 'To'
if ($From -eq $To) { throw "From and To are the same install: $From" }

$source = Join-Path $From 'ACUnreal\Saved'
$target = Join-Path $To 'ACUnreal\Saved'
if (!(Test-Path -LiteralPath $source)) { throw "Nothing to copy: $source does not exist (has that install been started yet?)." }

$targetGame = Join-Path $To 'ACUnreal\Binaries\Win64\ACUnreal.exe'
$running = @(Get-Process -Name ACUnreal -ErrorAction SilentlyContinue | Where-Object {
    try { $_.Path -and ([IO.Path]::GetFullPath($_.Path) -eq $targetGame) } catch { $false } })
if ($running.Count -gt 0) { throw "AC:Unreal is running from $To. Close it first; it would overwrite the copied settings when it exits." }

# --- What to copy ----------------------------------------------------------------------------------
# Each entry: relative path under Saved, and whether it is a linked folder to recreate as a link.
$items = New-Object System.Collections.Generic.List[object]
function Add-Tree([string]$Relative) {
    $path = Join-Path $source $Relative
    $item = Get-Item -LiteralPath $path -Force
    if ($item.PSIsContainer -and ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        $linkTarget = @($item.Target)[0]
        if ($linkTarget -and !([IO.Path]::IsPathRooted($linkTarget))) { $linkTarget = Join-Path (Split-Path $path) $linkTarget }
        $items.Add([pscustomobject]@{ Relative = $Relative; Link = $linkTarget; Bytes = 0 })
        return
    }
    if (!$item.PSIsContainer) { $items.Add([pscustomobject]@{ Relative = $Relative; Link = $null; Bytes = $item.Length }); return }
    foreach ($child in Get-ChildItem -LiteralPath $path -Force) { Add-Tree (Join-Path $Relative $child.Name) }
}
if (Test-Path -LiteralPath (Join-Path $source 'Config')) {
    foreach ($file in Get-ChildItem -LiteralPath (Join-Path $source 'Config') -Recurse -File -Force) {
        if ($ConfigFiles -contains $file.Name -and $file.FullName -notmatch '\\CrashReportClient\\') {
            Add-Tree $file.FullName.Substring($source.Length + 1)
        }
    }
}
foreach ($folder in $Folders) { if (Test-Path -LiteralPath (Join-Path $source $folder)) { Add-Tree $folder } }
if ($IncludeMeshCache -and (Test-Path -LiteralPath (Join-Path $source 'ACEClient\MeshCache'))) { Add-Tree 'ACEClient\MeshCache' }
if ($items.Count -eq 0) { throw "Nothing to copy in $source." }

# A linked folder in the destination where the source has a real one: copying through the link would
# overwrite whatever it points at (a plugin's development folder), so the link itself is replaced.
$destinationLinks = New-Object System.Collections.Generic.List[string]
foreach ($entry in $items) {
    $parts = $entry.Relative -split '\\'
    for ($i = 1; $i -lt $parts.Count; $i++) {
        $relative = $parts[0..($i - 1)] -join '\'
        $probe = Join-Path $target $relative
        if ($destinationLinks -contains $relative -or !(Test-Path -LiteralPath $probe)) { continue }
        if ((Get-Item -LiteralPath $probe -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) { $destinationLinks.Add($relative) }
    }
}
$linkedAway = { param($rel) foreach ($l in $destinationLinks) { if ($rel.StartsWith("$l\")) { return $true } }; return $false }
$replaced = @($destinationLinks | ForEach-Object { [pscustomobject]@{ Relative = $_; Link = $null; Bytes = 0 } }) +
    @($items | Where-Object { !(& $linkedAway $_.Relative) -and (Test-Path -LiteralPath (Join-Path $target $_.Relative)) })
$totalBytes = ($items | Measure-Object Bytes -Sum).Sum
Write-Host "Copy AC:Unreal profile"
Write-Host "  From : $From"
Write-Host "  To   : $To"
foreach ($group in $items | Group-Object { ($_.Relative -split '\\')[0] }) {
    $links = @($group.Group | Where-Object Link).Count
    Write-Host ("  {0,-14} {1,5} files {2,10:N0} KB{3}" -f $group.Name, ($group.Count - $links), (($group.Group | Measure-Object Bytes -Sum).Sum / 1KB), $(if ($links) { ", $links linked folder(s)" } else { '' }))
}
Write-Host ("  Total {0:N1} MB; {1} existing file(s) in the destination will be backed up and replaced." -f ($totalBytes / 1MB), $replaced.Count)
if ($DryRun) { Write-Host 'Dry run: nothing copied.'; return }
if (!$Yes) {
    $answer = Read-Host 'Copy now? (y/n)'
    if ($answer -notmatch '^(y|yes)$') { Write-Host 'Nothing copied.'; return }
}

# --- Copy ------------------------------------------------------------------------------------------
$backup = Join-Path $target ('ProfileBackups\' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
for ($n = 2; Test-Path -LiteralPath $backup; $n++) { $backup = $backup -replace '(-\d+)?$', "-$n" }
foreach ($entry in $replaced) {
    $existing = Join-Path $target $entry.Relative
    $saved = Join-Path $backup $entry.Relative
    New-Item -ItemType Directory -Path (Split-Path $saved) -Force | Out-Null
    $existingItem = Get-Item -LiteralPath $existing -Force
    if ($existingItem.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        # Record where an existing link pointed instead of copying what it points at.
        Set-Content -LiteralPath ($saved + '.link.txt') -Value (@($existingItem.Target)[0]) -Encoding UTF8
        $existingItem.Delete()
    } elseif ($existingItem.PSIsContainer) {
        # A real folder where the source has a link: keep it in the backup.
        Move-Item -LiteralPath $existing -Destination $saved
    } else {
        Copy-Item -LiteralPath $existing -Destination $saved -Force
    }
}
$copied = 0
foreach ($entry in $items) {
    $destination = Join-Path $target $entry.Relative
    New-Item -ItemType Directory -Path (Split-Path $destination) -Force | Out-Null
    if ($entry.Link) {
        New-Item -ItemType Junction -Path $destination -Target $entry.Link | Out-Null
    } else {
        Copy-Item -LiteralPath (Join-Path $source $entry.Relative) -Destination $destination -Force
    }
    $copied++
}
Write-Host "Copied $copied item(s) into $target."
if ($replaced.Count) { Write-Host "Replaced files were backed up to $backup." }
