#!/usr/bin/env bash
# Deploy loader into the installed ARK Mobile on MuMu (root), restart the game, show loader log.
# usage: tools/deploy.sh [wait_seconds]   |   tools/deploy.sh --restore
set -euo pipefail
export MSYS_NO_PATHCONV=1
cd "$(dirname "$0")/.."

ADB="/c/Program Files/Netease/MuMuPlayer/nx_main/adb.exe"
S=${SERIAL:-127.0.0.1:16384}
PKG=com.studiowildcard.wardrumstudios.ark
"$ADB" connect $S >/dev/null
LIBDIR=$("$ADB" -s $S shell "su -c 'dirname \$(pm path $PKG | head -1 | cut -d: -f2)'" | tr -d '\r')/lib/arm64
sh_su() { "$ADB" -s $S shell "su -c '$1'"; }

install_lib() {  # local_path name
  "$ADB" -s $S push "$1" "/data/local/tmp/$2" >/dev/null
  sh_su "cp /data/local/tmp/$2 $LIBDIR/$2 && chown system:system $LIBDIR/$2 && chmod 755 $LIBDIR/$2 && chcon u:object_r:apk_data_file:s0 $LIBDIR/$2 && rm /data/local/tmp/$2"
}

sh_su "am force-stop $PKG"
if [[ "${1:-}" == "--restore" ]]; then
  install_lib backup/libgnustl_shared.so.orig libgnustl_shared.so
  sh_su "rm -f $LIBDIR/libarkmodloader.so"
  echo "restored original libs"; exit 0
fi

install_lib loader/build/libarkmodloader.so libarkmodloader.so
install_lib work/libgnustl_shared.so libgnustl_shared.so

MODS=/sdcard/Android/data/$PKG/files/ArkMods
"$ADB" -s $S shell mkdir -p $MODS
# Old single-file mods (before 1.0) would only be reported as ignored: remove them.
"$ADB" -s $S shell "cd $MODS && rm -f *.so *.lua"
STAGE=loader/build/stage
rm -rf "$STAGE"; mkdir -p "$STAGE"
PY=""; for c in python3 python; do "$c" -c "import json" 2>/dev/null && { PY=$c; break; }; done
for id in $("$PY" -I tools/stage_mods.py "$STAGE" ${DEPLOY_MODS:-} | tr -d '\r'); do
  # Replace the mod's files but keep its settings (*.ini).
  "$ADB" -s $S shell "mkdir -p $MODS/$id && cd $MODS/$id && find . -type f ! -name '*.ini' -delete"
done
# adb push cannot create sub-folders under Android/data on Android 11+ (chown fails on the
# FUSE mount): push to /data/local/tmp and copy from there.
"$ADB" -s $S shell rm -rf /data/local/tmp/arkml_stage
"$ADB" -s $S push "$STAGE" /data/local/tmp/arkml_stage >/dev/null
"$ADB" -s $S shell "cp -r /data/local/tmp/arkml_stage/. $MODS/ && rm -rf /data/local/tmp/arkml_stage"
echo "mods on device: $("$ADB" -s $S shell ls $MODS | tr -d '\r' | tr '\n' ' ')"

"$ADB" -s $S logcat -c
"$ADB" -s $S shell monkey -p $PKG -c android.intent.category.LAUNCHER 1 >/dev/null 2>&1
sleep "${1:-45}"
echo "--- pid: $("$ADB" -s $S shell pidof $PKG | tr -d '\r') ---"
"$ADB" -s $S logcat -d -s ArkModLoader:* DEBUG:* AndroidRuntime:E libc:F
