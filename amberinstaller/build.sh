#!/usr/bin/env bash
# AmberInstaller APK without Gradle: aapt2 -> javac -> d8 -> zipalign -> apksigner.
#   SDK=<folder with android-14 build tools, android-34 platform, jdk-17*>  (default C:/Android/sdk)
#   KEYSTORE / KS_PASS: the signing key (created on first build; keep it: updates need the same key)
set -euo pipefail
cd "$(dirname "$0")"
SDK=${SDK:-/c/Android/sdk}
BT=$SDK/android-14
JAR=$SDK/android-34/android.jar
J=$(ls -d "$SDK"/jdk-17*)/bin
VER_CODE=${VER_CODE:-1}; VER_NAME=${VER_NAME:-1.0.0}
KEYSTORE=${KEYSTORE:-amber.keystore}; KS_PASS=${KS_PASS:-ambermodding}

rm -rf build && mkdir -p build/gen build/classes build/dex
"$BT/aapt2" compile --dir res -o build/res.zip
"$BT/aapt2" link -I "$JAR" --manifest AndroidManifest.xml build/res.zip \
  --java build/gen --min-sdk-version 24 --target-sdk-version 34 \
  --version-code "$VER_CODE" --version-name "$VER_NAME" -o build/app.unaligned.apk
"$J/javac" -encoding UTF-8 -Xlint:-options -source 8 -target 8 -bootclasspath "$JAR" -cp "$BT/core-lambda-stubs.jar" -d build/classes \
  $(find src build/gen -name '*.java')
"$J/java" -cp "$BT/lib/d8.jar" com.android.tools.r8.D8 --release --min-api 24 --lib "$JAR" \
  --output build/dex $(find build/classes -name '*.class')
(cd build/dex && "$BT/aapt" add ../app.unaligned.apk classes.dex >/dev/null)
"$BT/zipalign" -f -p 4 build/app.unaligned.apk build/app.aligned.apk
[ -f "$KEYSTORE" ] || "$J/keytool" -genkeypair -keystore "$KEYSTORE" -alias amber \
  -keyalg RSA -keysize 2048 -validity 10000 -storepass "$KS_PASS" -keypass "$KS_PASS" \
  -dname "CN=AmberModding" >/dev/null 2>&1
"$J/java" -jar "$BT/lib/apksigner.jar" sign --ks "$KEYSTORE" --ks-pass "pass:$KS_PASS" \
  --key-pass "pass:$KS_PASS" --out "build/AmberInstaller-$VER_NAME.apk" build/app.aligned.apk
ls -la "build/AmberInstaller-$VER_NAME.apk"
