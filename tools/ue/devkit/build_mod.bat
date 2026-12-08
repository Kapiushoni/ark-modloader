@echo off
chcp 65001 >nul
rem ARK Mobile Dev Kit: build_mod.bat <folder in Content/Mods>   (example: build_mod.bat TestItem)
rem Cooks the folder for Android, packs it and adds ModSources\<folder> -> Mods\<mod id>, ready for ArkMods.
if "%~1"=="" (
  echo usage: build_mod.bat ^<folder in Content/Mods^>
  pause
  exit /b 1
)
"%~dp0Tools\arkdevkit\arkdevkit.exe" build %*
pause
