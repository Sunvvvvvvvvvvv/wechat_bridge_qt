@echo off
setlocal enabledelayedexpansion
cd /d "%~dp0.."
title wechat_bridge_qt package

rem Usage: double click, or pass Qt bin dir:
rem        package.bat "D:\Qt\6.10.1\mingw_64\bin"

set "QT_BIN=%~1"

echo.
echo ============ package ============
echo.

rem ---------- 1. locate release exe ----------
set "EXE="
if exist "build\Desktop_Qt_6_10_1_MinGW_64_bit_Release\wechat_bridge_qt.exe" set "EXE=build\Desktop_Qt_6_10_1_MinGW_64_bit_Release\wechat_bridge_qt.exe"
if not defined EXE if exist "build\Release\wechat_bridge_qt.exe" set "EXE=build\Release\wechat_bridge_qt.exe"
if not defined EXE if exist "build\wechat_bridge_qt.exe" set "EXE=build\wechat_bridge_qt.exe"
if not defined EXE for /r "build" %%f in (wechat_bridge_qt.exe) do if not defined EXE set "EXE=%%f"
if not defined EXE goto no_exe
for %%f in ("!EXE!") do set "EXEDIR=%%~dpf"
echo [1/6] exe: !EXE!

rem ---------- 2. locate windeployqt ----------
set "WDQ="
if defined QT_BIN if exist "%QT_BIN%\windeployqt.exe" set "WDQ=%QT_BIN%\windeployqt.exe"
if not defined WDQ if exist "!EXEDIR!CMakeCache.txt" for /f "tokens=2 delims==" %%v in ('findstr /b /c:"QT_QMAKE_EXECUTABLE" "!EXEDIR!CMakeCache.txt"') do if not defined WDQ for %%q in ("%%v") do set "WDQ=%%~dpqwindeployqt.exe"
if not defined WDQ for /f "delims=" %%p in ('where windeployqt 2^>nul') do if not defined WDQ set "WDQ=%%p"
if not defined WDQ if exist "D:\Qt\6.10.1\mingw_64\bin\windeployqt.exe" set "WDQ=D:\Qt\6.10.1\mingw_64\bin\windeployqt.exe"
if defined WDQ if not exist "!WDQ!" set "WDQ="
if not defined WDQ goto no_wdq
echo [2/6] windeployqt: !WDQ!

rem ---------- 3. prepare output dir ----------
for /f "delims=" %%t in ('powershell -NoProfile -Command "Get-Date -Format yyyyMMdd_HHmm"') do set "STAMP=%%t"
set "OUT=dist\wechat_bridge_qt_!STAMP!"
if exist "!OUT!" rmdir /s /q "!OUT!"
mkdir "!OUT!"
copy /y "!EXE!" "!OUT!\" >nul
echo [3/6] output: !OUT!

rem ---------- 4. deploy Qt runtime ----------
echo [4/6] deploying Qt runtime, please wait...
"!WDQ!" --release --compiler-runtime "!OUT!\wechat_bridge_qt.exe"
if errorlevel 1 goto wdq_fail

rem ---------- 5. copy models and initial config ----------
echo [5/6] copying models and config...
if exist "resources\onnxruntime\bin\onnxruntime.dll" (
    copy /y "resources\onnxruntime\bin\onnxruntime.dll" "!OUT!\" >nul
) else (
    echo     [WARN] missing resources\onnxruntime\bin\onnxruntime.dll
)
if exist "resources\models" (
    xcopy "resources\models" "!OUT!\models\" /e /i /y >nul
) else (
    echo     [WARN] missing resources\models
)
if exist "data\config.json" copy /y "data\config.json" "!OUT!\" >nul
if exist "data\layout.json" copy /y "data\layout.json" "!OUT!\" >nul

rem ---------- 6. zip ----------
echo [6/6] compressing...
powershell -NoProfile -Command "Compress-Archive -Path '!OUT!' -DestinationPath '!OUT!.zip' -Force"
if errorlevel 1 goto zip_fail

echo.
echo ============ done ============
echo folder: !OUT!
echo zip   : !OUT!.zip
echo.
echo content:
dir /b "!OUT!"
echo.
echo note: api_key in config.json is empty, fill it on first run.
echo.
pause
exit /b 0

:no_exe
echo [ERROR] wechat_bridge_qt.exe not found. Build Release in Qt Creator first.
pause
exit /b 1

:no_wdq
echo [ERROR] windeployqt.exe not found.
echo         Pass the Qt bin dir as argument, for example:
echo         package.bat "D:\Qt\6.10.1\mingw_64\bin"
pause
exit /b 1

:wdq_fail
echo [ERROR] windeployqt failed.
pause
exit /b 1

:zip_fail
echo [ERROR] zip failed, but folder is ready: !OUT!
pause
exit /b 1
