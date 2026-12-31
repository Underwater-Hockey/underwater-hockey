# Windows build and installer

One command packages the game for Windows and wraps it in an installer. It runs on a Windows PC with
Unreal Engine 5.8, because the game cannot be packaged without it.

| What | Where |
| --- | --- |
| Build script | `Scripts/win_build_windows.ps1` (or double-click `Scripts/win_build_windows.bat`) |
| Installer definition (Inno Setup) | `Scripts/windows_installer.iss` |
| Version | `VersionInfo` in `Config/DefaultEngine.ini`, shared with the App Store build; `$env:VERSION` overrides it |
| Icon of the game and the installer | `Build/Windows/Application.ico`, drawn by `python Scripts/gen_store_assets.py winicon` |
| Output (gitignored) | `Archive\Windows` and `Archive\WindowsInstaller\Underwater-Hockey-Setup-<version>.exe` |

## One-time setup

1. Run `setup.bat`, which needs UE 5.8 and Visual Studio 2022.
2. Install Inno Setup: `winget install JRSoftware.InnoSetup`.
3. Check both: `.\Scripts\win_build_windows.ps1 check`.

## Each build

1. Raise `VersionInfo` if this version was already given to players.
2. Run `.\Scripts\win_build_windows.ps1`. The first run compiles every shader and can take an hour.
3. Run `.\Scripts\win_build_windows.ps1 test`. It installs the game silently into a temporary folder,
   starts it for 30 seconds, uninstalls it and checks that nothing is left. It refuses to run when
   the game is already installed, because it would remove that copy.

Other commands: `package`, `installer` (from the newest package) and `clean`.

## What the player gets

- An installer for 64-bit Windows 10 (1809) or later. It installs for the current user only, so it never asks for an
  administrator. It adds a Start menu entry, an optional desktop shortcut and an uninstall entry.
- The Visual C++ runtime sits beside the game, so nothing else has to be installed. Unreal's own
  prerequisite installer is left out because it needs an administrator.
- A newer installer updates the game in place. Settings live in `%LOCALAPPDATA%\PoolSnorkeler`, and
  neither an update nor an uninstall removes them.

## Limits

- The installer is not signed. Windows SmartScreen warns about an unknown publisher until the file is
  signed with a code-signing certificate, which costs money.
- The game has no quit button. Players close it with Alt+F4.
- The installer is not published anywhere by the script. Releases are the owner's
  ([GOVERNANCE.md](../GOVERNANCE.md)).
