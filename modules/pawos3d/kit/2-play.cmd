@echo off
title GameKit 2: play
call C:\GameKit\0-settings.cmd
if not exist C:\GameKit\play.exe goto first
C:\GameKit\play.exe %1
goto end
:first
echo Run 1-get-ready first.
:end
pause
