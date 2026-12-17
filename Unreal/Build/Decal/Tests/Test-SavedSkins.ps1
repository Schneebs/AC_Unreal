#requires -Version 7
param(
    [Parameter(Mandatory)][string]$Tank,
    [Parameter(Mandatory)][string]$GoArrow,
    [Parameter(Mandatory)][string]$ViewService,
    [switch]$ReplayInGameView
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../../../TestOutput/Decal'))
$fixture = Join-Path $root ('SkinSettings-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $fixture | Out-Null
if (!('SkinFixtureDatabase' -as [type])) {
    Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class SkinFixtureDatabase {
    [DllImport("winsqlite3", CallingConvention=CallingConvention.Cdecl, CharSet=CharSet.Unicode)]
    static extern int sqlite3_open16(string path, out IntPtr db);
    [DllImport("winsqlite3", CallingConvention=CallingConvention.Cdecl)]
    static extern int sqlite3_exec(IntPtr db, string sql, IntPtr fn, IntPtr context, IntPtr error);
    [DllImport("winsqlite3", CallingConvention=CallingConvention.Cdecl)]
    static extern int sqlite3_close(IntPtr db);
    public static void Write(string path, string sql) {
        IntPtr db;
        int result = sqlite3_open16(path, out db);
        try {
            if (result == 0) result = sqlite3_exec(db,sql,IntPtr.Zero,IntPtr.Zero,IntPtr.Zero);
            if (result != 0) throw new InvalidOperationException("SQLite status " + result);
        } finally { if (db != IntPtr.Zero) sqlite3_close(db); }
    }
}
'@
}
function Read-Skin([string]$Plugin, [string]$Expected) {
    $encoded = Get-Content -LiteralPath (Join-Path $root ($Plugin + '-view.txt')) -Raw
    $frame = [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($encoded)) | ConvertFrom-Json
    $skin = $frame.skin | ConvertFrom-Json
    if ($skin.name -cne $Expected) { throw "$Plugin opened with '$($skin.name)', expected '$Expected'." }
    $skin
}
$db = Join-Path $fixture 'vvs.s3db'
$previousFolder = $env:AC_TEST_VVS_FOLDER
$previousLibrary = $env:AC_TEST_VVS_LIBRARY
try {
    $env:AC_TEST_VVS_FOLDER = $fixture
    $env:AC_TEST_VVS_LIBRARY = (Resolve-Path -LiteralPath $ViewService).Path
    [SkinFixtureDatabase]::Write($db,@'
CREATE TABLE StoredViewInfo(ViewKey TEXT PRIMARY KEY, IsCustomTheme INTEGER, ThemeID INTEGER, ThemeID2 TEXT);
INSERT INTO StoredViewInfo VALUES ('uTank2:uTank2',1,5,'Unavailable'),('GoArrow:GoArrow',0,3,'Decal');
'@)
    $probe = Join-Path $PSScriptRoot 'Test-OriginalPlugins.ps1'
    & $probe -Tank $Tank -GoArrow $GoArrow
    $null = Read-Skin 'GoArrow' 'Minimalist'
    $green = Read-Skin 'uTank2' 'Minimalist Green'
    $mark = $green.images.($green.fills.CheckBoxChecked[-1].image)
    $source = [IO.MemoryStream]::new([Convert]::FromBase64String($mark.pixels))
    $gzip = [IO.Compression.GZipStream]::new($source,[IO.Compression.CompressionMode]::Decompress)
    $reader = [IO.BinaryReader]::new($gzip)
    try {
        $colors = [Collections.Generic.HashSet[uint32]]::new()
        for ($i=0; $i -lt $mark.w*$mark.h; $i++) { $null=$colors.Add($reader.ReadUInt32()) }
        if (!$colors.Contains(0xFFFFFFFFu) -or !$colors.Contains(0xFF453307u)) {
            throw 'Minimalist Green needs both its white checkmark and its brown outline.'
        }
    } finally { $reader.Dispose(); $source.Dispose() }

    $image = [Drawing.Bitmap]::new(4,4)
    try {
        for ($x=0; $x -lt 4; $x++) {
            for ($y=0; $y -lt 4; $y++) {
                $ink = if ($x -eq $y) { [Drawing.Color]::DarkSlateGray } else { [Drawing.Color]::DarkGreen }
                $image.SetPixel($x,$y,$ink)
            }
        }
        $image.Save((Join-Path $fixture 'tile.png'), [Drawing.Imaging.ImageFormat]::Png)
    } finally { $image.Dispose() }
    @'
<vvstheme name="Forest Test">
  <element name="ViewBackground" type="filloption"><customimage value="tile.png" mode="tile"/></element>
  <element name="TitleFontColor" type="color" value="ffbbff99"/>
  <element name="TitleFontColor_Selected" type="color" value="ffbbff99"/>
</vvstheme>
'@ | Set-Content -LiteralPath (Join-Path $fixture 'nonmatching-filename.xml')
    [SkinFixtureDatabase]::Write($db,@'
UPDATE StoredViewInfo SET ThemeID2='Decal' WHERE ViewKey='uTank2:uTank2';
UPDATE StoredViewInfo SET IsCustomTheme=1,ThemeID2='Forest Test' WHERE ViewKey='GoArrow:GoArrow';
'@)
    $before = (Get-FileHash -LiteralPath $db).Hash
    & $probe -Tank $Tank -GoArrow $GoArrow -ReplayInGameView:$ReplayInGameView
    $custom = Read-Skin 'GoArrow' 'Forest Test'
    $stock = Read-Skin 'uTank2' 'Decal'
    $layer = $custom.fills.ViewBackground[0]
    if (!$layer.tile -or $custom.images.($layer.image).w -ne 4 -or !$stock.images.PSObject.Properties.Count) {
        throw 'Missing custom tiled image or local Decal skin resources.'
    }
    if ((Get-FileHash -LiteralPath $db).Hash -ne $before) { throw 'Opening the views changed the VVS settings database.' }
    Write-Host 'Verified inherited, numeric, named stock and external XML skins from the original plugin bars.'
} finally {
    $env:AC_TEST_VVS_FOLDER = $previousFolder
    $env:AC_TEST_VVS_LIBRARY = $previousLibrary
}
