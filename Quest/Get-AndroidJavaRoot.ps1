# Default JDK for the UE Android builds. An explicit -JavaRoot takes precedence.
if ($env:JAVA_HOME) { return $env:JAVA_HOME }

$root = Join-Path $env:ProgramFiles 'Android/openjdk'
$installed = Get-ChildItem -LiteralPath $root -Directory -Filter 'jdk-21*' -ErrorAction SilentlyContinue |
    Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'bin/javac.exe') } |
    Sort-Object LastWriteTime -Descending |
    Select-Object -First 1
if (!$installed) { throw 'Install JDK 21 and set JAVA_HOME, or pass -JavaRoot to the build script.' }
return $installed.FullName
