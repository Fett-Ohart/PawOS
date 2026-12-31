@echo off
net stop PawUpdate
set p=%SystemRoot%\system32
if exist %p%\pawupdate.old del %p%\pawupdate.old
ren %p%\pawupdate.exe pawupdate.old
copy %~dp0pawupdate.exe %p%\pawupdate.exe
fc /b %~dp0pawupdate.exe %p%\pawupdate.exe >nul
if errorlevel 1 (del %p%\pawupdate.exe & ren %p%\pawupdate.old pawupdate.exe & dbgprint KEY failed) else (del %p%\pawupdate.old & dbgprint KEY in place)
net start PawUpdate
