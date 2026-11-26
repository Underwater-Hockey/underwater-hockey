<#
win_build_android.ps1 - build, package and install PoolSnorkeler for Android, on Windows.

  .\Scripts\win_build_android.ps1 check      check the Android SDK/NDK/JDK, keystore and passwords
  .\Scripts\win_build_android.ps1 devices    list phones adb can see
  .\Scripts\win_build_android.ps1 dev        Development .apk (default) - the iteration build
  .\Scripts\win_build_android.ps1 install    install the newest .apk on the connected phone
  .\Scripts\win_build_android.ps1 run        dev, then install
  .\Scripts\win_build_android.ps1 dist       Shipping, signed .aab for Google Play
  .\Scripts\win_build_android.ps1 clean      delete Android build output (keeps the cook)

Or double-click Scripts\win_build_android.bat, which runs "dev".

Override the defaults with environment variables first, e.g.
  $env:UE_ROOT = "D:\Epic\UE_5.8"; .\Scripts\win_build_android.ps1 dev

Full procedure and the Play Console steps: docs/android_play_release.md
This is the Android twin of Scripts/mac_build_ios.sh.
#>

param([string]$Command = "dev")

$ErrorActionPreference = "Stop"

# ---------------------------------------------------------------------------- config

$UE_ROOT      = if ($env:UE_ROOT)      { $env:UE_ROOT }      else { "C:\Program Files\Epic Games\UE_5.8" }
$PROJECT_ROOT = if ($env:PROJECT_ROOT) { $env:PROJECT_ROOT } else { (Resolve-Path (Join-Path $PSScriptRoot "..")).Path }
$PROJECT      = if ($env:PROJECT)      { $env:PROJECT }      else { Join-Path $PROJECT_ROOT "PoolSnorkeler.uproject" }
$CONFIG       = if ($env:CONFIG)       { $env:CONFIG }       else { "Development" }
$ARCHIVE_DIR  = if ($env:ARCHIVE_DIR)  { $env:ARCHIVE_DIR }  else { Join-Path $PROJECT_ROOT "Archive\Android" }
$MAP          = "/Game/Pool/Maps/PoolLevel"
$PACKAGE      = "com.underwaterhockey.poolsnorkeler"   # must match PackageName in DefaultEngine.ini
$KEYSTORE     = Join-Path $PROJECT_ROOT "Build\Android\poolsnorkeler-upload.keystore"
$USER_INI     = Join-Path $PROJECT_ROOT "Config\UserEngine.ini"
$ENGINE_INI   = Join-Path $PROJECT_ROOT "Config\DefaultEngine.ini"
$RUNUAT       = Join-Path $UE_ROOT "Engine\Build\BatchFiles\RunUAT.bat"

# ---------------------------------------------------------------------------- helpers

function Say($m)  { Write-Host ""; Write-Host "=== $m" -ForegroundColor Cyan }
function Info($m) { Write-Host "    $m" }
function Die($m)  { Write-Host ""; Write-Host "ERROR: $m" -ForegroundColor Red; Write-Host ""; exit 1 }

function Get-IniValue($path, $key) {
    if (-not (Test-Path $path)) { return $null }
    $line = Select-String -Path $path -Pattern "^\s*$key=(.*)$" | Select-Object -Last 1
    if ($line) { return $line.Matches[0].Groups[1].Value.Trim() } else { return $null }
}

function Find-Adb {
    $cands = @()
    if ($env:ANDROID_HOME)     { $cands += Join-Path $env:ANDROID_HOME "platform-tools\adb.exe" }
    if ($env:ANDROID_SDK_ROOT) { $cands += Join-Path $env:ANDROID_SDK_ROOT "platform-tools\adb.exe" }
    $cands += Join-Path $env:LOCALAPPDATA "Android\Sdk\platform-tools\adb.exe"
    foreach ($c in $cands) { if (Test-Path $c) { return $c } }
    $onPath = Get-Command adb -ErrorAction SilentlyContinue
    if ($onPath) { return $onPath.Source }
    return $null
}

function Preflight-Common {
    if (-not (Test-Path $UE_ROOT)) { Die "UE_ROOT not found: $UE_ROOT`n    Install UE 5.8 with the Android target platform, or set `$env:UE_ROOT." }
    if (-not (Test-Path $RUNUAT))  { Die "RunUAT.bat not found under $UE_ROOT. UE_ROOT should be the folder that contains Engine\." }
    if (-not (Test-Path $PROJECT)) { Die "Project not found: $PROJECT" }
}

