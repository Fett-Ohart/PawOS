@echo off
rem The gentle first start. Nothing here starts by itself.
echo.
echo  This starts the open NVIDIA driver from Linux on this PC, the gentle way.
echo  The picture should stay as it is. The chip only gets a small job.
echo  Frozen or black for more than four minutes? Hold the power button for
echo  ten seconds.
echo.
choice /c YN /m "Start it now"
if errorlevel 2 goto end
echo ---- 1-start-nvidia ---->> "%~dp0nvidia-log.txt"
"%~dp0careful.exe" lxnouveau "%~dp0lxnouveau.sys" "%~dp0nvidia-log.txt" "%~dp0lxwatch.sys" "firmware_class.path=HERE/firmware nouveau.modeset=2 nouveau.runpm=0 nouveau.debug=info,bios=debug,gsp=debug" "graft.seconds=180" "%~dp0nvidia.exe 0 copy %~dp0nvidia-test.txt"
echo.
echo  What happened is in nvidia-log.txt and nvidia-test.txt in this folder.
:end
pause
