#!/usr/bin/env bash
# Build the standalone Obsidian ARM64 home-screen APK. It does not include Rust, Go or BDS.
# Requires an Android SDK/NDK, Java, CMake, Ninja and zip; set ANDROID_HOME and ANDROID_NDK_HOME.
# OBSIDIAN_ANDROID_BUILD_TOOLS and OBSIDIAN_ANDROID_JAR can override the SDK paths.
set -euo pipefail

here="$(CDPATH= cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
root="$(CDPATH= cd -- "$here/../.." && pwd)"
cd "$root"

sdk="${ANDROID_HOME:?set ANDROID_HOME to the Android SDK}"
ndk="${ANDROID_NDK_HOME:-$sdk/ndk/$(python3 -c 'import json; print(json.load(open("packaging/android/runtime.json"))["ndk"])')}"
build_tools="${OBSIDIAN_ANDROID_BUILD_TOOLS:-$sdk/build-tools/$(python3 -c 'import json; print(json.load(open("packaging/android/runtime.json"))["build_tools"])')}"
android_jar="${OBSIDIAN_ANDROID_JAR:-$sdk/platforms/android-35/android.jar}"
version="$(sed -n 's/.*project(OBSIDIAN VERSION \([0-9.]*\).*/\1/p' obsidian/CMakeLists.txt | head -n 1)"
[[ -n "$version" ]] || { echo 'cannot read the Obsidian version' >&2; exit 1; }
IFS=. read -r major minor patch <<<"$version"
version_code=$((major * 1000000 + minor * 1000 + patch))
product=OBSIDIAN
client_library=obsidian_android
profileable=false
obsidian_enabled=true
application_id="${OBSIDIAN_ANDROID_APPLICATION_ID:-app.cinnabar.obsidian}"
output="${1:-$root/reports/obsidian/Obsidian-$version-arm64-v8a.apk}"
work="$root/target/android-obsidian"
stage="$work/stage"
libs="$stage/lib/arm64-v8a"
assets="$stage/assets/resources/obsidian"

pin() {
    if [[ "$1" == application_id ]]; then printf '%s\n' "$application_id"; return; fi
    python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))[sys.argv[2]])' "$here/runtime.json" "$1"
}
# shellcheck source=render-template.sh
source "$here/render-template.sh"

for tool in cmake ninja zip; do command -v "$tool" >/dev/null || { echo "missing $tool" >&2; exit 1; }; done
for file in "$ndk/build/cmake/android.toolchain.cmake" "$android_jar" "$build_tools/aapt2" "$build_tools/d8" "$build_tools/zipalign" "$build_tools/apksigner"; do
    [[ -f "$file" ]] || { echo "missing Android build dependency: $file" >&2; exit 1; }
done
if [[ -n "${JAVA_HOME:-}" ]]; then export PATH="$JAVA_HOME/bin:$PATH"; fi
command -v java >/dev/null || { echo 'missing Java runtime' >&2; exit 1; }
if ! command -v javac >/dev/null && [[ -z "${OBSIDIAN_ECJ_JAR:-}" ]]; then
    echo 'missing javac; install a JDK or set OBSIDIAN_ECJ_JAR to an Eclipse compiler JAR' >&2; exit 1
fi
command -v keytool >/dev/null || { echo 'missing keytool; install a JDK' >&2; exit 1; }

rm -rf "$stage" "$work/java" "$work/classes" "$work/dex" "$work/resources"
mkdir -p "$libs" "$assets" "$work/java" "$work/classes" "$work/dex" "$work/resources/mipmap" "$(dirname "$output")"

toolchain="$ndk/toolchains/llvm/prebuilt/$(uname -s | tr '[:upper:]' '[:lower:]')-x86_64"
cmake -S "$root" -B "$work/native" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26 -DANDROID_STL=c++_static \
    -DCMAKE_BUILD_TYPE=Release -DOBSIDIAN_BUILD_APP=OFF -DOBSIDIAN_BUILD_TESTS=OFF \
    -DVulkan_INCLUDE_DIR="$toolchain/sysroot/usr/include" \
    -DVulkan_LIBRARY="$toolchain/sysroot/usr/lib/aarch64-linux-android/26/libvulkan.so"
