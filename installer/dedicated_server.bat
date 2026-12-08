@echo off
chcp 65001 >nul
rem ArkModLoader dedicated server: the game in a MuMu instance runs only as the server of the island
rem (hosts by itself, plays no one, draws nothing, saves every 10 minutes, restarted if it closes).
rem Keep the window open. Options: --serial 127.0.0.1:16416 --map M_TheIsland --max-players 10 --save-minutes 10 --port 7777
python "%~dp0installer\netplay\dedicated.py" %*
pause
