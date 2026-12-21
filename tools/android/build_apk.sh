#!/bin/sh
# Builds the Android APK private/android/usfiv-pc.apk without Gradle: aapt2 (resources), javac + d8 (our Java and
# SDL3's), the native libraries from tools/android/build_native.sh, zipalign and apksigner (a local debug key).
# The home screen is the launcher in the game's own look (docs/mockups/launcher-game.html), drawn natively by
# LauncherMenu.java: no web page is packed, and no picture or font of the game either (they are made on the phone
# from the player's game folder: LauncherArt.java, MenuArt.java). The app icon comes from Imgs/Ícone.ico when present.
# The achievement toast's font, Poppins (SIL OFL, not the game's), goes in as assets/fonts/ with its licence.
# usage: sh tools/android/build_apk.sh            (run tools/android/build_native.sh first)
set -e
SDK=${SDK:-$HOME/Android/Sdk}
BT=$SDK/build-tools/35.0.0
JAR=$SDK/platforms/android-35/android.jar
JDK=${JDK:-$(ls -d $HOME/.local/jdk/jdk-21* 2>/dev/null | head -1)}   # a JDK 17 or newer (javac, d8, apksigner)
SDL3_SRC=${SDL3_SRC:-$PWD/private/deps/SDL3-3.4.0}   # its Java (zlib)
W=private/android/apk
export PATH="$JDK/bin:$PATH"   # d8 and apksigner run on Java
rm -rf $W; mkdir -p $W/res $W/gen $W/classes $W/compiled $W/assets
VERSION=1.1
VERSION_CODE=4                                 # raise it at every release (Android installs over only a higher one)

# the icon (Capcom's art: kept out of the repository), made into Android resources
.venv/bin/python -I - <<'EOF'
import os
from PIL import Image
out = "private/android/apk/res"
if os.path.exists("Imgs/Ícone.ico"):
    ico = Image.open("Imgs/Ícone.ico")
    ico.size = max(ico.info.get("sizes", [ico.size]))
    ico = ico.convert("RGBA")
    for d, s in (("mdpi", 48), ("hdpi", 72), ("xhdpi", 96), ("xxhdpi", 144), ("xxxhdpi", 192)):
        os.makedirs(f"{out}/mipmap-{d}", exist_ok=True)
        ico.resize((s, s), Image.LANCZOS).save(f"{out}/mipmap-{d}/ic_launcher.png")
else:
    os.makedirs(f"{out}/mipmap-mdpi", exist_ok=True)
    Image.new("RGBA", (48, 48), (200, 30, 18, 255)).save(f"{out}/mipmap-mdpi/ic_launcher.png")
EOF
cp -r android/assets/* $W/assets/
mkdir -p $W/assets/fonts && cp runtime/assets/fonts/*.ttf runtime/assets/fonts/OFL.txt $W/assets/fonts/   # ach_card.c
cp -r android/res/* $W/res/

$BT/aapt2 compile --dir $W/res -o $W/compiled/res.zip
$BT/aapt2 link -o $W/base.apk -I $JAR --manifest android/AndroidManifest.xml --java $W/gen \
  --min-sdk-version 29 --target-sdk-version 34 --version-code $VERSION_CODE --version-name $VERSION ${USF_DEBUGGABLE:+--debug-mode} \
  -A $W/assets $W/compiled/res.zip

# what Gradle would generate: the build type and the manifest's id (assets/game/<MENU_GAME>.json)
mkdir -p $W/gen/io/github/belmantegu/usfivpc
DEBUG=false; [ -n "$USF_DEBUGGABLE" ] && DEBUG=true
cat > $W/gen/io/github/belmantegu/usfivpc/BuildConfig.java <<BCEOF
package io.github.belmantegu.usfivpc;
public final class BuildConfig {
    public static final boolean DEBUG = $DEBUG;
    public static final String MENU_GAME = "usfiv";
    public static final String VERSION_NAME = "$VERSION";
}
BCEOF

find android/java $SDL3_SRC/android-project/app/src/main/java/org/libsdl $W/gen -name '*.java' > $W/sources.txt
$JDK/bin/javac -nowarn --release 17 -classpath $JAR -d $W/classes @$W/sources.txt 2>&1 | grep -v "^Note:" || true
$BT/d8 --release --min-api 29 --lib $JAR --output $W $(find $W/classes -name '*.class')

# Turnip (Mesa, MIT: StevenMXZ's Android build in private/deps/turnip, not in git) beside libmain.so: the runtime's
# automatic GPU driver choice on Adrenos without BC textures (runtime/src/gpu_driver.c)
[ -f private/deps/turnip/libvulkan_freedreno.so ] && cp private/deps/turnip/libvulkan_freedreno.so private/android/lib/arm64-v8a/
cp $W/base.apk $W/unsigned.apk
.venv/bin/python -I - <<'EOF'
import glob, os, zipfile
with zipfile.ZipFile("private/android/apk/unsigned.apk", "a", zipfile.ZIP_DEFLATED) as z:
    z.write("private/android/apk/classes.dex", "classes.dex")
    for so in sorted(glob.glob("private/android/lib/arm64-v8a/*.so")):
        z.write(so, "lib/arm64-v8a/" + os.path.basename(so))
EOF
$BT/zipalign -f -P 16 4 $W/unsigned.apk $W/aligned.apk

KEY=private/android/debug.keystore
[ -f $KEY ] || $JDK/bin/keytool -genkeypair -keystore $KEY -storepass android -keypass android -alias usfiv \
  -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=USFIV PC Recomp" > /dev/null 2>&1
$BT/apksigner sign --ks $KEY --ks-pass pass:android --key-pass pass:android --out private/android/usfiv-pc.apk $W/aligned.apk
$BT/apksigner verify private/android/usfiv-pc.apk && ls -la private/android/usfiv-pc.apk
