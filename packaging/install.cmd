@echo off
rem Installs Morphin Coloring for OBS Studio (64-bit) for all users of this PC. No admin rights needed.
setlocal
set SRC=%~dp0morphin-coloring
set DEST=%ProgramData%\obs-studio\plugins\morphin-coloring

if not exist "%SRC%\bin\64bit\morphin-coloring.dll" (
  echo Can't find the plugin files next to this script. Extract the whole zip first, then run install.cmd again.
  pause & exit /b 1
)
tasklist /fi "imagename eq obs64.exe" | find /i "obs64.exe" >nul && (
  echo OBS is running. Close it, then press a key to continue.
  pause >nul
)
if exist "%DEST%" rmdir /s /q "%DEST%"
xcopy /y /e /i /q "%SRC%" "%DEST%" >nul || (echo Install failed. & pause & exit /b 1)
echo.
echo Installed to %DEST%
echo Start OBS, right-click a source, Filters, + under Effect Filters, Morphin Coloring.
echo To uninstall, delete that folder.
echo.
pause
