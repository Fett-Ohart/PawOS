@rem Used by the other files. The kit lives in C:\GameKit after step 1.
set KIT=C:\GameKit
set LOGS=C:\GameKit\logs
if not exist %LOGS% md %LOGS%
rem DirectX goes through DXVK to Vulkan, and the processor draws it (lavapipe)
set DXVK_HUD=fps,frametimes,devinfo
set DXVK_LOG_PATH=C:\GameKit\logs
set VK_LOADER_DEBUG=error,warn
