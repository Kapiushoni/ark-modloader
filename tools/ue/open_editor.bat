@echo off
rem Opens the ArkModLoader asset project (tools\ue\ShooterGame) in Unreal Engine 4.17.
rem OPENSSL_ia32cap: UE 4.17's OpenSSL crashes (UE4Editor-XMPP.dll, 0xC0000005) on newer Intel
rem CPUs that report SHA extensions; this mask hides them.
set OPENSSL_ia32cap=~0x20000000
set UE=C:\Program Files\Epic Games\UE_4.17\Engine\Binaries\Win64\UE4Editor.exe
if not exist "%UE%" (
  echo Unreal Engine 4.17 not found: install it from the Epic Games Launcher.
  pause
  exit /b 1
)
start "" "%UE%" "%~dp0ShooterGame\ShooterGame.uproject"