cmake --build "$work/native" --target obsidian_android -j "${CMAKE_BUILD_PARALLEL_LEVEL:-2}"
install -m 0755 "$work/native/obsidian/libobsidian_android.so" "$libs/libobsidian_android.so"
if [[ -x "$toolchain/bin/llvm-strip" ]]; then
    "$toolchain/bin/llvm-strip" --strip-unneeded "$libs/libobsidian_android.so"
fi

mkdir -p "$assets/branding" "$assets/panorama" "$assets/fonts" \
    "$assets/oreui-icons/button_primary" "$assets/oreui-icons/button_secondary" \
    "$assets/oreui-icons/button_neutral" "$assets/oreui-icons/button_destructive"
install -m 0644 "$root/assets/branding/title.png" "$assets/branding/title.png"
install -m 0644 "$root"/assets/panorama/panorama_*.jpg "$assets/panorama/"
install -m 0644 "$root/assets/fonts/CinnanglesSeven.ttf" "$root/assets/fonts/CinnanglesTen.ttf" "$assets/fonts/"
for role in primary secondary neutral destructive; do
    install -m 0644 "$root/assets/oreui-icons/button_$role/pressable_elevated_${role}_default.png" "$assets/oreui-icons/button_$role/"
done
install -m 0644 "$root/assets/branding/icon.png" "$work/resources/mipmap/ic_launcher.png"

render "$here/ObsidianManifest.xml" "$work/AndroidManifest.xml"
for source in Obsidian.java ObsidianActivity.java ImmersiveMode.java; do
    render "$here/$source" "$work/java/$source"
done
if command -v javac >/dev/null; then
    javac --release 8 -nowarn -classpath "$android_jar" -d "$work/classes" "$work"/java/*.java
else
    java -cp "$OBSIDIAN_ECJ_JAR" org.eclipse.jdt.internal.compiler.batch.Main -8 -proc:none -nowarn \
        -classpath "$android_jar" -d "$work/classes" "$work"/java/*.java
fi
find "$work/classes" -name '*.class' -print0 | xargs -0 "$build_tools/d8" --release --min-api 26 --lib "$android_jar" --output "$work/dex"
install -m 0644 "$work/dex/classes.dex" "$stage/classes.dex"

"$build_tools/aapt2" compile --dir "$work/resources" -o "$work/resources.zip"
"$build_tools/aapt2" link -o "$work/unsigned.apk" -I "$android_jar" --manifest "$work/AndroidManifest.xml" \
    -A "$stage/assets" "$work/resources.zip" -0 .ttf --min-sdk-version 26 --target-sdk-version 35
(cd "$stage" && zip -q -0 "$work/unsigned.apk" classes.dex && zip -q -0 -r "$work/unsigned.apk" lib)
"$build_tools/zipalign" -P 16 -f 4 "$work/unsigned.apk" "$work/aligned.apk"

keystore="${OBSIDIAN_ANDROID_KEYSTORE:-$work/test.keystore}"
key_alias="${OBSIDIAN_ANDROID_KEY_ALIAS:-obsidian-test}"
if [[ -z "${OBSIDIAN_ANDROID_KEYSTORE:-}" ]]; then
    export OBSIDIAN_ANDROID_STORE_PASSWORD=android OBSIDIAN_ANDROID_KEY_PASSWORD=android
    [[ -f "$keystore" ]] || keytool -genkeypair -keystore "$keystore" -storepass android \
        -keypass android -alias "$key_alias" -keyalg RSA -keysize 2048 -validity 10000 \
        -dname 'CN=OBSIDIAN Android test'
fi
"$build_tools/apksigner" sign --ks "$keystore" --ks-key-alias "$key_alias" \
    --ks-pass "env:OBSIDIAN_ANDROID_STORE_PASSWORD" --key-pass "env:OBSIDIAN_ANDROID_KEY_PASSWORD" \
    --out "$output" "$work/aligned.apk"
"$build_tools/apksigner" verify "$output"
"$build_tools/zipalign" -c -P 16 -v 4 "$output" >/dev/null
printf '%s\n' "$output"
