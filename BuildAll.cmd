@echo off
setlocal

call :BUILD x64
if errorlevel 1 exit /b 1
call :BUILD x86
if errorlevel 1 exit /b 1
goto :EOF

:BUILD
set ARCH=%1
if not exist "%ARCH%" mkdir "%ARCH%"
del /Q "%ARCH%\SmartMouseClicker.*" 2>nul
del /Q "%ARCH%\MouseButtonClicker.*" 2>nul

echo Building %ARCH%...
rc /nologo /fo "%ARCH%\SmartMouseClicker.res" MouseButtonClicker.rc
if errorlevel 1 exit /b 1

cl /nologo /std:c++17 /O2 /EHsc /utf-8 /W4 /DUNICODE /D_UNICODE ^
   /Fe"%ARCH%\SmartMouseClicker.exe" ^
   /Fo"%ARCH%\\" ^
   src\win32\main.cpp ^
   src\win32\TrayApp.cpp ^
   src\win32\SettingsDialog.cpp ^
   src\win32\OverlayRing.cpp ^
   src\win32\UiContextProbe.cpp ^
   src\win32\AppStorage.cpp ^
   "%ARCH%\SmartMouseClicker.res" ^
   /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib shell32.lib comctl32.lib ole32.lib oleaut32.lib uuid.lib advapi32.lib uiautomationcore.lib
if errorlevel 1 exit /b 1
goto :EOF
