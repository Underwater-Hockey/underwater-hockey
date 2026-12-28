<#
win_build_windows.ps1 - package Underwater Hockey for Windows and build its installer.

  .\Scripts\win_build_windows.ps1 check       check Unreal, Inno Setup and the version
  .\Scripts\win_build_windows.ps1 package     Shipping build in Archive\Windows
  .\Scripts\win_build_windows.ps1 installer   installer from the newest package, in Archive\WindowsInstaller
  .\Scripts\win_build_windows.ps1 dist        package, then installer (default)
  .\Scripts\win_build_windows.ps1 test        install silently, start the game, uninstall
  .\Scripts\win_build_windows.ps1 clean       delete Windows build output (keeps the cook)

Or double-click Scripts\win_build_windows.bat, which runs "dist".

Override the defaults with environment variables first, e.g.
  $env:UE_ROOT = "D:\Epic\UE_5.8"; .\Scripts\win_build_windows.ps1
  $env:VERSION = "1.0.1"; .\Scripts\win_build_windows.ps1

Full procedure: docs/windows_release.md
#>

param([string]$Command = "dist")

$ErrorActionPreference = "Stop"

# ---------------------------------------------------------------------------- config

$UE_ROOT       = if ($env:UE_ROOT)      { $env:UE_ROOT }      else { "C:\Program Files\Epic Games\UE_5.8" }
$PROJECT_ROOT  = if ($env:PROJECT_ROOT) { $env:PROJECT_ROOT } else { (Resolve-Path (Join-Path $PSScriptRoot "..")).Path }
$PROJECT       = Join-Path $PROJECT_ROOT "PoolSnorkeler.uproject"
$ARCHIVE_ROOT  = Join-Path $PROJECT_ROOT "Archive"
$PACKAGE_DIR   = Join-Path $ARCHIVE_ROOT "Windows"          # UAT adds the "Windows" folder itself
$INSTALLER_DIR = Join-Path $ARCHIVE_ROOT "WindowsInstaller"
$ENGINE_INI    = Join-Path $PROJECT_ROOT "Config\DefaultEngine.ini"
$ICON          = Join-Path $PROJECT_ROOT "Build\Windows\Application.ico"
$ISS           = Join-Path $PSScriptRoot "windows_installer.iss"
$RUNUAT        = Join-Path $UE_ROOT "Engine\Build\BatchFiles\RunUAT.bat"
$APPLOCAL      = Join-Path $UE_ROOT "Engine\Binaries\ThirdParty\AppLocalDependencies"
$MAP           = "/Game/Pool/Maps/PoolLevel"
$APP_NAME      = "Underwater Hockey"
$APP_ID        = "{F3AA0598-A7A6-4716-942D-9B4AC24DB86D}"   # must match AppId in windows_installer.iss

# ---------------------------------------------------------------------------- helpers

function Say($m)  { Write-Host ""; Write-Host "=== $m" -ForegroundColor Cyan }
function Info($m) { Write-Host "    $m" }
function Die($m)  { Write-Host ""; Write-Host "ERROR: $m" -ForegroundColor Red; Write-Host ""; exit 1 }

function Get-Version {
    # The App Store version, so every platform shows the same number unless VERSION says otherwise.
    $v = $env:VERSION
    if (-not $v) {
        $line = Select-String -Path $ENGINE_INI -Pattern '^\s*VersionInfo=(.*)$' | Select-Object -Last 1
        if ($line) { $v = $line.Matches[0].Groups[1].Value.Trim() }
    }
    if ($v -notmatch '^\d+\.\d+\.\d+$') { Die "Version '$v' is not x.y.z. Set VersionInfo in Config\DefaultEngine.ini, or `$env:VERSION." }
    return $v
}

function Find-Iscc {
    $onPath = Get-Command ISCC.exe -ErrorAction SilentlyContinue
    if ($onPath) { return $onPath.Source }
    foreach ($root in @("$env:LOCALAPPDATA\Programs", ${env:ProgramFiles(x86)}, $env:ProgramFiles)) {
        foreach ($name in @("Inno Setup 7", "Inno Setup 6")) {
            $c = Join-Path $root "$name\ISCC.exe"
            if (Test-Path $c) { return $c }
        }
    }
    return $null
}

