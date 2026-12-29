@echo off
setlocal
if /i "%~1"=="generic" goto approved
if /i "%~1"=="j516c" goto approved
echo Use SMOKE generic or SMOKE j516c on a disposable offline guest.
exit /b 2
:approved
cd /d "%~dp0" || exit /b 2
set "OUT=%TEMP%\GXP-%RANDOM%"
mkdir "%OUT%" || exit /b 2
set "REPORT=%OUT%\RUN.TXT"
set "TRACE="
if /i "%~2"=="trace" set "TRACE=1"
set "GXP_INTERACTIVE="
if /i "%~3"=="interactive" if defined TRACE set "GXP_INTERACTIVE=1"
set "SERIAL="
if /i "%~2"=="serial" set "SERIAL=1"
echo [NTLAB] BEGIN %~1>"%REPORT%"
call :result begin 0
GXPBUS.EXE >>"%REPORT%" 2>&1
call :result bus %ERRORLEVEL%
GXPPNP.EXE >>"%REPORT%" 2>&1
call :result pnp %ERRORLEVEL%
GXPDISP.EXE status >>"%REPORT%" 2>&1
call :result display %ERRORLEVEL%
if not defined TRACE goto checknet
if not defined GXP_INTERACTIVE goto checknet
GXPWIFI.EXE /traytest >>"%REPORT%" 2>&1
call :result tray %ERRORLEVEL%
GXPDISP.EXE exercise /out:"%OUT%\MODE.TXT" >>"%REPORT%" 2>&1
set "MODE_RC=%ERRORLEVEL%"
call :result mode %MODE_RC%
if "%MODE_RC%"=="0" call :resolution
:checknet
rem The service can run while the DHCP client is still starting.
if not defined TRACE call :network
GXPCTL.EXE probe >>"%REPORT%" 2>&1
set "PROBE=%ERRORLEVEL%"
call :result probe %PROBE%
if /i "%~1"=="generic" goto generic
if not "%PROBE%"=="0" goto abort
GXPCTL.EXE start >>"%REPORT%" 2>&1
set "START_RC=%ERRORLEVEL%"
call :result start %START_RC%
if not "%START_RC%"=="0" goto abort
if not exist GXPPANEL.EXE goto inputs
GXPPANEL.EXE /probe >>"%REPORT%" 2>&1
set "PANEL_RC=%ERRORLEVEL%"
call :result panel %PANEL_RC%
if not defined TRACE goto inputs
if not "%PANEL_RC%"=="0" goto inputs
GXPPANEL.EXE /test >>"%REPORT%" 2>&1
call :result level %ERRORLEVEL%
:inputs
GXPSMC.EXE --cli --polls 4 --interval 1000 >>"%REPORT%" 2>&1
call :result smc %ERRORLEVEL%
GXPINPUT.EXE /probe "/out:%OUT%\INPUT.TXT"
call :result input %ERRORLEVEL%
if exist "%OUT%\INPUT.TXT" type "%OUT%\INPUT.TXT">>"%REPORT%"
if not exist RENDER\GXPGPU.EXE goto close
RENDER\GXPGPU.EXE /render >>"%REPORT%" 2>&1
set "GPU=%ERRORLEVEL%"
call :result gpu %GPU%
if not "%GPU%"=="0" goto close
RENDER\GXPGLCHK.EXE /hw >>"%REPORT%" 2>&1
call :result gl %ERRORLEVEL%
RENDER\GXPDDCHK.EXE /hw >>"%REPORT%" 2>&1
call :result dd %ERRORLEVEL%
if defined TRACE goto readback
GXPDRAW.EXE --dll-dir "%CD%\RENDER" --require-accel >>"%REPORT%" 2>&1
call :result draw %ERRORLEVEL%
goto close
:readback
rem Require acceleration per API. One working converter must not mask another.
GXPDRAW.EXE --dll-dir "%CD%\RENDER" --only gl --require-accel >>"%REPORT%" 2>&1
call :result glframe %ERRORLEVEL%
GXPDRAW.EXE --dll-dir "%CD%\RENDER" --only ddraw --require-accel --out "%OUT%\DD.TXT" >>"%REPORT%" 2>&1
set "DD_RC=%ERRORLEVEL%"
if "%DD_RC%"=="1" call :ddreason
call :result ddframe %DD_RC%
GXPDRAW.EXE --dll-dir "%CD%\RENDER" --only d3d7_hal --require-accel >>"%REPORT%" 2>&1
call :fenced d3dframe %ERRORLEVEL%
if exist RENDER\D3D8.DLL call :direct3d d3d8 d8frame
if exist RENDER\D3D9.DLL call :direct3d d3d9 d9frame
if not defined GXP_INTERACTIVE goto close
if not defined GXP_BENCH goto game
GXPFPS.EXE /trace >>"%REPORT%" 2>&1
call :fenced bench %ERRORLEVEL%
:game
if /i not "%~4"=="glquake" goto touch
set "DEMO=/demo1"
if /i "%~5"=="/demo2" set "DEMO=/demo2"
if /i "%~5"=="/demo3" set "DEMO=/demo3"
GXPGAME.EXE %DEMO% >>"%REPORT%" 2>&1
call :fenced game %ERRORLEVEL%
:touch
if not defined GXP_GESTURES goto close
call :fenced touchready 0
GXPINPUT.EXE /observe:90 "/out:%OUT%\OBS.TXT"
set "OBS_RC=%ERRORLEVEL%"
if not exist "%OUT%\OBS.TXT" goto touchdone
findstr /X /L /C:"MOTION=1" "%OUT%\OBS.TXT" >NUL && call :result motion 1
findstr /X /L /C:"SECONDARY_CLICK=1" "%OUT%\OBS.TXT" >NUL && call :result secondary 1
findstr /X /L /C:"WHEEL_GESTURE=1" "%OUT%\OBS.TXT" >NUL && call :result wheel 1
findstr /X /L /C:"TAB=1" "%OUT%\OBS.TXT" >NUL && call :result tab 1
:touchdone
call :result gestures %OBS_RC%
:close
GXPCTL.EXE stop >>"%REPORT%" 2>&1
call :result stop %ERRORLEVEL%
goto end
:generic
if not "%PROBE%"=="3" goto abort
GXPCTL.EXE probe >>"%REPORT%" 2>&1
set "REPEAT=%ERRORLEVEL%"
call :result repeat %REPEAT%
if not "%REPEAT%"=="3" goto abort
GXPDRAW.EXE >>"%REPORT%" 2>&1
call :result stock %ERRORLEVEL%
goto end
:abort
echo [NTLAB] ABORT>>"%REPORT%"
if defined SERIAL echo [NTLAB] ABORT>COM1
call :result abort 1
:end
if defined TRACE call :network
call :result end 0
echo [NTLAB] END>>"%REPORT%"
if defined SERIAL echo [NTLAB] END>COM1
type "%REPORT%"
echo Local report saved to "%REPORT%"
endlocal
exit /b 0

