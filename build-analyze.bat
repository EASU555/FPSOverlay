@echo off
setlocal

call "tools\setup-msvc.bat"
if errorlevel 1 exit /b 1

set "ANALYZE_OUTPUT=build\analyze"
set "ANALYZE_POLICY=/WX /analyze:external- /external:anglebrackets /external:W0 /external:Ilibs\imgui /external:Ilibs\imgui\backends /external:Ilibs\lhwm"
if /i "%~1"=="--include-external" (
    set "ANALYZE_OUTPUT=build\analyze-raw"
    set "ANALYZE_POLICY="
)

if not exist "build\obj\Analyze" mkdir "build\obj\Analyze"
if not exist "%ANALYZE_OUTPUT%" mkdir "%ANALYZE_OUTPUT%"
if exist "%ANALYZE_OUTPUT%\native-analysis.xml" del /q "%ANALYZE_OUTPUT%\native-analysis.xml"

cl /nologo /c /std:c++20 /utf-8 /O2 /sdl /EHsc /MD /W4 /permissive- /Zi ^
    /Fd"build\obj\Analyze\analyze_compile.pdb" ^
    /DNDEBUG /D_WINDOWS ^
    /analyze %ANALYZE_POLICY% /analyze:log"%ANALYZE_OUTPUT%\native-analysis.xml" ^
    /I"libs\imgui" /I"libs\imgui\backends" /I"libs\lhwm" ^
    /Fo"build\obj\Analyze\\" ^
    "src\HeadlessQa.cpp" ^
    "src\main.cpp" ^
    "src\telemetry\FrameProvider.cpp" ^
    "src\telemetry\FrameTelemetryCoordinator.cpp" ^
    "src\telemetry\LegacyEtwFrameProvider.cpp" ^
    "src\telemetry\PresentMonFrameProvider.cpp" ^
    "src\telemetry\TelemetrySnapshot.cpp" ^
    "src\Win32Support.cpp" ^
    "features\FeatureRegistry.cpp" ^
    "features\GameSessionReportFeature.cpp" ^
    "features\LaptopPowerFeature.cpp" ^
    "features\ResolutionScalingFeature.cpp" ^
    "features\VideoFullscreenDetector.cpp"
if errorlevel 1 exit /b 1

echo Static analysis completed: %ANALYZE_OUTPUT%\native-analysis.xml
exit /b 0
