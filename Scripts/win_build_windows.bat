@echo off
rem Double-click wrapper for Scripts\win_build_windows.ps1.
rem   win_build_windows.bat            package the game and build its installer
rem   win_build_windows.bat check      check Unreal, Inno Setup and the version
rem See docs\windows_release.md.
set "CMD=%~1"
if "%CMD%"=="" set "CMD=dist"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0win_build_windows.ps1" %CMD%
if "%~1"=="" pause
