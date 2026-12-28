@echo off
setlocal
cd /d C:\GXP || exit /b 2
set "OBS=C:\WINNT\system32\GXPOBS.EXE"
set "DEMO=/demo1"
if "%~1"=="/demo2" set "DEMO=/demo2"
if "%~1"=="/demo3" set "DEMO=/demo3"
GXPCTL.EXE start
set "START_RC=%ERRORLEVEL%"
%OBS% /rc:start=%START_RC%
if not "%START_RC%"=="0" goto finish
GXPDRAW.EXE --dll-dir "%CD%\RENDER" --only d3d7_hal --require-accel
%OBS% /rc:d3dframe=%ERRORLEVEL%
GXPDRAW.EXE --dll-dir "%CD%\RENDER" --only d3d8 --require-accel
%OBS% /rc:d8frame=%ERRORLEVEL%
GXPDRAW.EXE --dll-dir "%CD%\RENDER" --only d3d9 --require-accel
%OBS% /rc:d9frame=%ERRORLEVEL%
GXPFPS.EXE /trace
%OBS% /rc:bench=%ERRORLEVEL%
set "GXP_LAB_PLAY=1"
GXPGAME.EXE %DEMO%
%OBS% /rc:game=%ERRORLEVEL%
GXPCTL.EXE stop
%OBS% /rc:stop=%ERRORLEVEL%
:finish
%OBS% /rc:end=0
endlocal
