@echo off
rem ===========================================================================
rem  run-timing.bat - run F4Menu with the startup timing log enabled
rem
rem  Usage:
rem    run-timing.bat                          (config mode)
rem    run-timing.bat "C:\path\to\file.jpg"    (launch mode)
rem
rem  Waits for F4Menu to exit, then reports whether the log was written.
rem ===========================================================================
setlocal

set "EXE=%~dp0F4Menu.exe"
if not exist "%EXE%" (
    echo ERROR: F4Menu.exe not found next to this script.
    echo Run build-timing.bat first.
    exit /b 1
)

for %%f in ("%EXE%") do (
    echo Exe: %%~ff
    echo      %%~tf  %%~zf bytes
)
findstr /C:"preWinMain" "%EXE%" >nul 2>nul
if errorlevel 1 (
    echo WARNING: this F4Menu.exe does not look like the timing build
    echo          ^(no "preWinMain" marker^).  Rebuild with build-timing.bat.
)

set "F4MENU_TIMING=1"
echo F4MENU_TIMING=1
echo Expected log: %USERPROFILE%\Sync\Temp\F4Menu-timing.log
echo.

"%~dp0F4Menu.exe" %*
set "RC=%ERRORLEVEL%"

echo.
if exist "%USERPROFILE%\Sync\Temp\F4Menu-timing.log" (
    for %%f in ("%USERPROFILE%\Sync\Temp\F4Menu-timing.log") do (
        echo Log OK: %%~ff
        echo         %%~tf  %%~zf bytes
    )
) else (
    echo WARNING: %USERPROFILE%\Sync\Temp\F4Menu-timing.log was not created.
    echo          TimingInit falls back to %%LOCALAPPDATA%% and the exe folder:
)
if exist "%LOCALAPPDATA%\F4Menu\F4Menu-timing.log" echo   found %LOCALAPPDATA%\F4Menu\F4Menu-timing.log
if exist "%~dp0F4Menu-timing.log" echo   found %~dp0F4Menu-timing.log

endlocal
exit /b %RC%
