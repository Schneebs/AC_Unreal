@echo off
setlocal
set "mod=%~dp0..\..\Unreal\Saved\OneWallTest\Retail-994\TT\FacilityWall\mod.ini"
if not exist "%mod%" (
  echo The Facility Hub retail test pack could not be found.
  pause
  exit /b 1
)
set "enabled=1"
if /i "%~1"=="enhanced" goto save
if /i "%~1"=="stock" goto stock
choice /c ES /m "Press E for the marked wall and oak table or S for stock"
if errorlevel 255 exit /b 1
if errorlevel 2 goto stock
if errorlevel 1 goto save
exit /b 1
:stock
set "enabled=0"
:save
(
  echo [Mod]
  echo Name=Facility Hub wall and oak table test
  echo Enabled=%enabled%
) > "%mod%"
if errorlevel 1 exit /b 1
echo The selected wall and table art will appear on the next launch of Retail-994.
if "%~1"=="" pause
