@echo off
title GameKit 1: get ready
rem On the live stick the kit already lies in C:\GameKit: never empty it then
if /i "%~dp0"=="C:\GameKit\" goto here
echo Copying the 3D parts to C:\GameKit (about 620 MB) ...
for %%d in (3d 3d32 runtime runtime32) do if exist C:\GameKit\%%d rd /s /q C:\GameKit\%%d > nul 2>&1
for %%d in (3d 3d32) do if exist C:\GameKit\%%d\vulkan-1.dll goto used
if not exist C:\GameKit md C:\GameKit
xcopy "%~dp0*.*" C:\GameKit\ /E /I /Y /Q
if not exist C:\GameKit\3d\d3d11.dll goto bad
:here
if not exist C:\GameKit\3d\d3d11.dll goto bad
call C:\GameKit\0-settings.cmd
reg delete HKLM\SOFTWARE\Khronos\Vulkan\Drivers /v C:\GameKit\3d\amd_icd.json /f > nul 2>&1
reg delete HKLM\SOFTWARE\Khronos\Vulkan\Drivers /v C:\GameKit\3d\intel_icd.json /f > nul 2>&1
reg delete HKLM\SOFTWARE\WOW6432Node\Khronos\Vulkan\Drivers /v C:\GameKit\3d32\intel_icd.json /f > nul 2>&1
reg add HKLM\SOFTWARE\Khronos\Vulkan\Drivers /v C:\GameKit\3d\lvp_icd.json /t REG_DWORD /d 0 /f > nul
reg add HKLM\SOFTWARE\WOW6432Node\Khronos\Vulkan\Drivers /v C:\GameKit\3d32\lvp_icd.json /t REG_DWORD /d 0 /f > nul
echo.
echo Checking the parts games need ...
cd /d C:\GameKit\runtime
rtcheck.exe > %LOGS%\rtcheck.txt 2>&1
type %LOGS%\rtcheck.txt | find "wrong"
echo.
echo Now a spinning cube with DirectX 11 for 20 seconds. The first picture takes a moment.
cd /d C:\GameKit\3d
d3d11cube.exe 20 > %LOGS%\cube.txt 2>&1
type %LOGS%\cube.txt | find "cube:"
echo.
echo And one with DirectX 9, as older 32-bit games use it, for 15 seconds.
cd /d C:\GameKit\3d32
d3d9cube.exe 15 > %LOGS%\cube9.txt 2>&1
type %LOGS%\cube9.txt | find "cube:"
echo.
echo Did you see both cubes? Then the 3D part works. Go on with Steam.
pause
exit /b
:used
echo A game or a cube still uses the kit. Close it, or restart the PC, and start this again.
pause
exit /b
:bad
echo The copy did not work. Is drive C full?
pause