function Preflight-Unreal {
    if (-not (Test-Path $RUNUAT))   { Die "RunUAT.bat not found under $UE_ROOT. Install UE 5.8, or set `$env:UE_ROOT to the folder that contains Engine\." }
    if (-not (Test-Path $PROJECT))  { Die "Project not found: $PROJECT" }
    if (-not (Test-Path $APPLOCAL)) { Die "Visual C++ runtime files not found: $APPLOCAL. Verify the UE 5.8 install in the Epic Games Launcher." }
    if (-not (Test-Path $ICON))     { Die "Icon not found: $ICON. Run: python Scripts\gen_store_assets.py winicon" }
    Info "UE_ROOT = $UE_ROOT"
}

function Preflight-Inno {
    $iscc = Find-Iscc
    if (-not $iscc) { Die "Inno Setup not found. Install it once: winget install JRSoftware.InnoSetup" }
    return $iscc
}

function Installer-Path { Join-Path $INSTALLER_DIR "Underwater-Hockey-Setup-$(Get-Version).exe" }

function Find-Uninstaller {
    $key = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}_is1"
    if (-not (Test-Path $key)) { return $null }
    return (Get-ItemProperty $key).UninstallString.Trim('"')
}

# ---------------------------------------------------------------------------- commands

function Cmd-Check {
    Say "Unreal"
    Preflight-Unreal
    Say "Inno Setup"
    Info "ISCC    = $(Preflight-Inno)"
    Say "Version"
    Info "Version = $(Get-Version)"
    Say "All good"
}

function Cmd-Package {
    Preflight-Unreal
    Say "BuildCookRun: Win64 / Shipping"
    Info "The first run compiles every shader and can take an hour. Later builds take a few minutes."
    # Start empty, so a file that left the game cannot stay in the installer.
    if (Test-Path $PACKAGE_DIR) { Remove-Item -Recurse -Force $PACKAGE_DIR }
    New-Item -ItemType Directory -Force -Path $ARCHIVE_ROOT | Out-Null

    # -applocaldirectory puts the Visual C++ runtime beside the game. The alternative, Unreal's
    # prerequisite installer, needs an administrator.
    $uatArgs = @(
        "BuildCookRun",
        "-project=$PROJECT",
        "-platform=Win64", "-clientconfig=Shipping",
        "-build", "-cook", "-stage", "-package", "-archive",
        "-archivedirectory=$ARCHIVE_ROOT",
        "-applocaldirectory=$APPLOCAL",
        "-pak", "-iostore", "-nodebuginfo",
        "-map=$MAP",
        "-nop4", "-utf8output"
    )
    # As in win_build_android.ps1: reuse the editor build the cook needs, when there is one.
    if (Test-Path (Join-Path $PROJECT_ROOT "Binaries\Win64\PoolSnorkelerEditor.target")) {
        $uatArgs += "-nocompileeditor"
    } else {
        Info "No editor build found in Binaries\Win64; compiling PoolSnorkelerEditor before the cook."
    }
    if ($env:EXTRA_UAT) { $uatArgs += $env:EXTRA_UAT.Split(" ") }

    & $RUNUAT @uatArgs
    if ($LASTEXITCODE -ne 0) { Die "BuildCookRun failed (exit $LASTEXITCODE). The first error line above is the one that matters." }
    Check-Package
    Say "Packaged: $PACKAGE_DIR"
}

function Check-Package {
    if (-not (Test-Path (Join-Path $PACKAGE_DIR "PoolSnorkeler.exe"))) { Die "No PoolSnorkeler.exe in $PACKAGE_DIR. Run: .\Scripts\win_build_windows.ps1 package" }
    if (-not (Get-ChildItem $PACKAGE_DIR -Recurse -Filter "vcruntime140.dll" | Select-Object -First 1)) {
        Die "The package has no vcruntime140.dll, so the game would not start on a PC without the Visual C++ runtime."
    }
}

