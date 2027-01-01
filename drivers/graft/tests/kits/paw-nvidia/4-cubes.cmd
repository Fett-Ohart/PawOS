@echo off
title paw-nvidia 4: cubes
set LOG=%~dp0nvidia-cubes.txt
set VK_LOADER_DEBUG=error,warn
set PAWDRM_TRACE=1
set DXVK_LOG_PATH=none
set DXVK_LOG_LEVEL=info
set DXVK_HUD=fps,devinfo
set MESA_SHADER_CACHE_DIR=%TEMP%
echo.
echo  Three spinning cubes, 15 seconds each, drawn by the NVIDIA chip:
echo  Vulkan, DirectX 11, and DirectX 9 the way older 32-bit games use it.
echo  First do 1-start-nvidia, without a restart after it.
echo  The first picture of each can take a while. Please look at the colors,
echo  and at the speed in the window's title or its upper left corner.
echo.
choice /c YN /m "Start them now"
if errorlevel 2 goto end
reg add HKLM\SOFTWARE\Khronos\Vulkan\Drivers /v "%~dp03d\nouveau_icd.json" /t REG_DWORD /d 0 /f > nul
reg add HKLM\SOFTWARE\WOW6432Node\Khronos\Vulkan\Drivers /v "%~dp03d32\nouveau_icd.json" /t REG_DWORD /d 0 /f > nul
echo ---- 4-cubes ---->> "%LOG%"
cd /d "%~dp03d"
echo  1 of 3: Vulkan
vkcube.exe 15 >> "%LOG%" 2>&1
echo  2 of 3: DirectX 11
d3d11cube.exe 15 >> "%LOG%" 2>&1
cd /d "%~dp03d32"
echo  3 of 3: DirectX 9
d3d9cube.exe 15 >> "%LOG%" 2>&1
cd /d "%~dp0"
reg delete HKLM\SOFTWARE\Khronos\Vulkan\Drivers /v "%~dp03d\nouveau_icd.json" /f > nul
reg delete HKLM\SOFTWARE\WOW6432Node\Khronos\Vulkan\Drivers /v "%~dp03d32\nouveau_icd.json" /f > nul
echo.
find "device:" "%LOG%"
find "cube:" "%LOG%"
echo.
choice /c YN /m "Did all three cubes spin and look right"
if errorlevel 2 (echo Answer: no>> "%LOG%") else echo Answer: yes>> "%LOG%"
echo.
echo  Done. Please send nvidia-log.txt, nvidia-test.txt and nvidia-cubes.txt
echo  from this folder, and a photo of a cube if one looked odd.
:end
pause
