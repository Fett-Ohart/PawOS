@echo off
title GameKit 1: get ready
echo Copying the 3D parts to C:\GameKit (about 250 MB) ...
if exist C:\GameKit\3d rd /s /q C:\GameKit\3d
if not exist C:\GameKit md C:\GameKit
xcopy "%~dp0*.*" C:\GameKit\ /E /I /Y /Q
if not exist C:\GameKit\3d\d3d11.dll goto bad
call C:\GameKit\0-settings.cmd
reg delete HKLM\SOFTWARE\Khronos\Vulkan\Drivers /v C:\GameKit\3d\amd_icd.json /f > nul 2>&1
reg add HKLM\SOFTWARE\Khronos\Vulkan\Drivers /v C:\GameKit\3d\lvp_icd.json /t REG_DWORD /d 0 /f > nul
echo.
echo Checking the parts games need ...
cd /d C:\GameKit\runtime
rtcheck.exe > %LOGS%\rtcheck.txt 2>&1
type %LOGS%\rtcheck.txt | find "wrong"
echo.
echo Now a spinning cube with DirectX 11 for 20 seconds. The first picture takes a moment.
cd /d C:\GameKit\3d
d3d11cube.exe 20 > %LOGS%\cube.txt 2>&1
type %LOGS%\cube.txt
echo.
echo Did you see the cube? Then the 3D part works. Go on with Steam.
pause
exit /b
:bad
echo The copy did not work. Is drive C full?
pause
