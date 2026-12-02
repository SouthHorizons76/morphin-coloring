@echo off
rem Builds morphin-coloring.dll against the installed OBS (no OBS source build needed).
rem Usage: build.cmd [install | package]
setlocal
set ROOT=%~dp0
set VERSION=1.0.0
set OBSDIR=C:\Program Files\obs-studio
set OUT=%ROOT%build

call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if not exist "%OUT%" mkdir "%OUT%"

rem --- import library for obs.dll ---
dumpbin /nologo /exports "%OBSDIR%\bin\64bit\obs.dll" > "%OUT%\obs_exports.txt" || exit /b 1
python -I "%ROOT%tools\exports_to_def.py" "%OUT%\obs_exports.txt" "%OUT%\obs.def" || exit /b 1
lib /nologo /def:"%OUT%\obs.def" /machine:x64 /out:"%OUT%\obs.lib" >nul || exit /b 1

rem --- math self-test ---
cl /nologo /O2 /W4 /I"%ROOT%src" "%ROOT%tests\math_test.c" /Fo"%OUT%\\" /Fe"%OUT%\math_test.exe" >nul || exit /b 1
"%OUT%\math_test.exe" || exit /b 1

rem --- plugin ---
cl /nologo /O2 /W3 /LD /utf-8 /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%third_party\libobs" /I"%ROOT%src" ^
   "%ROOT%src\morphin-coloring.c" /Fo"%OUT%\\" /Fe"%OUT%\morphin-coloring.dll" ^
   /link "%OUT%\obs.lib" || exit /b 1

if /i "%1"=="install" call :install || exit /b 1
if /i "%1"=="package" call :package || exit /b 1
echo Build OK: %OUT%\morphin-coloring.dll
exit /b 0

:install
set DEST=%ProgramData%\obs-studio\plugins\morphin-coloring
if not exist "%DEST%\bin\64bit" mkdir "%DEST%\bin\64bit"
copy /y "%OUT%\morphin-coloring.dll" "%DEST%\bin\64bit\" >nul || exit /b 1
xcopy /y /e /i "%ROOT%data" "%DEST%\data" >nul || exit /b 1
echo Installed to %DEST%
exit /b 0

:package
rem release zip: morphin-coloring\ in the OBS plugin layout, plus install.cmd and the license files
set PKG=%OUT%\pkg
set ZIP=%OUT%\morphin-coloring-%VERSION%-windows-x64.zip
if exist "%PKG%" rmdir /s /q "%PKG%"
mkdir "%PKG%\morphin-coloring\bin\64bit" || exit /b 1
copy /y "%OUT%\morphin-coloring.dll" "%PKG%\morphin-coloring\bin\64bit\" >nul || exit /b 1
xcopy /y /e /i "%ROOT%data" "%PKG%\morphin-coloring\data" >nul || exit /b 1
copy /y "%ROOT%packaging\install.cmd" "%PKG%\" >nul || exit /b 1
copy /y "%ROOT%LICENSE" "%PKG%\LICENSE.txt" >nul || exit /b 1
copy /y "%ROOT%NOTICE" "%PKG%\NOTICE.txt" >nul || exit /b 1
if exist "%ZIP%" del "%ZIP%"
powershell -NoProfile -Command "Compress-Archive -Path '%PKG%\*' -DestinationPath '%ZIP%'" || exit /b 1
echo Packaged: %ZIP%
exit /b 0