function Resolve-AndroidEnv {
    # SetupAndroid.bat normally sets these, but it can stop part-way. Fall back to the default
    # Android Studio locations so a half-finished setup still builds. Set for this process only;
    # UAT/UBT inherit them.
    if (-not $env:ANDROID_HOME -and -not $env:ANDROID_SDK_ROOT) {
        $sdk = Join-Path $env:LOCALAPPDATA "Android\Sdk"
        if (Test-Path $sdk) { $env:ANDROID_HOME = $sdk; Info "ANDROID_HOME not set; using $sdk" }
    }
    $sdkRoot = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { $env:ANDROID_SDK_ROOT }
    if (-not $env:NDKROOT -and -not $env:NDK_ROOT -and $sdkRoot) {
        $ndkDir = Join-Path $sdkRoot "ndk"
        if (Test-Path $ndkDir) {
            $ndk = Get-ChildItem $ndkDir -Directory | Sort-Object { [version]($_.Name -replace '[^0-9.].*$','') } -Descending -ErrorAction SilentlyContinue | Select-Object -First 1
            if ($ndk) { $env:NDKROOT = $ndk.FullName; Info "NDKROOT not set; using $($ndk.FullName)" }
        }
    }
    if (-not $env:JAVA_HOME) {
        $jbr = "C:\Program Files\Android\Android Studio\jbr"
        if (Test-Path $jbr) { $env:JAVA_HOME = $jbr; Info "JAVA_HOME not set; using $jbr" }
    }
}

function Preflight-Toolchain {
    Resolve-AndroidEnv
    $missing = @()
    if (-not $env:ANDROID_HOME -and -not $env:ANDROID_SDK_ROOT) { $missing += "ANDROID_HOME" }
    if (-not $env:NDKROOT -and -not $env:NDK_ROOT)              { $missing += "NDKROOT" }
    if (-not $env:JAVA_HOME)                                     { $missing += "JAVA_HOME" }
    if ($missing.Count -gt 0) {
        Die ("Android toolchain not set up (missing: " + ($missing -join ", ") + ").`n" +
             "    1. Install Android Studio and open it once (it installs the SDK).`n" +
             "    2. Close it and run the engine's setup script, which installs the exact NDK/SDK/JDK UE 5.8 wants`n" +
             "       and sets these variables:`n" +
             "         `"$UE_ROOT\Engine\Extras\Android\SetupAndroid.bat`"`n" +
             "    3. Open a NEW PowerShell window so the variables are picked up.`n" +
             "    If NDKROOT is the only one missing, the NDK did not install: re-run SetupAndroid.bat, or tick`n" +
             "    'NDK (Side by side)' in Android Studio > SDK Manager > SDK Tools.`n" +
             "    See docs/android_play_release.md, 'One-time setup'.")
    }
    Info "ANDROID_HOME = $(if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { $env:ANDROID_SDK_ROOT })"
    Info "NDKROOT      = $(if ($env:NDKROOT) { $env:NDKROOT } else { $env:NDK_ROOT })"
    Info "JAVA_HOME    = $env:JAVA_HOME"
}

function Preflight-Signing {
    if (-not (Test-Path $KEYSTORE)) {
        Die ("Upload keystore not found: $KEYSTORE`n" +
             "    Create it once (docs/android_play_release.md, 'Upload key'):`n" +
             "      cd `"$PROJECT_ROOT\Build\Android`"`n" +
             "      keytool -genkeypair -v -keystore poolsnorkeler-upload.keystore -alias poolsnorkeler-upload -keyalg RSA -keysize 2048 -validity 10000")
    }
    $sp = Get-IniValue $USER_INI "KeyStorePassword"
    $kp = Get-IniValue $USER_INI "KeyPassword"
    if (-not $sp -or -not $kp -or $sp.StartsWith("<") -or $kp.StartsWith("<")) {
        Die ("Signing passwords not set in Config\UserEngine.ini.`n" +
             "    Copy Config\UserEngine.ini.example to Config\UserEngine.ini and fill in both passwords.`n" +
             "    (That file is gitignored. Never put them in DefaultEngine.ini.)")
    }
    $committed = Get-IniValue $ENGINE_INI "KeyStorePassword"
    if ($committed) {
        Die ("Config\DefaultEngine.ini has a KeyStorePassword in it - probably saved from Project Settings.`n" +
             "    Blank it out (KeyStorePassword= and KeyPassword=) before committing; the passwords belong in Config\UserEngine.ini.")
    }
    Info "Keystore     = $KEYSTORE"
    Info "Passwords    = Config\UserEngine.ini (gitignored)"
}

