@echo off
rem The gentle start again, writing down every single step before it happens. Slower.
echo.
echo  The gentle start again. Every step is written down before it happens.
echo  This can take a few minutes.
echo  The picture should stay as it is. The chip only gets a small job.
echo  Frozen or black for more than six minutes? Hold the power button for
echo  ten seconds.
echo.
choice /c YN /m "Start it now"
if errorlevel 2 goto end
echo ---- 2-start-nvidia-step-by-step ---->> "%~dp0nvidia-log.txt"
"%~dp0careful.exe" lxnouveau "%~dp0lxnouveau.sys" "%~dp0nvidia-log.txt" "%~dp0lxwatch.sys" "firmware_class.path=HERE/firmware nouveau.modeset=2 nouveau.runpm=0 nouveau.debug=info,bios=debug,gsp=debug graft.steps=1" "graft.seconds=300" "%~dp0nvidia.exe 0 copy %~dp0nvidia-test.txt"
echo.
echo  What happened is in nvidia-log.txt and nvidia-test.txt in this folder.
:end
pause
