@echo off
rem ARK Mobile Dev Kit: opens the ShooterGame project in Unreal Engine 4.17.
rem OPENSSL_ia32cap: UE 4.17's OpenSSL crashes on newer Intel CPUs (SHA extensions); this mask hides them.
set OPENSSL_ia32cap=~0x20000000
set UE=
for /f "usebackq delims=" %%i in (`powershell -NoProfile -Command "try { ((Get-Content \"$env:ProgramData\Epic\UnrealEngineLauncher\LauncherInstalled.dat\" -Raw | ConvertFrom-Json).InstallationList | Where-Object AppName -eq 'UE_4.17').InstallLocation } catch {}"`) do set UE=%%i
if "%UE%"=="" set UE=C:\Program Files\Epic Games\UE_4.17
if not exist "%UE%\Engine\Binaries\Win64\UE4Editor.exe" (
  echo Unreal Engine 4.17 not found: install it from the Epic Games Launcher.
  pause
  exit /b 1
)
start "" "%UE%\Engine\Binaries\Win64\UE4Editor.exe" "%~dp0ShooterGame\ShooterGame.uproject"
