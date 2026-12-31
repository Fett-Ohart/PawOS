@rem Used by the other files. The kit lives in C:\PawKit after step 1.
set KIT=C:\PawKit
set LOGS=C:\PawKit\logs
if not exist %LOGS% md %LOGS%
rem DirectX goes through DXVK to Vulkan, and the processor draws it (lavapipe)
set DXVK_HUD=fps,frametimes,devinfo
set DXVK_LOG_PATH=C:\PawKit\logs
set VK_LOADER_DEBUG=error,warn
