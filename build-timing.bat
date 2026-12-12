@echo off
rem ===========================================================================
rem  build-timing.bat - build F4Menu with the startup timing instrumentation
rem
rem  Usage:  build-timing.bat [x64^|Win32^|ARM64] [clean^|install]
rem
rem    x64       target platform (default)
rem    clean     clean before building
rem    install   add the "Desktop development with C++" workload to the detected
rem              Visual Studio / Build Tools installation (self-elevating),
rem              then exit.  Normally you only need this once.
rem
rem  The binary is the normal release build; the timing code only does
rem  anything when F4MENU_TIMING is set at run time:
rem
rem      set F4MENU_TIMING=1
rem      F4Menu.exe "C:\path\to\file.jpg"     (launch mode)
rem      F4Menu.exe                           (config mode)
rem
rem  Every run appends one block to %USERPROFILE%\Sync\Temp\F4Menu-timing.log
rem  (override the path with F4MENU_TIMING_FILE).  Delete that file between
rem  sessions when comparing numbers.
rem
rem  Requirements: MSVC C++ compiler + Windows SDK, i.e. the "Desktop
rem  development with C++" workload of VS 2017..2026 / Build Tools 2019..2026,
rem  or a Developer Command Prompt with cl.exe on PATH.
rem ===========================================================================
setlocal EnableExtensions

rem ---- options -------------------------------------------------------------
set "PLATFORM=x64"
set "CLEAN="
set "MODE=build"

for %%a in (%*) do (
    if /I "%%~a"=="Win32"   set "PLATFORM=Win32"
    if /I "%%~a"=="ARM64"   set "PLATFORM=ARM64"
    if /I "%%~a"=="x64"     set "PLATFORM=x64"
    if /I "%%~a"=="clean"   set "CLEAN=1"
    if /I "%%~a"=="install" set "MODE=install"
    if /I "%%~a"=="help"    goto :usage
    if /I "%%~a"=="-h"      goto :usage
    if /I "%%~a"=="--help"  goto :usage
)

pushd "%~dp0"
echo ==== F4Menu timing build (%PLATFORM%) ====
echo.

rem ---- standard install locations (Program Files (x86) first) -------------
set "PF86=%ProgramFiles(x86)%"
if not defined PF86 set "PF86=%ProgramFiles%"
set "SETUP=%PF86%\Microsoft Visual Studio\Installer"

rem ---- locate vswhere -----------------------------------------------------
set "VSWHERE="
if exist "%SETUP%\vswhere.exe" set "VSWHERE=%SETUP%\vswhere.exe"
if not defined VSWHERE if exist "%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe" set "VSWHERE=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"

rem ---- locate a Visual Studio / Build Tools install -----------------------
rem  VSDIR : installation that has the MSVC C++ toolset   (what we want)
rem  ANYDIR: any installation at all                       (for diagnostics)
set "VSDIR="
set "ANYDIR="
if defined VSWHERE call :query_vswhere
if not defined ANYDIR call :scan_installs

if not defined VSDIR goto :no_toolset
goto :have_install


