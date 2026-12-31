@echo off
title GameKit 4: try the AMD chip
call C:\GameKit\0-settings.cmd
if not exist C:\GameKit\3d\amd_icd.json goto first
C:\GameKit\3d\amdcheck.exe > %LOGS%\amd-check.txt 2>&1
type %LOGS%\amd-check.txt
find "AMD chip ready" %LOGS%\amd-check.txt > nul
if errorlevel 1 goto nodriver
echo.
echo This has never run on a real chip. Save your work first: the PC may freeze.
echo Frozen? Hold the power button for ten seconds. PawOS then starts as before,
echo without the AMD driver. Run 1-get-ready again, so the processor draws, then 3-save-logs.
choice /c YN /m "Let the AMD chip draw"
if errorlevel 2 goto end
set RADV_DEBUG=startup,hang,nocache
set PAWDRM_TRACE=1
reg delete HKLM\SOFTWARE\Khronos\Vulkan\Drivers /v C:\GameKit\3d\lvp_icd.json /f > nul 2>&1
reg add HKLM\SOFTWARE\Khronos\Vulkan\Drivers /v C:\GameKit\3d\amd_icd.json /t REG_DWORD /d 0 /f > nul
cd /d C:\GameKit\3d
echo Plain Vulkan cube, 15 seconds ...
vkcube.exe 15 > %LOGS%\amd-vkcube.txt 2>&1
find "cube" %LOGS%\amd-vkcube.txt
echo.
echo DirectX 11 cube, 15 seconds ...
d3d11cube.exe 15 > %LOGS%\amd-d3d11cube.txt 2>&1
find "cube" %LOGS%\amd-d3d11cube.txt
echo.
choice /c YN /m "Did both cubes spin and look right"
if errorlevel 2 goto back
echo The AMD chip now draws your games. To go back to the processor, run 1-get-ready again.
goto end
:back
reg delete HKLM\SOFTWARE\Khronos\Vulkan\Drivers /v C:\GameKit\3d\amd_icd.json /f > nul 2>&1
reg add HKLM\SOFTWARE\Khronos\Vulkan\Drivers /v C:\GameKit\3d\lvp_icd.json /t REG_DWORD /d 0 /f > nul
echo The processor draws again. Run 3-save-logs, the logs say what went wrong.
goto end
:nodriver
echo.
echo The AMD driver isn't running. Start it first, with start-amd in the folder paw-amd, then come back.
goto end
:first
echo Run 1-get-ready first.
:end
pause