:resolution
set "RES=0"
findstr /X /L /C:"LIVE_BPP=32" "%OUT%\MODE.TXT" >NUL || goto resdone
call :matchmode 1728 1117 1
call :matchmode 1920 1200 2
call :matchmode 1920 1080 3
call :matchmode 1680 1050 4
call :matchmode 1600 900 5
call :matchmode 1440 900 6
call :matchmode 1280 1024 7
call :matchmode 1280 800 8
call :matchmode 1024 768 9
:resdone
call :result resolution %RES%
exit /b 0

:matchmode
if not "%RES%"=="0" exit /b 0
findstr /X /L /C:"LIVE_W=%1" "%OUT%\MODE.TXT" >NUL || exit /b 0
findstr /X /L /C:"LIVE_H=%2" "%OUT%\MODE.TXT" >NUL && set "RES=%3"
exit /b 0

:direct3d
set "DETAIL=%OUT%\%1.TXT"
GXPDRAW.EXE --dll-dir "%CD%\RENDER" --only %1 --require-accel --out "%DETAIL%" >>"%REPORT%" 2>&1
set "DRAW_RC=%ERRORLEVEL%"
if "%DRAW_RC%"=="0" (
  findstr /X /L /C:"module_origin=app_local" "%DETAIL%" >NUL || set "DRAW_RC=30"
  rem The fixed-function scene alone also returns zero. Require all three
  rem shader results from this API before flushing its completion marker.
  findstr /X /L /C:"checks_passed=16" "%DETAIL%" >NUL || set "DRAW_RC=39"
  findstr /B /L /C:"probe.ps1_diffuse=" "%DETAIL%" >NUL || set "DRAW_RC=40"
  findstr /B /L /C:"probe.ps1_texture=" "%DETAIL%" >NUL || set "DRAW_RC=41"
  findstr /B /L /C:"probe.ps1_modulate=" "%DETAIL%" >NUL || set "DRAW_RC=42"
)
if "%DRAW_RC%"=="1" call :reason
call :fenced %2 %DRAW_RC%
exit /b 0

:reason
findstr /B /L /C:"reason=ps1_" "%DETAIL%" >NUL && set "DRAW_RC=43"
findstr /X /L /C:"status=fail_pixels" "%DETAIL%" >NUL && set "DRAW_RC=12"
findstr /X /L /C:"reason=app_local_load_failed" "%DETAIL%" >NUL && set "DRAW_RC=31"
findstr /X /L /C:"reason=seh_exception" "%DETAIL%" >NUL && set "DRAW_RC=32"
findstr /X /L /C:"reason=no_hal_device" /C:"reason=no_hal_null_ref" "%DETAIL%" >NUL && set "DRAW_RC=33"
findstr /X /L /C:"reason=readback_failed" "%DETAIL%" >NUL && set "DRAW_RC=34"
findstr /X /L /C:"reason=create_texture_failed" /C:"reason=set_texture_failed" "%DETAIL%" >NUL && set "DRAW_RC=35"
findstr /X /L /C:"reason=begin_scene_failed" /C:"reason=end_scene_failed" "%DETAIL%" >NUL && set "DRAW_RC=36"
findstr /X /L /C:"reason=draw_tex_failed" /C:"reason=draw_tri_failed" /C:"reason=draw_grad_failed" "%DETAIL%" >NUL && set "DRAW_RC=37"
findstr /X /L /C:"reason=draw_depth_failed" /C:"reason=draw_blend_failed" /C:"reason=draw_alphatest_failed" "%DETAIL%" >NUL && set "DRAW_RC=38"
exit /b 0

