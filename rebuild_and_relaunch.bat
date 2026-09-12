@echo off
rem Launched (detached) from inside the editor by ClaudeDevTools.rebuild_full().
rem Waits for the editor to exit, then runs setup.bat unattended (compile + relaunch).
set "PROJ_DIR=%~dp0"
set "PROJ_DIR=%PROJ_DIR:~0,-1%"
> "%PROJ_DIR%\Saved\setup_result.txt" echo WAITING_FOR_EDITOR_EXIT %date% %time%
:waitloop
timeout /t 2 >nul
tasklist /FI "IMAGENAME eq UnrealEditor.exe" 2>nul | find /I "UnrealEditor.exe" >nul
if not errorlevel 1 goto waitloop
timeout /t 2 >nul
call "%PROJ_DIR%\setup.bat" /auto %*
exit /b %ERRORLEVEL%
