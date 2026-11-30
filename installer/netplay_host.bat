@echo off
chcp 65001 >nul
rem Netplay host on MuMu: connects UDP port 7777 of this PC (LAN, Radmin VPN, ...) to the game in the emulator.
rem Keep the window open while you host. Options: --serial 127.0.0.1:16416 for another MuMu instance.
python "%~dp0installer\netplay\netplay_relay.py" %*
pause
