@echo off
setlocal
rem ============================================================
rem  Underwater Hockey one-click setup: compile -> build level -> open editor
rem  Double-click this file. Safe to re-run.
rem ============================================================
set "PROJ_DIR=%~dp0"
set "PROJ_DIR=%PROJ_DIR:~0,-1%"
set "UPROJECT=%PROJ_DIR%\PoolSnorkeler.uproject"
set "UE=C:\Program Files\Epic Games\UE_5.8"
set "AUTO=0"
set "FORCE_LEVEL=0"
for %%a in (%*) do (
  if /I "%%~a"=="/auto" set "AUTO=1"
  if /I "%%~a"=="/rebuild" set "FORCE_LEVEL=1"
)
set "RESULT=%PROJ_DIR%\Saved\setup_result.txt"
set "BUILDLOG=%PROJ_DIR%\Saved\setup_build.log"
if not exist "%PROJ_DIR%\Saved" mkdir "%PROJ_DIR%\Saved"
> "%RESULT%" echo RUNNING %date% %time%
if not exist "%UE%\Engine\Binaries\Win64\UnrealEditor.exe" (
  echo [ERROR] UE 5.8 not found at "%UE%". Edit the UE= line in this file.
  > "%RESULT%" echo FAIL UE 5.8 not found
  if "%AUTO%"=="0" pause
  exit /b 1
)

rem ---- 0a. A running editor blocks the build (Live Coding holds the modules)
:editorcheck
tasklist /FI "IMAGENAME eq UnrealEditor.exe" 2>nul | find /I "UnrealEditor.exe" >nul
if not errorlevel 1 (
  if "%AUTO%"=="1" (
    echo [..] waiting for the Unreal Editor to exit ...
    timeout /t 3 >nul
    goto editorcheck
  )
  echo [!!] An Unreal Editor window is open. Close it ^(File ^> Exit^) or press Ctrl+Alt+F11 in it to stop Live Coding.
  echo      Press any key here once it is closed, or type K then Enter to force-close it.
  set "ANS="
  set /p "ANS=> "
  if /I "%ANS%"=="K" taskkill /IM UnrealEditor.exe /F >nul 2>&1 & timeout /t 3 >nul
  goto editorcheck
)

rem ---- 0. Visual Studio 2022 C++ toolchain check
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto novs
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
if "%VSPATH%"=="" goto novs
echo [OK] Visual Studio C++ tools: %VSPATH%
goto vsok
:novs
echo [ERROR] Visual Studio 2022 with the "Game development with C++" workload was not found.
echo         Install VS 2022 Community, tick "Game development with C++" (include Windows 11 SDK), then re-run.
> "%RESULT%" echo FAIL Visual Studio 2022 C++ tools not found
if "%AUTO%"=="0" (
  start https://visualstudio.microsoft.com/vs/community/
  pause
)
exit /b 1
:vsok

rem ---- 1. Third Person mannequin (optional; the game uses a primitive body if absent)
if exist "%PROJ_DIR%\Content\Characters\Mannequins" goto mannyok
set "MANNY="
for /f "delims=" %%f in ('dir /s /b "%UE%\Templates\SKM_Manny.uasset" 2^>nul') do set "MANNY=%%f"
if "%MANNY%"=="" (
  echo [warn] SKM_Manny.uasset not found under "%UE%\Templates" - primitive stand-in body will be used.
  goto mannyok
)
for %%a in ("%MANNY%\..\..\..") do set "CHARS=%%~fa"
echo [..] Copying template mannequin from "%CHARS%" ...
xcopy /E /I /Y /Q "%CHARS%" "%PROJ_DIR%\Content\Characters" >nul
:mannyok

rem ---- 2. Generate project files + compile the editor target
echo [..] Generating Visual Studio project files ...
call "%UE%\Engine\Build\BatchFiles\Build.bat" -projectfiles -project="%UPROJECT%" -game -engine -progress
echo [..] Compiling PoolSnorkelerEditor (Development, Win64) - first build takes 3-10 min ...
call "%UE%\Engine\Build\BatchFiles\Build.bat" PoolSnorkelerEditor Win64 Development -Project="%UPROJECT%" -WaitMutex > "%BUILDLOG%" 2>&1
set "BUILD_RC=%ERRORLEVEL%"
type "%BUILDLOG%"
if not "%BUILD_RC%"=="0" (
  echo [ERROR] Compile failed. Scroll up for the first "error C" line and send it to Claude.
  > "%RESULT%" echo FAIL compile rc=%BUILD_RC%
  findstr /I /C:"error C" /C:"error LNK" /C:"): error" /C:"fatal error" "%BUILDLOG%" >> "%RESULT%"
  if "%AUTO%"=="0" pause
  exit /b 1
)
echo [OK] Compiled.

rem ---- 3. Build the level (headless editor run of Scripts\build_level.py, then exits). "setup.bat /rebuild" forces it.
if "%FORCE_LEVEL%"=="1" rmdir /S /Q "%PROJ_DIR%\Content\Pool" 2>nul
if not exist "%PROJ_DIR%\Content\Pool\Maps\PoolLevel.umap" (
  echo [..] Building PoolLevel via Python - 1-3 min, an editor window will open and close ...
  "%UE%\Engine\Binaries\Win64\UnrealEditor.exe" "%UPROJECT%" -ExecutePythonScript="%PROJ_DIR%\Scripts\build_level.py" -unattended -nosplash
  if not exist "%PROJ_DIR%\Content\Pool\Maps\PoolLevel.umap" (
    echo [warn] PoolLevel.umap was not produced. Open the editor and run in Output Log ^(Python^):
    echo        py "%PROJ_DIR:\=/%/Scripts/build_level.py"
  ) else (
    echo [OK] PoolLevel built.
  )
) else (
  echo [OK] PoolLevel already exists - skipping level build. Delete Content\Pool to force a rebuild.
)

rem ---- 4. Open the editor
echo [..] Opening the editor. Press Play once it loads.
> "%RESULT%" echo OK %date% %time%
start "" "%UE%\Engine\Binaries\Win64\UnrealEditor.exe" "%UPROJECT%"
endlocal
