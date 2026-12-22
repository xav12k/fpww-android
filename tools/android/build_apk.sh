#!/bin/sh
# Builds the APK without Gradle: aapt2 (resources), javac + d8 (our Java and SDL3's), the native libraries, zipalign and
# apksigner.
#   ANDROID_HOME=<sdk> sh tools/android/build_apk.sh <libs folder> <folder with the .so files> <out.apk>
#   env: PUBLIC=1: the APK for everybody (updates from GitHub; the .so must hold no converted game code: checked here)
#        VERSION (0.1), VERSION_CODE (1), KEYSTORE and KEYPASS (else a throw-away debug key)
set -e
L=$1; SO=$2; APK=$3
cd "$(dirname "$0")/../.."
BT=$(ls -d "$ANDROID_HOME"/build-tools/3[4-9]* | sort -V | tail -1); JAR=$(ls -d "$ANDROID_HOME"/platforms/android-3[4-9]/android.jar | sort -V | tail -1)
W=$(mktemp -d); mkdir -p "$W/gen" "$W/classes" "$W/sdl"
VERSION=${VERSION:-0.1}; VERSION_CODE=${VERSION_CODE:-1}
cp -r android/assets "$W/assets"; cp -r android/res "$W/res"
if [ -n "$PUBLIC" ]; then
  [ "$(stat -c %s "$SO/libmain.so")" -lt 12000000 ] || { echo "libmain.so is too large: converted game code inside?"; exit 1; }
  echo "$VERSION" > "$W/assets/public.txt"
  sed -i 's#<string name="app_name">.*</string>#<string name="app_name">FPW Android</string>#' "$W/res/values/strings.xml"
  grep -q "FPW Android" "$W/res/values/strings.xml"
fi
"$BT/aapt2" compile --dir "$W/res" -o "$W/res.zip"
"$BT/aapt2" link -o "$W/base.apk" -I "$JAR" --manifest android/AndroidManifest.xml --java "$W/gen" -A "$W/assets" \
  --min-sdk-version 29 --target-sdk-version 34 --version-code "$VERSION_CODE" --version-name "$VERSION" "$W/res.zip"
cp -r "$L/sdl-java/." "$W/sdl/"
# the thread that runs the game: translated code needs more stack than a Java thread's 1 MB
sed -i 's/new Thread(new SDLMain(), "SDLThread")/new Thread(null, new SDLMain(), "SDLThread", 64L << 20)/' "$W/sdl/org/libsdl/app/SDLActivity.java"
grep -q '64L << 20' "$W/sdl/org/libsdl/app/SDLActivity.java"
find android/java "$W/sdl" "$W/gen" -name '*.java' > "$W/sources.txt"
javac -nowarn --release 17 -classpath "$JAR" -d "$W/classes" @"$W/sources.txt" 2>&1 | grep -v "^Note:" || true
"$BT/d8" --release --min-api 29 --lib "$JAR" --output "$W" $(find "$W/classes" -name '*.class')
mkdir -p "$W/apk/lib/arm64-v8a"; cp "$SO"/*.so "$W/apk/lib/arm64-v8a/"; cp "$W/classes.dex" "$W/apk/"
cp "$W/base.apk" "$W/unsigned.apk"
(cd "$W/apk" && zip -q -r -6 "$W/unsigned.apk" classes.dex lib)
"$BT/zipalign" -f -P 16 4 "$W/unsigned.apk" "$W/aligned.apk"
if [ -z "$KEYSTORE" ]; then
  KEYSTORE=$W/debug.p12; KEYPASS=android
  keytool -genkeypair -storetype PKCS12 -keystore "$KEYSTORE" -storepass android -alias debug -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=debug" > /dev/null 2>&1
fi
"$BT/apksigner" sign --ks "$KEYSTORE" --ks-type PKCS12 --ks-pass "pass:$KEYPASS" --out "$APK" "$W/aligned.apk"
"$BT/apksigner" verify "$APK"; ls -la "$APK"; rm -rf "$W"
