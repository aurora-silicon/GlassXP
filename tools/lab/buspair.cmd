@echo off
rem SPDX-License-Identifier: MIT
rem Offline XP x64 lab only. Keep PCI reports on the disposable guest.
setlocal
cd /d C:\GXP || exit /b 1
set "PATH=%SystemRoot%\system32"
set "rc=1"
GXPBUS64.EXE >NATIVE.TXT 2>&1 || goto done
set "rc=2"
GXPBUS.EXE >WOW64.TXT 2>&1 || goto done
set "rc=3"
findstr /l /x /c:"OS major=5 minor=2 build=3790 sp=2.0 prod=WORKSTATION" NATIVE.TXT >nul || goto done
findstr /l /x /c:"ARCH native=amd64 proc=amd64 wow64=0" NATIVE.TXT >nul || goto done
set "rc=4"
findstr /l /x /c:"ARCH native=amd64 proc=x86 wow64=1" WOW64.TXT >nul || goto done
set "rc=5"
findstr /l /x /c:"Enumeration complete" NATIVE.TXT >nul || goto done
findstr /v /b /l /c:"ARCH " NATIVE.TXT >NATIVE.CMP || goto done
findstr /v /b /l /c:"ARCH " WOW64.TXT >WOW64.CMP || goto done
fc /b NATIVE.CMP WOW64.CMP >nul || goto done
set "rc=0"
:done
>BUS.STA echo GXPN5V1 bus=%rc%
exit /b %rc%
