param([Parameter(Mandatory)][string]$AndroidSdkRoot)

$buildTools = Join-Path $AndroidSdkRoot 'build-tools'
$revision = Get-ChildItem -LiteralPath $buildTools -Directory -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -match '^\d+\.\d+\.\d+$' -and (Test-Path -LiteralPath (Join-Path $_.FullName 'aapt.exe') -PathType Leaf) } |
    Sort-Object { [version]$_.Name } -Descending |
    Select-Object -First 1
if (!$revision) { throw "Install Android SDK Build-Tools in $buildTools to verify the APK." }
Join-Path $revision.FullName 'aapt.exe'
