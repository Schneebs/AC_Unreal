@echo off
setlocal
set "engine=C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe"
set "project=%~dp0..\..\Unreal\ACUnreal.uproject"
set "appearance_export="
if /i "%~1"=="capture-appearance" set "appearance_export=-ACEExportAppearance=Reawakener"
for %%I in ("%~dp0..\..\Unreal\Saved\OneWallTest") do set "testroot=%%~fI"
if not exist "%engine%" (
  echo Unreal Engine 5.8 was not found at "%engine%".
  pause
  exit /b 1
)
echo Facility Hub wall, tables and Mosswart mask set
choice /c SE /t 5 /d S /m "Press S for stock 994 (default in 5 seconds) or E for the shared enhanced DATs"
if errorlevel 255 exit /b 1
if not errorlevel 1 exit /b 1
if errorlevel 2 (
  set "datdir=%testroot%\Facility-v2.building"
) else (
  set "datdir=%testroot%\Retail-994"
)
for %%F in (client_portal.dat client_highres.dat client_cell_1.dat client_local_English.dat) do (
  if not exist "%datdir%\%%F" (
    echo Missing test file "%datdir%\%%F".
    pause
    exit /b 1
  )
)
if not exist "%~dp0..\..\Unreal\Saved\Login\LastLogin.dat" (
  powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File "%~dp0Sync-WallTestLogin.ps1"
  if errorlevel 1 (
    echo Could not load the installed AC:Unreal login profile for this test.
    pause
    exit /b 1
  )
)
echo Shift+F6 toggles Enhanced Facility Hub in any Hub room. Shift+F9 restores the original Hub look.
echo Use Full dynamic lights, High shadows and turn Uniform dungeon lighting off. Shift+F5 toggles the left shoulder surface and Shift+F7 its shape.
echo Shift+F4 compares original DAT paint and the external HD mask on the same left shoulder sculpt.
echo Shift+F3 toggles the sculpted helmet and shoulders with their original DAT paint.
start "" "%engine%" "%project%" -game -ACEFacilityDat="%datdir%" -ACEFacilityShoulder %appearance_export%
