param(
    [string]$InstalledLogin = (Join-Path $env:LOCALAPPDATA 'Programs\ACUnreal\ACUnreal\Saved\Login\LastLogin.dat'),
    [string]$TestLoginDirectory = (Join-Path $PSScriptRoot '..\..\Unreal\Saved\Login')
)

$ErrorActionPreference = 'Stop'
$source = Get-Item -LiteralPath $InstalledLogin
if ($source.Length -le 0 -or $source.Length -gt 1MB) {
    throw 'The installed AC:Unreal login profile is empty or too large to load.'
}

$directory = [IO.Directory]::CreateDirectory($TestLoginDirectory).FullName
$destination = Join-Path $directory 'LastLogin.dat'
$temporary = Join-Path $directory ('wall-login-' + [guid]::NewGuid().ToString('N') + '.tmp')
try {
    # Copy the Windows-encrypted bytes as a unit. Only the game opens the profile.
    [IO.File]::Copy($source.FullName, $temporary)
    if (-not [IO.File]::Exists($destination)) {
        [IO.File]::Move($temporary, $destination)
    } elseif ((Get-FileHash -LiteralPath $temporary).Hash -ne (Get-FileHash -LiteralPath $destination).Hash) {
        $backup = Join-Path $directory 'LastLogin.before-wall-test.dat'
        if ([IO.File]::Exists($backup)) {
            $backup = Join-Path $directory 'LastLogin.previous-wall-test.dat'
        }
        [IO.File]::Replace($temporary, $destination, $backup)
    }
} finally {
    if ([IO.File]::Exists($temporary)) { [IO.File]::Delete($temporary) }
}
