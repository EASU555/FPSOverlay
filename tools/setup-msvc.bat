@echo off
REM Configure an x64 MSVC environment in the caller's scope.

if /i "%VSCMD_ARG_TGT_ARCH%"=="x64" (
    where cl.exe >nul 2>&1 && where link.exe >nul 2>&1 && where rc.exe >nul 2>&1
    if not errorlevel 1 exit /b 0
)

set "FPSOVERLAY_DISCOVERED_VCVARS="
if defined FPSOVERLAY_VCVARS (
    if exist "%FPSOVERLAY_VCVARS%" set "FPSOVERLAY_DISCOVERED_VCVARS=%FPSOVERLAY_VCVARS%"
)

set "FPSOVERLAY_VSWHERE="
if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" (
    set "FPSOVERLAY_VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
)
if not defined FPSOVERLAY_VSWHERE (
    for /f "delims=" %%I in ('where vswhere.exe 2^>nul') do if not defined FPSOVERLAY_VSWHERE set "FPSOVERLAY_VSWHERE=%%I"
)
if not defined FPSOVERLAY_DISCOVERED_VCVARS if defined FPSOVERLAY_VSWHERE (
    for /f "usebackq delims=" %%I in (`"%FPSOVERLAY_VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
        if exist "%%I\VC\Auxiliary\Build\vcvars64.bat" set "FPSOVERLAY_DISCOVERED_VCVARS=%%I\VC\Auxiliary\Build\vcvars64.bat"
    )
)

if not defined FPSOVERLAY_DISCOVERED_VCVARS (
    for %%V in (2022 18) do for %%E in (BuildTools Community Professional Enterprise) do (
        if exist "%ProgramFiles%\Microsoft Visual Studio\%%V\%%E\VC\Auxiliary\Build\vcvars64.bat" set "FPSOVERLAY_DISCOVERED_VCVARS=%ProgramFiles%\Microsoft Visual Studio\%%V\%%E\VC\Auxiliary\Build\vcvars64.bat"
        if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\%%V\%%E\VC\Auxiliary\Build\vcvars64.bat" set "FPSOVERLAY_DISCOVERED_VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\%%V\%%E\VC\Auxiliary\Build\vcvars64.bat"
    )
)

if not defined FPSOVERLAY_DISCOVERED_VCVARS (
    echo ERROR: Could not find an x64 MSVC toolchain.
    echo Install Visual Studio Build Tools with the Desktop development with C++ workload.
    echo A portable toolchain may be supplied through FPSOVERLAY_VCVARS.
    exit /b 1
)

call "%FPSOVERLAY_DISCOVERED_VCVARS%"
REM Some portable setup scripts preserve the earlier discovery error level.
REM Validate the tools themselves instead of trusting that incidental value.
where cl.exe >nul 2>&1 && where link.exe >nul 2>&1 && where rc.exe >nul 2>&1
if errorlevel 1 (
    echo ERROR: The selected MSVC setup did not provide cl.exe, link.exe, and rc.exe.
    exit /b 1
)
exit /b 0
