# ilt/main: how releases would be published (proposal, nothing published)

Status 2026-12-05. Nothing in here has been pushed, uploaded or released. Every
step that leaves this PC needs Caleb's OK.

## How Thwargle publishes today

There is no CI for the game client (the only workflow, `.github/workflows/official-plugins.yml`,
packages catalog plugins). Releases are built by hand on Thwargle's PC:

1. A release commit ("Release AC:Unreal and AC:VR 2026.11.27.170") bumps
   `ACEClientBuild::ReleaseNumber` (170) and `ACEClientBuild::Version`
   (`Unreal/Plugins/ACEClient/Source/ACEClient/Public/ACEClientBuild.h`), the
   `ProjectVersion` in `Unreal/Config/DefaultGame.ini`, the Quest/Mobile ini
   versions and `Quest/Sharing/RELEASE-NOTES.md`. `Test-ReleaseVersion.ps1`
   rejects mismatches.
2. `Unreal/Build/VR/Build-Windows.ps1` runs `RunUAT BuildCookRun -clientconfig=Development
   -build -cook -stage -pak -package -archive` (cooked, pak'd Development build, UE 5.8).
   Also `Build-Linux.ps1`, Quest/Android builds and `Build-UpdateHelper.ps1`
   (native `Update-Client.exe`).
3. `Build-Release.py` assembles the release folder and `release-manifest.json`
   (currently requires `--quest-version`, and Linux from v88).
4. `Build-WindowsInstaller.ps1` runs Inno Setup on `Windows-Installer.iss`
   (`AC-Unreal-Setup-v170.exe`, AppId `{1A8CDD07-...}`, installs to
   `%LOCALAPPDATA%\Programs\ACUnreal`, unsigned).
5. `Stage-WebsiteRelease.py` copies the artifacts into his static website and
   writes `release.json`; he uploads over FTPS (`UPDATE-SYSTEM.md` has the full list).

## How the client finds updates

`UACEUpdateSubsystem` (`ACEUpdateSubsystem.cpp/.h`), launcher/login screen only, once per launch
plus a manual check:

- Manifest: hard-coded `https://thwargle.com/assets/ac/release.json`
  (`ACEUpdates::ManifestURL`). The response must not redirect
  (`GetEffectiveURL() != ManifestURL` fails the check).
- JSON: `version` (int release number), `windowsVersion` etc., and
  `updates.schema = 1` with `updates.windows|linux|quest|android = {file, bytes, sha256}`.
  File names must be exactly `AC-Unreal-Setup-v<N>.exe` etc.
- Download: `https://thwargle.com/downloads/ac/v<N>/<file>`, built in code; again no
  redirect allowed (`ACEUpdateSubsystem.cpp:291`). Size and SHA-256 checked.
- Newer = `Release.Number > ACEClientBuild::ReleaseNumber`. Install = copy
  `Update-Client.exe` to the cache, which waits for exit, runs the installer
  silently into the same folder, and restarts in desktop or VR mode.
- `ACELoginLobby.cpp:846` opens `https://thwargle.com/downloads/ac/v<N>/RELEASE-NOTES.md`.

So a build from `ilt/main` as it stands would offer players *Thwargle's* next
release, and installing it would silently replace the ILT build with stock.
The feed must change before any ILT build reaches players.

## Proposal

### 1. Make the feed configurable (small upstream PR, default unchanged)

Branch `feat/update-feed-config` off `master`:

- Read `[/Script/ACEClient.ACEUpdates] ManifestURL` and `DownloadURLFormat`
  (e.g. `https://github.com/Schneebs/AC_Unreal/releases/download/ilt-v{N}/{file}`)
  from `DefaultGame.ini`; default to the current thwargle.com values. HTTPS only;
  the file-name validation stays as is, so JSON still cannot supply a URL.
- Allow the download to follow one redirect to
  `https://release-assets.githubusercontent.com/` when the configured host is
  `github.com` (the same rule `Mods/ACEPluginDownload.cpp:31` already uses for plugins).
- Same for the release-notes link.
- Tests in `ACE.Updates.*` for the config path and the redirect rule.

This is generic (any fork can point at its own feed), so it has a fair chance
upstream. Until it is accepted it lives on `ilt/main` only; `ilt/main` then
only changes the two ini lines.

### 2. Where ILT builds live

- Installer and release notes: GitHub Releases on `Schneebs/AC_Unreal` (public
  fork; 2 GB per asset, free bandwidth). Tag `ilt-v<N>`, assets
  `AC-Unreal-Setup-v<N>.exe`, `RELEASE-NOTES.md`, optionally the portable zip.
- Manifest: a fixed URL that does not redirect. Either
  `https://raw.githubusercontent.com/Schneebs/AC_Unreal/ilt-feed/release.json`
  (an orphan `ilt-feed` branch holding only `release.json`), or
  `https://ilt.online/assets/ac/release.json` if we'd rather own the domain.
  Recommendation: ilt.online. It is our domain, and the feed can move hosts later
  without a client update.

### 3. Release numbers

`ReleaseNumber` must keep increasing and must never collide with Thwargle's, or
an ILT client could skip or misread an update. Proposal: ILT number =
Thwargle number x 100 + ILT build, e.g. `17001` for the first ILT build on
Thwargle 170, `17101` after merging 171. The manifest accepts numbers up to 100000
(OK until Thwargle 999). Display version stays digits-and-dots as the parser
requires: `2026.12.05.17001`.

### 4. Installer identity

A copy of `Windows-Installer.iss` on `ilt/main` with a new AppId GUID,
`AppName=AC:Unreal (Infinite Leaftide build)`, `DefaultDirName={localappdata}\Programs\ACUnreal-ILT`,
publisher/support URLs pointing at ilt.online, and separate shortcuts, so a
player can keep stock AC:Unreal installed beside it. Saved settings and DATs
are per install folder, so stock and ILT builds don't share options. (Wording
of the product name is Caleb's call; it must credit Thwargle and not pass
itself off as his release.)

