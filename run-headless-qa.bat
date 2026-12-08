@echo off
setlocal

set "QA_OUTPUT="
for /f "usebackq delims=" %%I in (`powershell -NoProfile -Command "$h=Get-Content -Raw 'src\version.h'; $a=[regex]::Match($h,'#define VER_MAJOR ([0-9]+)').Groups[1].Value; $b=[regex]::Match($h,'#define VER_MINOR ([0-9]+)').Groups[1].Value; $c=[regex]::Match($h,'#define VER_PATCH ([0-9]+)').Groups[1].Value; Write-Output ('overlay_uiqa_v{0}.{1}.{2}.exe' -f $a,$b,$c)"`) do set "QA_OUTPUT=%%I"
if "%QA_OUTPUT%"=="" (
    echo ERROR: Could not determine the QA output name.
    exit /b 1
)
if not exist "build\qa\%QA_OUTPUT%" (
    echo ERROR: Headless QA executable is missing. Run build-ui-qa.bat first.
    exit /b 1
)

powershell -NoProfile -Command "$p=Start-Process -FilePath (Resolve-Path 'build\qa\%QA_OUTPUT%') -ArgumentList '--headless-qa' -Wait -PassThru; exit $p.ExitCode"
if errorlevel 1 (
    echo Headless QA failed with exit code %ERRORLEVEL%.
    exit /b %ERRORLEVEL%
)
echo Headless QA passed.
exit /b 0