function Ensure-Icons {
    # Launcher icons are generated, not committed (Scripts/gen_store_assets.py, Pillow).
    $icon = Join-Path $PROJECT_ROOT "Build\Android\res\drawable\icon.png"
    if (Test-Path $icon) { return }
    Say "Generating launcher icons"
    $py = Get-Command python -ErrorAction SilentlyContinue
    if (-not $py) { $py = Get-Command py -ErrorAction SilentlyContinue }
    if (-not $py) {
        Info "Python not found: the build will use UE's default icon. Install Python + Pillow and run"
        Info "  python Scripts\gen_store_assets.py"
        return
    }
    & $py.Source (Join-Path $PROJECT_ROOT "Scripts\gen_store_assets.py")
    if ($LASTEXITCODE -ne 0) { Info "Icon generation failed (pip install pillow?). Continuing with UE's default icon." }
}

function Newest-Output($pattern) {
    $dirs = @($ARCHIVE_DIR, (Join-Path $PROJECT_ROOT "Binaries\Android")) | Where-Object { Test-Path $_ }
    if ($dirs.Count -eq 0) { return $null }
    Get-ChildItem -Path $dirs -Recurse -Filter $pattern -File -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1
}

function Run-BuildCookRun($clientConfig, [string[]]$extra) {
    Say "BuildCookRun: Android / $clientConfig"
    Info "project : $PROJECT"
    Info "archive : $ARCHIVE_DIR"
    Info ""
    Info "The first run compiles every material's Vulkan and ES 3.1 shaders and cooks the level."
    Info "Expect 30-90 minutes. Later builds reuse the DDC and take a few minutes."
    New-Item -ItemType Directory -Force -Path $ARCHIVE_DIR | Out-Null

    # -cookflavor=ASTC matches bMultiTargetFormat_ASTC in DefaultEngine.ini.
    # -pak -iostore matches UsePakFile / bUseIoStore in Config/DefaultGame.ini.
    $uatArgs = @(
        "BuildCookRun",
        "-project=$PROJECT",
        "-platform=Android", "-cookflavor=ASTC",
        "-clientconfig=$clientConfig",
        "-build", "-cook", "-stage", "-package", "-archive",
        "-archivedirectory=$ARCHIVE_DIR",
        "-pak", "-iostore",
        "-map=$MAP",
        "-nop4", "-utf8output"
    ) + $extra
    # The cook runs the project's editor build. Reuse it when it exists; on a fresh checkout (no
    # Binaries\Win64\PoolSnorkelerEditor.target yet) let UAT compile it first.
    $editorReceipt = Join-Path $PROJECT_ROOT "Binaries\Win64\PoolSnorkelerEditor.target"
    if (Test-Path $editorReceipt) {
        $uatArgs += "-nocompileeditor"
    } else {
        Info "No editor build found in Binaries\Win64; compiling PoolSnorkelerEditor before the cook."
    }
    if ($env:EXTRA_UAT) { $uatArgs += $env:EXTRA_UAT.Split(" ") }

    & $RUNUAT @uatArgs
    if ($LASTEXITCODE -ne 0) { Die "BuildCookRun failed (exit $LASTEXITCODE). Read the log above; the first error line is the one that matters." }
}

# ---------------------------------------------------------------------------- commands

function Cmd-Check {
    Preflight-Common
    Say "Toolchain"
    Preflight-Toolchain
    Say "Signing"
    Preflight-Signing
    Say "Version"
    Info "StoreVersion (versionCode) = $(Get-IniValue $ENGINE_INI 'StoreVersion')"
    Info "VersionDisplayName         = $(Get-IniValue $ENGINE_INI 'VersionDisplayName')"
    Say "All good"
}

function Cmd-Devices {
    $adb = Find-Adb
    if (-not $adb) { Die "adb not found. Install Android Studio (it ships platform-tools) and run SetupAndroid.bat." }
    Say "Connected devices"
    & $adb devices -l
    Info ""
    Info "If the phone is missing or 'unauthorized':"
    Info "  - Settings > About phone > tap Build number 7 times to unlock Developer options"
    Info "  - Settings > Developer options > USB debugging: On"
    Info "  - plug in, unlock the phone and accept the 'Allow USB debugging?' prompt"
}

function Cmd-Dev {
    Preflight-Common
    Preflight-Toolchain
    Ensure-Icons
    Run-BuildCookRun $CONFIG @()
    $apk = Newest-Output "*.apk"
    Say "Build finished"
    if ($apk) { Info "apk: $($apk.FullName)" } else { Info "No .apk found under $ARCHIVE_DIR - check the log." }
    Info "Next: .\Scripts\win_build_android.ps1 install"
}