rem ===========================================================================
rem  detection helpers
rem ===========================================================================
:query_vswhere
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -property installationPath`) do set "ANYDIR=%%i"
goto :eof

rem vswhere hides instances that are mid-install or mid-update, so fall back
rem to scanning the standard tree.
:scan_installs
for /d %%a in ("%PF86%\Microsoft Visual Studio\*") do call :scan_one "%%a"
if not defined VSDIR call :scan_cpp_anywhere
goto :eof

:scan_one
if exist "%~1\MSBuild\Current\Bin\MSBuild.exe" call :keep_install "%~1"
for /d %%b in ("%~1\*") do if exist "%%b\MSBuild\Current\Bin\MSBuild.exe" call :keep_install "%%b"
goto :eof

:keep_install
if not defined ANYDIR set "ANYDIR=%~1"
if defined VSDIR goto :eof
if exist "%~1\MSBuild\Microsoft\VC" set "VSDIR=%~1"
goto :eof

:scan_cpp_anywhere
for /d %%a in ("%PF86%\Microsoft Visual Studio\*") do call :scan_one2 "%%a"
goto :eof

:scan_one2
if exist "%~1\MSBuild\Microsoft\VC" if exist "%~1\MSBuild\Current\Bin\MSBuild.exe" set "VSDIR=%~1"
for /d %%b in ("%~1\*") do if not defined VSDIR if exist "%%b\MSBuild\Microsoft\VC" if exist "%%b\MSBuild\Current\Bin\MSBuild.exe" set "VSDIR=%%b"
goto :eof


rem ===========================================================================
rem  toolchain resolved: pick MSBuild / VC targets / SDK
rem ===========================================================================
:have_install
set "MSBUILD="
if exist "%VSDIR%\MSBuild\Current\Bin\amd64\MSBuild.exe" set "MSBUILD=%VSDIR%\MSBuild\Current\Bin\amd64\MSBuild.exe"
if not defined MSBUILD if exist "%VSDIR%\MSBuild\Current\Bin\MSBuild.exe" set "MSBUILD=%VSDIR%\MSBuild\Current\Bin\MSBuild.exe"

rem C++ targets live in MSBuild\Microsoft\VC\v170 (VS 2022) or v180 (VS 2026).
set "VCTARGETS="
if exist "%VSDIR%\MSBuild\Microsoft\VC\v180\Microsoft.Cpp.Default.props" set "VCTARGETS=%VSDIR%\MSBuild\Microsoft\VC\v180"
if not defined VCTARGETS if exist "%VSDIR%\MSBuild\Microsoft\VC\v170\Microsoft.Cpp.Default.props" set "VCTARGETS=%VSDIR%\MSBuild\Microsoft\VC\v170"
if not defined VCTARGETS if exist "%VSDIR%\MSBuild\Microsoft\VC\v160\Microsoft.Cpp.Default.props" set "VCTARGETS=%VSDIR%\MSBuild\Microsoft\VC\v160"
if not defined VCTARGETS if exist "%VSDIR%\MSBuild\Microsoft\VC\v150\Microsoft.Cpp.Default.props" set "VCTARGETS=%VSDIR%\MSBuild\Microsoft\VC\v150"

set "SDKDIR="
if exist "%PF86%\Windows Kits\10\Include" set "SDKDIR=%PF86%\Windows Kits\10\Include"
if not defined SDKDIR if exist "%ProgramFiles%\Windows Kits\10\Include" set "SDKDIR=%ProgramFiles%\Windows Kits\10\Include"

if not defined MSBUILD goto :need_vctools
if not defined VCTARGETS goto :need_vctools
if not defined SDKDIR goto :need_sdk

if /I "%MODE%"=="install" goto :already_ok
goto :build_msbuild


rem ===========================================================================
rem  build
rem ===========================================================================
:build_msbuild
echo MSBuild    : %MSBUILD%
echo VC targets : %VCTARGETS%
echo.

if defined CLEAN (
    echo Cleaning...
    "%MSBUILD%" F4Menu.vcxproj /t:Clean /p:Configuration=Release /p:Platform=%PLATFORM% /p:SolutionDir="%CD%\\" /p:VCTargetsPath="%VCTARGETS%\\" /v:minimal /nologo
    if errorlevel 1 goto :failed
)

echo Building (Release %PLATFORM%)...
"%MSBUILD%" F4Menu.vcxproj /t:Rebuild /p:Configuration=Release /p:Platform=%PLATFORM% /p:SolutionDir="%CD%\\" /p:VCTargetsPath="%VCTARGETS%\\" /v:minimal /nologo
if errorlevel 1 goto :failed
goto :done


rem ===========================================================================
rem  cl.exe fallback (Developer Command Prompt)
rem ===========================================================================
:build_cl
echo C++ toolset not found inside the Visual Studio install, but cl.exe is on
echo PATH - compiling with the current command prompt environment.
if not exist "obj\%PLATFORM%" mkdir "obj\%PLATFORM%"
if exist "F4Menu.exe" del /q "F4Menu.exe"
cl /nologo /W3 /O2 /MT /DNDEBUG /DWIN32 /D_WINDOWS /D_UNICODE /DUNICODE /utf-8 ^
   /Fo"obj\%PLATFORM%\\" /Fe"F4Menu.exe" F4Menu.c F4Menu.rc ^
   /link /SUBSYSTEM:WINDOWS /DELAYLOAD:comctl32.dll /DELAYLOAD:comdlg32.dll /DELAYLOAD:version.dll /DELAYLOAD:shell32.dll comdlg32.lib
if errorlevel 1 goto :failed
goto :done


rem ===========================================================================
rem  finish
rem ===========================================================================
:done
if not exist "F4Menu.exe" goto :failed
for %%f in ("F4Menu.exe") do (
    echo.
    echo Build successful: %%~ff  ^(%%~zf bytes^)
)
echo.
echo Run it with the timing switch:
echo     set F4MENU_TIMING=1
echo     F4Menu.exe "C:\path\to\some\file.jpg"    ^(launch mode^)
echo     F4Menu.exe                               ^(config mode^)
echo.
echo Log written to: %USERPROFILE%\Sync\Temp\F4Menu-timing.log
echo ^(or set F4MENU_TIMING_FILE^=^<path^> to put it elsewhere^)
echo Delete that file between sessions before comparing numbers.
echo.
echo Tip: for a cold measurement, also delete the icon cache in
echo      %LOCALAPPDATA%\F4Menu\F4Menu.icons.cache
echo      ^(next to the INI when /ini is used^)
popd
endlocal
exit /b 0


:already_ok
echo Nothing to install: the C++ toolset is already present.
echo     VS install  : %VSDIR%
echo     VC targets  : %VCTARGETS%
echo     Windows SDK : %SDKDIR%
echo.
echo Just run  build-timing.bat  to build.
popd
endlocal
exit /b 0


rem ===========================================================================
rem  toolset missing: diagnosis, optional one-shot install
rem ===========================================================================
:need_vctools
where cl.exe >nul 2>nul
if not errorlevel 1 goto :build_cl
if /I "%MODE%"=="install" goto :do_install
echo ERROR: no MSVC C++ toolset installed.
echo.
if defined ANYDIR echo Visual Studio found at: %ANYDIR%
if defined ANYDIR echo It has no C++ compiler ^(no VC folder, no Microsoft.Cpp targets^).
echo.
echo Fix it with:
echo     build-timing.bat install
echo.
echo which runs ^(elevated^) the equivalent of:
echo     "%SETUP%\setup.exe" modify --installPath "%ANYDIR%"
echo     --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --passive
echo.
echo Or add the "Desktop development with C++" workload by hand in the
echo Visual Studio Installer.  VS 2017..2026 Build Tools all have it.
goto :need_end

:need_sdk
where cl.exe >nul 2>nul
if not errorlevel 1 goto :build_cl
if /I "%MODE%"=="install" goto :do_install
echo ERROR: the C++ toolset is present, but no Windows 10/11 SDK was found.
echo.
echo Install the SDK component the same way:
echo     build-timing.bat install
echo.
echo ^(equivalent to: "%SETUP%\setup.exe" modify --installPath "%VSDIR%"
echo --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --passive^)
goto :need_end

:do_install
rem The Visual Studio Installer needs administrator rights.
net session >nul 2>&1
if not errorlevel 1 goto :do_install_elevated
if not defined ANYDIR goto :no_toolset
echo Not running as administrator - re-launching this script elevated...
powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -ArgumentList 'install' -WorkingDirectory '%~dp0' -Verb RunAs"
if errorlevel 1 goto :install_failed
echo The elevated copy runs in its own window; watch the installer there.
popd
endlocal
exit /b 0

:do_install_elevated
set "VSINST="
if exist "%SETUP%\setup.exe" set "VSINST=%SETUP%\setup.exe"
if defined VSINST goto :install_run
if exist "%PF86%\Microsoft Visual Studio\Installer\vs_installer.exe" set "VSINST=%PF86%\Microsoft Visual Studio\Installer\vs_installer.exe"
if defined VSINST goto :install_run
echo ERROR: Visual Studio Installer not found ^(no %SETUP%\setup.exe^).
echo Download VS 2026 Build Tools from https://aka.ms/vs/18/release/vs_BuildTools.exe
echo and select the "Desktop development with C++" workload.
goto :need_end

:install_run
echo Adding the C++ workload to: %ANYDIR%
echo ^(roughly 2-4 GB of downloads; this can take several minutes^)
echo.
"%VSINST%" modify --installPath "%ANYDIR%" --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --passive
if errorlevel 1 goto :install_failed
echo.
echo Workload added. Now run:  build-timing.bat
popd
endlocal
exit /b 0

:install_failed
echo.
echo The installer could not be started or returned an error.
echo Run this from an elevated prompt instead:
echo     build-timing.bat install
echo or add the "Desktop development with C++" workload in the Installer GUI.
goto :need_end


rem ===========================================================================
rem  nothing usable on this machine
rem ===========================================================================
:no_toolset
where cl.exe >nul 2>nul
if not errorlevel 1 goto :build_cl
echo ERROR: no C toolchain found on this machine.
echo.
echo This script needs one of:
echo   1. VS 2017..2026 or Build Tools 2019..2026 with the "Desktop
echo      development with C++" workload ^(uses F4Menu.vcxproj via MSBuild^)
echo   2. A "x64 Native Tools Command Prompt for VS" with cl.exe on PATH
echo.
echo Install it with:
echo     winget install Microsoft.VisualStudio.BuildTools --override "--add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
echo.
echo ^(or https://aka.ms/vs/18/release/vs_BuildTools.exe^)
echo Then run:  build-timing.bat
goto :need_end

:need_end
popd
endlocal
exit /b 1


rem ===========================================================================
rem  misc
rem ===========================================================================
:usage
echo Usage: build-timing.bat [x64^|Win32^|ARM64] [clean^|install]
echo.
echo   x64      target platform ^(default^)
echo   Win32    target platform
echo   ARM64    target platform
echo   clean    clean before building
echo   install  add the "Desktop development with C++" workload, then exit
endlocal
exit /b 0

:failed
echo.
echo BUILD FAILED.
echo.
echo If MSBuild complained about Microsoft.Cpp targets, the C++ toolset is
echo missing or incomplete - run:  build-timing.bat install
echo.
echo If it complained about a Windows SDK, run build-timing.bat install too.
popd
endlocal
exit /b 1

