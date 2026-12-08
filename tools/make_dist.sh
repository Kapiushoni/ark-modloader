#!/usr/bin/env bash
# Builds dist/ArkModLoader-<version>/ (+ .zip): loader, bundled mods, Windows installer.
set -euo pipefail
cd "$(dirname "$0")/.."
VER=$(grep -oE 'kVersion = "[0-9.]+"' loader/src/main.cpp | grep -oE '[0-9.]+')
OUT=dist/ArkModLoader-$VER
cmake --build loader/build >/dev/null
rm -rf "$OUT" "$OUT.zip"
mkdir -p "$OUT/files" "$OUT/mods" "$OUT/installer"
cp loader/build/libarkmodloader.so "$OUT/files/"
PY=""; for c in python3 python; do "$c" -c "import zipfile" 2>/dev/null && { PY=$c; break; }; done  # skips the Windows Store stub
# Bundled mods, one folder each (mods/<id>/mod.json ...).
"$PY" -I tools/stage_mods.py "$OUT/mods" $(cat tools/bundled_mods.txt) >/dev/null
cp installer/patch_needed.py "$OUT/installer/"
# PowerShell 5.1 needs a UTF-8 BOM to read Cyrillic; cmd wants CRLF in .bat files.
printf '\xEF\xBB\xBF' > "$OUT/installer/install.ps1"; sed 's/$/\r/' installer/install.ps1 >> "$OUT/installer/install.ps1"
mkdir -p "$OUT/installer/netplay"
cp tools/netplay/mumu.py tools/netplay/netplay_relay.py tools/netplay/netplay_join.py tools/netplay/dedicated.py tools/netplay/udptun-x86_64 tools/netplay/udptun-arm64 "$OUT/installer/netplay/"
for b in install uninstall netplay_host netplay_join dedicated_server; do sed 's/$/\r/' installer/$b.bat > "$OUT/$b.bat"; done
sed 's/$/\r/' installer/README.txt > "$OUT/README.txt"
cp loader/angelscript/LICENSE "$OUT/files/ANGELSCRIPT_LICENSE.txt"
echo "$VER" > "$OUT/VERSION"
cp LICENSE "$OUT/LICENSE.txt"
"$PY" -I tools/zipdir.py "$OUT" "$OUT.zip" --prefix "ArkModLoader-$VER" >/dev/null
echo "built $OUT and $OUT.zip"; ls -la "$OUT" "$OUT"/*/
