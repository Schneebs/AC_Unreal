<#
.SYNOPSIS
  Publishes an AC:Unreal (Leaftide) release: the installer on GitHub Releases, then release.json on the
  ilt-feed branch, which the in-game updater reads (Unreal/Config/DefaultGame.ini [ACE.Updates]).

.DESCRIPTION
  A dry run by default: it checks the release folder, writes release.json into it, and prints what
  -Publish would do. Nothing leaves this PC without -Publish.

  Order with -Publish: create the GitHub release (tag ilt-v<number>) with the installer, check that the
  download address answers, and only then move the feed. Players never see a release.json that points
  at a missing file.

  Make the release folder first:
    python Unreal/Build/VR/Build-Release.py --windows-only --release-number 17001 --windows-version 2026.12.07.17001 --release-notes tools/ilt/RELEASE-NOTES.md
    pwsh Unreal/Build/VR/Build-WindowsInstaller.ps1 -Leaftide -ReleaseDirectory Releases/<folder> -Compiler "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"
  (Inno Setup on this PC is a per-user install, not the script's default Program Files path.)

.EXAMPLE
  powershell -File tools/ilt/Publish-LeaftideRelease.ps1 -ReleaseDirectory Releases/2026.12.07-v17001-windows
.EXAMPLE
  powershell -File tools/ilt/Publish-LeaftideRelease.ps1 -ReleaseDirectory Releases/2026.12.07-v17001-windows -Publish
#>
param(
    [Parameter(Mandatory)][string]$ReleaseDirectory,
    [string]$Repo = 'Schneebs/AC_Unreal',
    [string]$Remote = 'origin',
    [string]$FeedBranch = 'ilt-feed',
    # Commit the release tag points at. It must already be on the remote. Default: this checkout's HEAD.
    [string]$Target,
    # Also upload the portable ZIP (the installer is what the updater downloads).
    [switch]$IncludePortableZip,
    [switch]$Publish
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2.0

function Fail([string]$Message) { throw "Publish-LeaftideRelease: $Message" }
function Get-Sha256([string]$Path) { (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToUpperInvariant() }
function Invoke-Git { & git @args; if ($LASTEXITCODE -ne 0) { Fail "git $($args -join ' ') failed" } }

$repoRoot = (& git -C $PSScriptRoot rev-parse --show-toplevel).Trim()
if ($LASTEXITCODE -ne 0) { Fail 'Run this from inside the AC_Unreal repository.' }
$release = (Resolve-Path -LiteralPath $ReleaseDirectory).Path
$manifestPath = Join-Path $release 'release-manifest.json'
if (!(Test-Path -LiteralPath $manifestPath)) { Fail "No release-manifest.json in $release. Run Build-Release.py --windows-only first." }
$meta = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json

# --- What is being released -------------------------------------------------------------------------
$number = if ($meta.PSObject.Properties['releaseNumber']) { [int]$meta.releaseNumber } else { [int]$meta.questVersionCode }
# Leaftide numbering is Thwargle's release x 100 + n (first build 17001); a stock number means a mix-up.
if ($number -lt 10000 -or $number -gt 100000) { Fail "Release number $number is not a Leaftide number (Thwargle release x 100 + n)." }
$version = [string]$meta.windowsVersion
if ($version -notmatch '^\d{4}\.\d{2}\.\d{2}\.(\d+)$' -or [int]$Matches[1] -ne $number) { Fail "windowsVersion '$version' must be YYYY.MM.DD.$number." }
if (!$meta.PSObject.Properties['windowsInstaller']) { Fail 'No installer in the manifest. Run Build-WindowsInstaller.ps1 -Leaftide first.' }
$installer = $meta.windowsInstaller
# The in-game updater accepts only this file name (ACEUpdates::ParseManifest).
$expectedName = "AC-Unreal-Setup-v$number.exe"
if ($installer.file -ne $expectedName) { Fail "Installer must be named $expectedName (the updater checks the name)." }

$sums = @{}
foreach ($line in Get-Content -LiteralPath (Join-Path $release 'SHA256SUMS.txt')) {
    if ($line -match '^([0-9A-Fa-f]{64})  (.+)$') { $sums[$Matches[2]] = $Matches[1].ToUpperInvariant() }
}
$assets = @($expectedName, 'SHA256SUMS.txt', 'RELEASE-NOTES.md')
if ($IncludePortableZip) { $assets += "AC-Unreal-and-AC-VR-Windows-v$number.zip" }
foreach ($name in $assets) {
    $path = Join-Path $release $name
    if (!(Test-Path -LiteralPath $path)) { Fail "Missing release file: $name" }
    $bytes = (Get-Item -LiteralPath $path).Length
    # GitHub refuses release assets of 2 GiB or more; the updater has the same limit.
    if ($bytes -ge 2GB) { Fail "$name is $bytes bytes; GitHub release assets must be under 2 GiB." }
    if ($name -ne 'SHA256SUMS.txt' -and $name -ne 'RELEASE-NOTES.md' -and $sums[$name] -ne (Get-Sha256 $path)) { Fail "Checksum mismatch: $name" }
}
$setupPath = Join-Path $release $expectedName
$setupSha = Get-Sha256 $setupPath
$setupBytes = (Get-Item -LiteralPath $setupPath).Length
if ($setupSha -ne ([string]$installer.sha256).ToUpperInvariant() -or $setupBytes -ne [int64]$installer.bytes) { Fail 'Installer differs from the manifest.' }

# --- release.json (the feed file) -------------------------------------------------------------------
$windows = [ordered]@{ file = $expectedName; bytes = $setupBytes; sha256 = $setupSha }
$feed = [ordered]@{
    version = $number
    date = if ($meta.PSObject.Properties['releaseDate']) { $meta.releaseDate } else { $version.Substring(0, 10).Replace('.', '-') }
    product = 'AC:Unreal (Leaftide)'
    windowsVersion = $version
    windowsSigned = $false
    gameDataIncluded = $false
    windows = $windows
    updates = [ordered]@{ schema = 1; windows = $windows }
}
$feedJson = ($feed | ConvertTo-Json -Depth 6) + "`n"
$feedPath = Join-Path $release 'release.json'
[IO.File]::WriteAllText($feedPath, $feedJson, (New-Object Text.UTF8Encoding $false))

$tag = "ilt-v$number"
$title = "AC:Unreal (Leaftide) v$number ($version)"
$downloadUrl = "https://github.com/$Repo/releases/download/$tag/$expectedName"
if (!$Target) { $Target = (& git -C $repoRoot rev-parse HEAD).Trim() }

# --- Read-only checks against GitHub ----------------------------------------------------------------
# From here on every native command's exit code is checked explicitly. Windows PowerShell turns any
# stderr text (git and gh progress) into a terminating error under 'Stop', even on success.
$ErrorActionPreference = 'Continue'
$problems = @()
$gh = Get-Command gh -ErrorAction SilentlyContinue
if (!$gh) { $problems += 'gh (GitHub CLI) is not installed.' }
else {
    & gh auth status --hostname github.com *> $null
    if ($LASTEXITCODE -ne 0) { $problems += 'gh is not signed in (gh auth login).' }
    & gh release view $tag --repo $Repo *> $null
    if ($LASTEXITCODE -eq 0) { $problems += "Release $tag already exists on $Repo; releases are never replaced. Bump the number." }
}
& git -C $repoRoot fetch --quiet $Remote *> $null
$onRemote = @(& git -C $repoRoot branch -r --contains $Target 2>$null | ForEach-Object { $_.Trim() } | Where-Object { $_ -like "$Remote/*" })
if ($onRemote.Count -eq 0) { $problems += "Commit $Target is not on $Remote yet; push ilt/main first." }
$currentFeed = $null
& git -C $repoRoot rev-parse --verify --quiet "refs/remotes/$Remote/$FeedBranch" *> $null
$feedExists = $LASTEXITCODE -eq 0
if ($feedExists) {
    $raw = & git -C $repoRoot show "$Remote/${FeedBranch}:release.json" 2>$null
    if ($LASTEXITCODE -eq 0) {
        $currentFeed = ($raw -join "`n") | ConvertFrom-Json
        if ([int]$currentFeed.version -ge $number) { $problems += "The feed already offers v$($currentFeed.version); this release must be newer." }
    }
}

Write-Host "AC:Unreal (Leaftide) release $number ($version)"
Write-Host "  Release folder : $release"
Write-Host "  Installer      : $expectedName, $setupBytes bytes, SHA256 $setupSha"
Write-Host "  Tag / target   : $tag on $Repo at $Target"
Write-Host "  Assets         : $($assets -join ', ')"
Write-Host "  Download URL   : $downloadUrl"
Write-Host "  Feed           : $Remote/$FeedBranch release.json $(if ($currentFeed) { "v$($currentFeed.version) -> v$number" } elseif ($feedExists) { '(no release.json yet)' } else { '(branch will be created)' })"
Write-Host "  release.json   : $feedPath"
foreach ($p in $problems) { Write-Warning $p }

if (!$Publish) {
    Write-Host ''
    Write-Host "Dry run: nothing was published. $(if ($problems) { 'Fix the warnings, then rerun' } else { 'Rerun' }) with -Publish once Caleb has said yes."
    return
}
if ($problems) { Fail 'Not publishing; fix the warnings above first.' }

# --- 1. GitHub release --------------------------------------------------------------------------------
$assetPaths = $assets | ForEach-Object { Join-Path $release $_ }
& gh release create $tag @assetPaths --repo $Repo --target $Target --title $title --notes-file (Join-Path $release 'RELEASE-NOTES.md')
if ($LASTEXITCODE -ne 0) { Fail 'gh release create failed; the feed was not changed.' }

# --- 2. The download must answer before the feed points at it -----------------------------------------
# GitHub redirects to a signed CDN address that answers GET only, so ask for the first byte and read
# the total size from Content-Range. curl.exe ships with Windows 10 and later.
$ok = $false
for ($try = 1; $try -le 10 -and !$ok; $try++) {
    $headers = & curl.exe -sSL -r 0-0 -o NUL -D - $downloadUrl 2>$null
    $range = @($headers | Where-Object { $_ -match '^content-range:\s*bytes 0-0/(\d+)' } | Select-Object -Last 1)
    $ok = $range.Count -eq 1 -and $range[0] -match '/(\d+)\s*$' -and [int64]$Matches[1] -eq $setupBytes
    if (!$ok) { Start-Sleep -Seconds 6 }
}
if (!$ok) { Fail "Release $tag is up, but $downloadUrl did not answer with the installer. The feed was not changed; check the release page." }

# --- 3. Feed: commit release.json on the feed branch ------------------------------------------------
$work = Join-Path ([IO.Path]::GetTempPath()) ("ilt-feed-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
try {
    if ($feedExists) { Invoke-Git -C $repoRoot worktree add --quiet --detach $work "$Remote/$FeedBranch" }
    else {
        Invoke-Git -C $repoRoot worktree add --quiet --detach $work
        Invoke-Git -C $work checkout --quiet --orphan "ilt-feed-publish-$number"
        Invoke-Git -C $work rm -rf --quiet .
    }
    [IO.File]::WriteAllText((Join-Path $work 'release.json'), $feedJson, (New-Object Text.UTF8Encoding $false))
    Invoke-Git -C $work add release.json
    Invoke-Git -C $work commit --quiet -m "Leaftide feed: v$number ($version)"
    Invoke-Git -C $work push $Remote "HEAD:refs/heads/$FeedBranch"
} finally {
    & git -C $repoRoot worktree remove --force $work *> $null
    if (!$feedExists) { & git -C $repoRoot branch -D "ilt-feed-publish-$number" *> $null }
}
Write-Host "Published $title. The in-game updater sees it at https://raw.githubusercontent.com/$Repo/$FeedBranch/release.json"
