@echo off
title GameKit 6: try the Intel chip
call C:\GameKit\0-settings.cmd
if not exist C:\GameKit\3d\intel_icd.json goto first
echo.
echo This has never run on a real chip. Save your work first: the PC may freeze.
echo Frozen? Hold the power button for ten seconds. PawOS then starts as before,
echo without the Intel driver. Run 1-get-ready again, so the processor draws, then 3-save-logs.
choice /c YN /m "Let the Intel chip draw"
if errorlevel 2 goto end
set PAWDRM_TRACE=1
set V=SOFTWARE\Khronos\Vulkan\Drivers
set V32=SOFTWARE\WOW6432Node\Khronos\Vulkan\Drivers
for %%n in (lvp amd) do reg delete HKLM\%V% /v C:\GameKit\3d\%%n_icd.json /f > nul 2>&1
reg delete HKLM\%V32% /v C:\GameKit\3d32\lvp_icd.json /f > nul 2>&1
reg add HKLM\%V% /v C:\GameKit\3d\intel_icd.json /t REG_DWORD /d 0 /f > nul
reg add HKLM\%V32% /v C:\GameKit\3d32\intel_icd.json /t REG_DWORD /d 0 /f > nul
cd /d C:\GameKit\3d
echo Plain Vulkan cube, 15 seconds ...
vkcube.exe 15 > %LOGS%\intel-vkcube.txt 2>&1
find "device:" %LOGS%\intel-vkcube.txt > nul
if errorlevel 1 goto nodriver
find "cube:" %LOGS%\intel-vkcube.txt
echo.
echo DirectX 11 cube, 15 seconds ...
d3d11cube.exe 15 > %LOGS%\intel-d3d11cube.txt 2>&1
find "cube:" %LOGS%\intel-d3d11cube.txt
echo.
echo DirectX 9 cube for older 32-bit games, 15 seconds ...
cd /d C:\GameKit\3d32
d3d9cube.exe 15 > %LOGS%\intel-d3d9cube.txt 2>&1
find "cube:" %LOGS%\intel-d3d9cube.txt
echo.
choice /c YN /m "Did all three cubes spin and look right"
if errorlevel 2 goto back
echo The Intel chip now draws your games. To go back to the processor, run 1-get-ready again.
echo After a restart of the PC, start the driver first: 1-start-intel in the folder paw-intel.
goto end
:nodriver
echo.
echo The Intel driver isn't running. Start it first, with 1-start-intel in the folder paw-intel, then come back.
call :processor
goto end
:back
call :processor
echo The processor draws again. Run 3-save-logs, the logs say what went wrong.
goto end
:first
echo Run 1-get-ready first.
:end
pause
exit /b
:processor
reg delete HKLM\%V% /v C:\GameKit\3d\intel_icd.json /f > nul 2>&1
reg delete HKLM\%V32% /v C:\GameKit\3d32\intel_icd.json /f > nul 2>&1
reg add HKLM\%V% /v C:\GameKit\3d\lvp_icd.json /t REG_DWORD /d 0 /f > nul
reg add HKLM\%V32% /v C:\GameKit\3d32\lvp_icd.json /t REG_DWORD /d 0 /f > nul