### 5. Build and publish steps (script to write, `tools/ilt/Publish-ILTRelease.ps1`)

1. `git fetch upstream`, fast-forward `master` (mirror), merge `master` into `ilt/main`.
2. Bump `ReleaseNumber`/`Version`/`ProjectVersion` to the next ILT number
   (`Test-ReleaseVersion.ps1` must pass).
3. Run `ACE.Updates`, `ACE.Launcher`, `ACE.EnhancedWorld` automation tests.
4. `Build-Windows.ps1` (needs `machine/gpu` hold and no running clients, per CLAUDE.md),
   `Build-UpdateHelper.ps1`.
5. `Build-Release.py` needs a `--windows-only` mode (today it requires Quest and Linux);
   then `Build-WindowsInstaller.ps1` with the ILT `.iss`.
6. Smoke test: install over the previous ILT build in a scratch folder; boot with
   Enhanced world off and on.
7. With Caleb's OK: `gh release create ilt-v<N>` with the assets, then publish
   `release.json` last (artifacts first, as Thwargle does).

Windows (desktop + PC VR) only at first. The feed omits `linux`, `quest` and
`android`; those clients show "No release listed" and are untouched.

### 6. What players do

- First time: download `AC-Unreal-Setup-v<N>.exe` from the GitHub release (or an
  ilt.online download page), install. Windows SmartScreen will warn, because the
  installer is unsigned, as Thwargle's is.
- After that: the launcher shows "update available" and installs in place, as
  stock does. Enhanced world is off by default, so the first launch looks like stock;
  players switch it on under Video Options > Graphics Options.

### Open decisions for Caleb

1. Feed host: ilt.online (recommended) or raw.githubusercontent.
2. Product name and install folder for the ILT build.
3. Whether to send the feed-config PR upstream first (recommended) or carry it on
   `ilt/main` only.
4. Code-signing certificate (not needed to start; it removes the SmartScreen prompt).
