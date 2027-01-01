@echo off
title GameKit 3: save the logs
call C:\GameKit\0-settings.cmd
set OUT=%~dp0logs-for-claude
if not exist "%OUT%" md "%OUT%"
ver > %LOGS%\pc.txt
set PROCESSOR >> %LOGS%\pc.txt
C:\GameKit\runtime\avxcheck.exe >> %LOGS%\pc.txt 2>&1
tasklist > %LOGS%\programs.txt 2>&1
ipconfig /all > %LOGS%\network.txt 2>&1
xcopy %LOGS% "%OUT%\kit\" /E /I /Y /Q
for %%d in (C D E F G H) do for %%s in ("Program Files (x86)\Steam" "Program Files\Steam" "Steam") do if exist "%%d:\%%~s\logs" xcopy "%%d:\%%~s\logs" "%OUT%\steam-logs\" /E /I /Y /Q
for %%f in ("%~dp0..\paw-amd\amd-log.txt" "%~dp0..\paw-intel\intel-log.txt" "%~d0\pawos.log" C:\pawos.log C:\debug.log "%SystemRoot%\debug.log" C:\freeldr.log) do if exist "%%~f" copy /y "%%~f" "%OUT%\" > nul
echo.
echo Done: %OUT%
echo Zip that folder and drop it in the chat. It holds your Steam account number and this PC's name, so don't post it in public.
pause
