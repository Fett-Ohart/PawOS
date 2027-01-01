@echo off
title paw-intel 3
echo.
echo  The same start as number 1, but it writes down much more. Slower.
echo  The picture should stay as it is, maybe with a short flicker.
echo  If the picture stands still: press Caps Lock twice, wait one minute (the
echo  log goes on writing), then hold the power button for
echo  ten seconds. Nothing is changed for good, the next start is as before.
echo.
choice /c YN /m "Start it now"
if errorlevel 2 goto end
echo ---- 3-start-intel-talkative ---->> "%~dp0intel-log.txt"
"%~dp0careful.exe" lxi915 "%~dp0lxi915.sys" "%~dp0intel-log.txt" "%~dp0lxwatch.sys" "graft.picture=0 enable_fbc=0 enable_psr=0 enable_panel_replay=0 drm.debug=0x1e graft.talkative=1"
echo.
echo  If it said "runs" without an error, go on with 2-cubes.
echo  If not, intel-log.txt in this folder says how far it got.
:end
pause
