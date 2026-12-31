@echo off
title GameKit 2: play
call C:\GameKit\0-settings.cmd
set GAME=
if not "%~1"=="" set GAME=%~1
if defined GAME goto found
for %%d in (C D E F G H) do for %%s in ("Program Files (x86)\Steam" "Program Files\Steam" "Steam" "SteamLibrary" "Games\Steam") do for %%g in ("The Witcher 3" "The Witcher 3 Wild Hunt") do if exist "%%d:\%%~s\steamapps\common\%%~g\bin\x64\witcher3.exe" set GAME=%%d:\%%~s\steamapps\common\%%~g\bin\x64\witcher3.exe
if defined GAME goto found
echo I can't find The Witcher 3. Drag witcher3.exe (in the game's bin\x64 folder) onto this file.
pause
exit /b
:found
echo Game: %GAME%
for %%f in ("%GAME%") do set DIR=%%~dpf
for %%f in ("%GAME%") do set EXE=%%~nxf
echo Putting the 3D parts next to it ...
for %%f in (C:\GameKit\3d\*.dll) do if not exist "%DIR%%%~nxf" copy /y "%%f" "%DIR%" > nul
rem the runtimes only where neither PawOS nor the game has them
for %%f in (C:\GameKit\runtime\*.dll) do if not exist "%SystemRoot%\System32\%%~nxf" if not exist "%DIR%%%~nxf" copy /y "%%f" "%DIR%" > nul
if not exist "%DIR%steam_appid.txt" if exist "%DIR%witcher3.exe" echo 292030> "%DIR%steam_appid.txt"
dir "%DIR%" > %LOGS%\game-folder.txt
echo.
echo Starting. Steam must be open and signed in. Loading can take many minutes, the processor draws everything.
echo %DATE% %TIME% start %GAME% >> %LOGS%\play.txt
cd /d "%DIR%"
"%EXE%" > %LOGS%\game-output.txt 2>&1
echo %DATE% %TIME% ended with code %ERRORLEVEL% >> %LOGS%\play.txt
echo The game has ended with code %ERRORLEVEL%. Run 3-save-logs next.
pause
