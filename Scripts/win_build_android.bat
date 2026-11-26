@echo off
rem Double-click wrapper for Scripts\win_build_android.ps1.
rem   win_build_android.bat            Development .apk
rem   win_build_android.bat dist       signed Shipping .aab for Google Play
rem   win_build_android.bat check      check toolchain, keystore and passwords
rem See docs\android_play_release.md.
set "CMD=%~1"
if "%CMD%"=="" set "CMD=dev"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0win_build_android.ps1" %CMD%
if "%~1"=="" pause
