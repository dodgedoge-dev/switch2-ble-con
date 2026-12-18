@echo off
setlocal
cd /d "%~dp0"

set "EXE="
if exist "%~dp0build\Release\switch2con.exe" (
  set "EXE=%~dp0build\Release\switch2con.exe"
) else if exist "%~dp0build\Debug\switch2con.exe" (
  set "EXE=%~dp0build\Debug\switch2con.exe"
) else if exist "%~dp0switch2con.exe" (
  set "EXE=%~dp0switch2con.exe"
)

if not defined EXE (
  echo [ERROR] switch2con.exe was not found.
  echo Please build the project first:
  echo   cmake --preset release
  echo   cmake --build --preset release --config Release
  pause
  exit /b 1
)

echo Starting switch2con server and opening Web GUI...
echo Executable: "%EXE%"
"%EXE%" serve --open %*
set "RC=%ERRORLEVEL%"

if not "%RC%"=="0" (
  echo.
  echo [ERROR] switch2con exited with code %RC%.
  pause
)
exit /b %RC%