:fenced
if not "%2"=="0" goto result
if defined GXP_INTERACTIVE (
  C:\WINNT\system32\GXPOBS.EXE /done:%1
) else (
  if not exist C:\WINNT\system32\GXPDESK.EXE goto result
  C:\WINNT\system32\GXPDESK.EXE /done:%1
)
if errorlevel 1 (call :result %1 99) else echo [NTLAB] %1=0 >>"%REPORT%"
exit /b 0

:result
if defined TRACE >"%OUT%\%1.STA" echo GXPN5V1 %1=%2
echo [NTLAB] %1=%2 >>"%REPORT%"
if defined SERIAL echo [NTLAB] %1=%2 >COM1
exit /b 0

:network
GXPNET.EXE /target:pcnet >"%OUT%\NET.TXT" 2>&1
set "NET_RC=%ERRORLEVEL%"
type "%OUT%\NET.TXT">>"%REPORT%"
if not "%NET_RC%"=="1" goto netresult
if not defined TRACE goto netresult
findstr /X /L /C:"REASON=NO_VALID_IPV4_ADDRESS" "%OUT%\NET.TXT" >NUL && set "NET_RC=10"
findstr /X /L /C:"REASON=DHCP_APIPA_FALLBACK" "%OUT%\NET.TXT" >NUL && set "NET_RC=11"
findstr /X /L /C:"REASON=ADAPTER_NOT_STARTED" "%OUT%\NET.TXT" >NUL && set "NET_RC=12"
findstr /X /L /C:"REASON=TCPIP_NOT_BOUND_TO_ADAPTER" "%OUT%\NET.TXT" >NUL && set "NET_RC=13"
findstr /X /L /C:"REASON=LINK_DOWN" "%OUT%\NET.TXT" >NUL && set "NET_RC=14"
:netresult
call :result network %NET_RC%
exit /b 0

:ddreason
rem Preserve failure. Map fixed diagnostics to numeric codes without sending a report.
findstr /X /L /C:"status=pass_converter_sw" "%OUT%\DD.TXT" >NUL && set "DD_RC=10"
findstr /X /L /C:"status=pass_software" "%OUT%\DD.TXT" >NUL && set "DD_RC=11"
findstr /X /L /C:"status=fail_pixels" "%OUT%\DD.TXT" >NUL && set "DD_RC=12"
findstr /X /L /C:"reason=ddraw_create_failed" "%OUT%\DD.TXT" >NUL && set "DD_RC=13"
findstr /X /L /C:"reason=set_coop_failed" "%OUT%\DD.TXT" >NUL && set "DD_RC=14"
findstr /X /L /C:"reason=create_surface_failed" "%OUT%\DD.TXT" >NUL && set "DD_RC=15"
findstr /X /L /C:"reason=create_src_surface_failed" "%OUT%\DD.TXT" >NUL && set "DD_RC=16"
findstr /X /L /C:"reason=get_pixel_format_failed" "%OUT%\DD.TXT" >NUL && set "DD_RC=17"
findstr /X /L /C:"reason=unsupported_bpp" "%OUT%\DD.TXT" >NUL && set "DD_RC=18"
findstr /X /L /C:"reason=lock_src_failed" "%OUT%\DD.TXT" >NUL && set "DD_RC=19"
findstr /X /L /C:"reason=blt_fill_bg_failed" "%OUT%\DD.TXT" >NUL && set "DD_RC=20"
findstr /X /L /C:"reason=blt_fill_rect_failed" "%OUT%\DD.TXT" >NUL && set "DD_RC=21"
findstr /X /L /C:"reason=blt_copy_failed" "%OUT%\DD.TXT" >NUL && set "DD_RC=22"
findstr /X /L /C:"reason=blt_fill_ckey_bg_failed" "%OUT%\DD.TXT" >NUL && set "DD_RC=23"
findstr /X /L /C:"reason=set_colorkey_failed" "%OUT%\DD.TXT" >NUL && set "DD_RC=24"
findstr /X /L /C:"reason=blt_colorkey_failed" "%OUT%\DD.TXT" >NUL && set "DD_RC=25"
findstr /X /L /C:"reason=blt_stretch_failed" "%OUT%\DD.TXT" >NUL && set "DD_RC=26"
findstr /X /L /C:"reason=lock_readback_failed" "%OUT%\DD.TXT" >NUL && set "DD_RC=27"
findstr /X /L /C:"reason=decode_surface_failed" "%OUT%\DD.TXT" >NUL && set "DD_RC=28"
exit /b 0
