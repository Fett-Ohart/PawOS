@echo off
title Newer NVIDIA driver
set TO=%SystemDrive%\PawGrafts\nvidia
echo.
echo  This puts a newer NVIDIA driver into %TO%.
echo  It repairs a rare mix-up that could stop 3D programs for no reason.
echo  It has only run on our pretend card so far. The one you have now is
echo  kept beside it as lxnouveau-before.sys.
echo.
if not exist "%TO%\lxnouveau.sys" goto none
choice /c YN /m "Put it in now"
if errorlevel 2 goto end
if not exist "%TO%\lxnouveau-before.sys" copy /y "%TO%\lxnouveau.sys" "%TO%\lxnouveau-before.sys" > nul
copy /y "%~dp0PawCubes\driver\lxnouveau.sys" "%TO%\lxnouveau.sys" > nul
if errorlevel 1 goto bad
echo.
echo  Done. Please restart PawOS. Then double-click "NVIDIA cubes" again.
goto end
:bad
echo.
echo  That didn't work. The driver you had is still there.
goto end
:none
echo  There's no NVIDIA graft on this PawOS yet. Open PawGrafts on the stick and
echo  double-click "Put on installed PawOS" first.
:end
echo.
pause
