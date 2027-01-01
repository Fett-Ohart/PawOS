@echo off
title paw-intel 2: cubes
set LOG=%~dp0intel-cubes.txt
set VK_LOADER_DEBUG=error,warn
set PAWDRM_TRACE=1
set DXVK_LOG_PATH=none
set DXVK_LOG_LEVEL=info
set DXVK_HUD=fps,devinfo
set MESA_SHADER_CACHE_DIR=%TEMP%
echo.
echo  Three spinning cubes, 15 seconds each, drawn by the Intel chip:
echo  Vulkan, DirectX 11, and DirectX 9 the way older 32-bit games use it.
echo  The first picture of each can take a while. Please look at the colors,
echo  and at the speed in the window's title or its upper left corner.
echo.
reg add HKLM\SOFTWARE\Khronos\Vulkan\Drivers /v "%~dp03d\intel_icd.json" /t REG_DWORD /d 0 /f > nul
reg add HKLM\SOFTWARE\WOW6432Node\Khronos\Vulkan\Drivers /v "%~dp03d32\intel_icd.json" /t REG_DWORD /d 0 /f > nul
echo ---- 2-cubes ---->> "%LOG%"
cd /d "%~dp03d"
echo  1 of 3: Vulkan
vkcube.exe 15 >> "%LOG%" 2>&1
echo  2 of 3: DirectX 11
d3d11cube.exe 15 >> "%LOG%" 2>&1
cd /d "%~dp03d32"
echo  3 of 3: DirectX 9
d3d9cube.exe 15 >> "%LOG%" 2>&1
cd /d "%~dp0"
echo.
find "device:" "%LOG%"
find "cube:" "%LOG%"
echo.
choice /c YN /m "Did all three cubes spin and look right"
if errorlevel 2 (echo Answer: no>> "%LOG%") else echo Answer: yes>> "%LOG%"
echo.
echo  Done. Please send intel-log.txt and intel-cubes.txt from this folder,
echo  and a photo of a cube if one looked odd.
pause