function Cmd-Dist {
    Preflight-Common
    Preflight-Toolchain
    Preflight-Signing
    $ver = Get-IniValue $ENGINE_INI "StoreVersion"
    Say "Google Play build (Shipping, signed .aab), versionCode $ver"
    Info "Play refuses a versionCode it has already seen. If $ver was uploaded before, stop now,"
    Info "raise StoreVersion in Config\DefaultEngine.ini, and run this again."
    Info ""
    Info "Shipping compiles OUT the console and every Exec command (AddBot, SetFormation, ResetMatch)."
    Info "The game-mode defaults (OpponentBotCount / TeammateBotCount / RefereeCount) are what players get."
    Ensure-Icons
    Run-BuildCookRun "Shipping" @("-distribution")
    $aab = Newest-Output "*.aab"
    Say "Build finished"
    if ($aab) {
        Info "aab:  $($aab.FullName)"
        Info ("size: {0:N1} MB" -f ($aab.Length / 1MB))
        Info ""
        Info "Next: upload it in Play Console > Test and release > (track) > Create new release."
    } else {
        Info "No .aab found. Check bEnableBundle=True in Config\DefaultEngine.ini and the log above."
    }
}

function Cmd-Install {
    $adb = Find-Adb
    if (-not $adb) { Die "adb not found. Install Android Studio and run SetupAndroid.bat." }
    # The build makes one .apk per CPU type (arm64 for phones, x64 for the emulator). Installing the
    # wrong one starts and crashes immediately, so pick by the connected device's ABI.
    $abi = (& $adb shell getprop ro.product.cpu.abi 2>$null | Out-String).Trim()
    if (-not $abi) { Die "No phone or emulator found. Run '.\Scripts\win_build_android.ps1 devices' first." }
    $pattern = if ($abi -like "x86_64*") { "*-x64_universal.apk" } elseif ($abi -like "arm64*") { "*-arm64_universal.apk" } else { "*.apk" }
    $apk = Newest-Output $pattern
    if (-not $apk) { $apk = Newest-Output "*.apk" }
    if (-not $apk) { Die "No .apk found. Build one first: .\Scripts\win_build_android.ps1 dev" }
    Say "Installing $($apk.Name) for $abi"
    & $adb install -r "$($apk.FullName)"
    if ($LASTEXITCODE -ne 0) {
        Die ("adb install failed. If it says INSTALL_FAILED_UPDATE_INCOMPATIBLE, a build signed with a different`n" +
             "    key is installed (e.g. the Play version). Remove it first:  adb uninstall $PACKAGE")
    }
    # The Android Studio emulator's Vulkan driver (gfxstream) trips a VulkanRHI assertion at the first
    # pipeline. On an x86_64 emulator, hand the game -OpenGL through UECommandLine.txt (Development
    # builds read it) so it runs on OpenGL ES 3.1. On a phone, remove the file so Vulkan is used.
    $cmdDir = "/sdcard/Android/data/$PACKAGE/files/UnrealGame/PoolSnorkeler"
    if ($abi -like "x86_64*") {
        & $adb shell "mkdir -p $cmdDir && echo '../../../PoolSnorkeler/PoolSnorkeler.uproject -OpenGL' > $cmdDir/UECommandLine.txt" | Out-Null
        Info "Emulator: forcing OpenGL ES (Vulkan in the emulator is unreliable)"
    } else {
        & $adb shell "rm -f $cmdDir/UECommandLine.txt" 2>$null | Out-Null
    }
    & $adb shell am force-stop $PACKAGE | Out-Null
    & $adb shell monkey -p $PACKAGE -c android.intent.category.LAUNCHER 1 | Out-Null
    Say "Installed and launched. Four fingers on the screen opens the console in a Development build."
}

function Cmd-Clean {
    Preflight-Common
    Say "Cleaning Android build output"
    foreach ($d in @("Intermediate\Android", "Intermediate\Build\Android", "Saved\StagedBuilds\Android", "Binaries\Android")) {
        $p = Join-Path $PROJECT_ROOT $d
        if (Test-Path $p) { Info "remove $p"; Remove-Item -Recurse -Force $p }
    }
    if (Test-Path $ARCHIVE_DIR) { Info "remove $ARCHIVE_DIR"; Remove-Item -Recurse -Force $ARCHIVE_DIR }
    Info "Saved\Cooked\Android_ASTC is kept (it is the slow part). Delete it by hand if you suspect a stale cook."
}

switch ($Command.ToLower()) {
    "check"   { Cmd-Check }
    "devices" { Cmd-Devices }
    "dev"     { Cmd-Dev }
    "build"   { Cmd-Dev }
    "install" { Cmd-Install }
    "run"     { Cmd-Dev; Cmd-Install }
    "dist"    { Cmd-Dist }
    "clean"   { Cmd-Clean }
    default   { Get-Help $PSCommandPath; exit 1 }
}
