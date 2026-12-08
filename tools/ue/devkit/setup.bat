@echo off
chcp 65001 >nul
rem ARK Mobile Dev Kit: once, after putting the game's .obb files into the Game folder.
rem Makes editor stand-ins of every game blueprint (items, dinos, structures...) with their icons.
"%~dp0Tools\arkdevkit\arkdevkit.exe" setup %*
pause
