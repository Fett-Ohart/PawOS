@echo off
rem Gets Claude Code and Git from their makers. Nothing of theirs comes with PawOS.
setlocal
title Get Claude Code
set PLACE=%SystemDrive%\Claude
set BASH=%PLACE%\git\bin\bash.exe
md "%PLACE%\temp" 2>nul
rem On a stick the usual folder for this is in memory and far too small
set TEMP=%PLACE%\temp
set TMP=%TEMP%

echo.
echo  This downloads two things to this PC, about 400 MB together:
echo    Git, from github.com. Claude Code works through the command line in it.
echo    Claude Code, from claude.ai.
echo.

if exist "%BASH%" goto claude
if exist "%ProgramFiles%\Git\bin\bash.exe" goto claude
echo  1 of 2: Git
rem GitHub puts line breaks into its answer only for a caller that looks like the real curl. Without them nothing is found
curl -A curl/8.0 -fsSL https://api.github.com/repos/git-for-windows/git/releases/latest -o "%TEMP%\git.json"
if errorlevel 1 goto nogit
set URL=
for /f "tokens=1,*" %%a in ('findstr /r "browser_download_url.*PortableGit.*64-bit" "%TEMP%\git.json"') do set URL=%%~b
del "%TEMP%\git.json"
if "%URL%"=="" goto nogit
curl -fL "%URL%" -o "%TEMP%\PortableGit.exe"
if errorlevel 1 goto nogit
echo  Unpacking it, this takes a few minutes.
start /wait "" "%TEMP%\PortableGit.exe" -y -o"%PLACE%\git"
del "%TEMP%\PortableGit.exe"
if not exist "%BASH%" goto nogit

:claude
if exist "%USERPROFILE%\.local\bin\claude.exe" goto done
echo.
echo  2 of 2: Claude Code
cd /d "%TEMP%"
curl -fsSL https://claude.ai/install.cmd -o getclaude-install.cmd
if errorlevel 1 goto noclaude
call getclaude-install.cmd
del getclaude-install.cmd 2>nul
if not exist "%USERPROFILE%\.local\bin\claude.exe" goto noclaude

:done
echo.
echo  Done. Claude Code is on this PC.
echo.
pause
exit /b 0

:nogit
echo.
echo  Git didn't arrive. You can get it yourself: git-scm.com, "64-bit Git for Windows Setup".
echo  Keep all its choices as they are, then start this again.
echo.
pause
exit /b 1

:noclaude
echo.
echo  Claude Code didn't arrive. It needs the internet and 1 GB of room. Start this again to try once more.
echo.
pause
exit /b 1
