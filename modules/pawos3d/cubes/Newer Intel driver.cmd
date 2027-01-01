@echo off
title Newer Intel driver
set TO=%SystemDrive%\PawGrafts\intel
echo.
echo  This puts a newer Intel driver into %TO%.
echo  It repairs a rare mix-up that could stop 3D programs for no reason.
echo  It has only run on our pretend laptop so far. The one you have now is
echo  kept beside it as lxi915-before.sys.
echo.
if not exist "%TO%\lxi915.sys" goto none
choice /c YN /m "Put it in now"
if errorlevel 2 goto end
if not exist "%TO%\lxi915-before.sys" copy /y "%TO%\lxi915.sys" "%TO%\lxi915-before.sys" > nul
copy /y "%~dp0PawCubes\driver\lxi915.sys" "%TO%\lxi915.sys" > nul
if errorlevel 1 goto bad
echo.
echo  Done. Please restart PawOS. Then double-click "Intel cubes" again.
goto end
:bad
echo.
echo  That didn't work. The driver you had is still there.
goto end
:none
echo  There's no Intel graft on this PawOS yet. Open PawGrafts on the stick and
echo  double-click "Put on installed PawOS" first.
:end
echo.
pause