function Cmd-Installer {
    $iscc = Preflight-Inno
    $version = Get-Version
    Check-Package
    Say "Installer $version"
    & $iscc /Q "/DAppVersion=$version" "/DSourceDir=$PACKAGE_DIR" "/DOutputDir=$INSTALLER_DIR" "/DIconFile=$ICON" $ISS
    if ($LASTEXITCODE -ne 0) { Die "Inno Setup failed (exit $LASTEXITCODE)." }
    $exe = Get-Item (Installer-Path)
    Say "Built $($exe.Name)"
    Info "path:   $($exe.FullName)"
    Info ("size:   {0:N1} MB" -f ($exe.Length / 1MB))
    Info "sha256: $((Get-FileHash $exe.FullName -Algorithm SHA256).Hash.ToLower())"
    Info "Next:   .\Scripts\win_build_windows.ps1 test"
}

function Cmd-Test {
    $setup = Installer-Path
    if (-not (Test-Path $setup)) { Die "No installer at $setup. Run: .\Scripts\win_build_windows.ps1 dist" }
    # The test uninstalls what it installs, so it must not run over a copy somebody uses.
    if (Find-Uninstaller) { Die "$APP_NAME is already installed. Uninstall it in Settings > Apps first; this test removes what it installs." }

    $dir = Join-Path $env:TEMP "UnderwaterHockeyInstallTest"
    if (Test-Path $dir) { Die "$dir is left over from an earlier test. Delete it first." }
    $problem = $null

    Say "Installing to $dir"
    $p = Start-Process $setup -ArgumentList "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/TASKS=", "/DIR=`"$dir`"" -Wait -PassThru
    if ($p.ExitCode -ne 0) { Die "The installer failed (exit $($p.ExitCode))." }

    Say "Starting the game for 30 seconds"
    # PoolSnorkeler.exe only starts the real game process, so look for that one by its path.
    $game = Join-Path $dir "PoolSnorkeler\Binaries\Win64\PoolSnorkeler-Win64-Shipping.exe"
    Start-Process (Join-Path $dir "PoolSnorkeler.exe") -ArgumentList "-windowed", "-ResX=1280", "-ResY=720" | Out-Null
    Start-Sleep -Seconds 30
    $running = @(Get-Process -Name "PoolSnorkeler-Win64-Shipping" -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $game })
    if ($running.Count -eq 0) { $problem = "The game was not running 30 seconds after it started." }
    elseif ($running[0].MainWindowHandle -eq 0) { $problem = "The game was running but had no window." }
    else { Info "running, window '$($running[0].MainWindowTitle)'" }
    $running | Stop-Process -Force
    # A stopped game can take several seconds to exit, and the uninstaller cannot delete files still in use.
    for ($i = 0; $i -lt 60 -and (Get-Process -Name "PoolSnorkeler*" -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$dir\*" }); $i++) { Start-Sleep -Seconds 1 }

    Say "Uninstalling"
    $un = Find-Uninstaller
    if (-not $un) { Die "The installer left no uninstall entry. Delete $dir by hand." }
    Start-Process $un -ArgumentList "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART" -Wait
    # The uninstaller finishes from a temporary copy of itself after the first process ends.
    for ($i = 0; $i -lt 30 -and ((Test-Path $dir) -or (Find-Uninstaller)); $i++) { Start-Sleep -Seconds 1 }
    if (Test-Path $dir) { Die "The uninstaller left files in $dir." }
    if (Find-Uninstaller) { Die "The uninstaller left its entry in Settings > Apps." }

    if ($problem) { Die $problem }
    Say "Installed, started and uninstalled"
}

function Cmd-Clean {
    Say "Cleaning Windows build output"
    foreach ($p in @((Join-Path $PROJECT_ROOT "Saved\StagedBuilds\Windows"), $PACKAGE_DIR, $INSTALLER_DIR)) {
        if (Test-Path $p) { Info "remove $p"; Remove-Item -Recurse -Force $p }
    }
    Info "Saved\Cooked\Windows is kept (it is the slow part)."
}

switch ($Command.ToLower()) {
    "check"     { Cmd-Check }
    "package"   { Cmd-Package }
    "installer" { Cmd-Installer }
    "dist"      { Preflight-Inno | Out-Null; Cmd-Package; Cmd-Installer }
    "test"      { Cmd-Test }
    "clean"     { Cmd-Clean }
    default     { Get-Help $PSCommandPath; exit 1 }
}
