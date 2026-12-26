#!/usr/bin/env bash
# Build and sign the standalone native OBSIDIAN arm64-v8a APK.
# Invoke through build-apk.sh with CINNABAR_ANDROID_CLIENT=obsidian, or directly.
set -euo pipefail

here="$(CDPATH= cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
repo_root="$(CDPATH= cd -- "$here/../.." && pwd)"
cd "$repo_root"

pin() {
    python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))[sys.argv[2]])' \
        "$here/runtime.json" "$1"
}

sdk="${ANDROID_HOME:?set ANDROID_HOME to the Android SDK}"
ndk="${ANDROID_NDK_HOME:-$sdk/ndk/$(pin ndk)}"
build_tools="$sdk/build-tools/$(pin build_tools)"
android_jar="$sdk/platforms/android-$(pin target_sdk)/android.jar"
min_sdk="$(pin min_sdk)"
target_sdk="$(pin target_sdk)"
abi=arm64-v8a
triple=aarch64-linux-android
toolchain="$ndk/toolchains/llvm/prebuilt/$(uname -s | tr '[:upper:]' '[:lower:]')-x86_64"

for tool in cmake ninja python3 keytool zip; do
    command -v "$tool" >/dev/null || { echo "missing build tool: $tool" >&2; exit 1; }
done
for tool in aapt2 zipalign apksigner; do
    [[ -x "$build_tools/$tool" ]] || { echo "missing Android build tool: $build_tools/$tool" >&2; exit 1; }
done
[[ -f "$android_jar" ]] || { echo "missing Android platform: $android_jar" >&2; exit 1; }
[[ -f "$ndk/build/cmake/android.toolchain.cmake" ]] || { echo "missing Android NDK: $ndk" >&2; exit 1; }

out="$repo_root/target/android"
native="$out/obsidian-native"
stage="$out/obsidian-stage"
rm -rf "$native" "$stage"
rm -f "$out/obsidian-base.apk" "$out/obsidian-unsigned.apk" "$out/obsidian-aligned.apk"
mkdir -p "$stage/lib/$abi"

cmake_args=(
    -S "$repo_root/obsidian"
    -B "$native"
    -G Ninja
    -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake"
    -DANDROID_ABI="$abi"
    -DANDROID_PLATFORM="android-$min_sdk"
    -DANDROID_STL=c++_shared
    -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_SHARED_LINKER_FLAGS=-Wl,-z,max-page-size=16384
    -DOBSIDIAN_BUILD_ANDROID=ON
    -DOBSIDIAN_BUILD_TESTS=OFF
    -DOBSIDIAN_BUILD_BENCHMARKS=OFF
)
if [[ -n "${OBSIDIAN_GLSLANG_VALIDATOR:-}" ]]; then
    cmake_args+=("-DOBSIDIAN_GLSLANG_VALIDATOR=$OBSIDIAN_GLSLANG_VALIDATOR")
fi
cmake "${cmake_args[@]}"
cmake --build "$native" --target obsidian_android --parallel "${CARGO_BUILD_JOBS:-4}"

native_library="$native/libobsidian_android.so"
[[ -f "$native_library" ]] || { echo "CMake did not produce $native_library" >&2; exit 1; }
# Verify the architecture before it is packaged, not just the APK file name.
"$toolchain/bin/llvm-readelf" -h "$native_library" | grep -q 'AArch64'
install -m 0755 "$native_library" "$stage/lib/$abi/libobsidian_android.so"
install -m 0644 "$toolchain/sysroot/usr/lib/$triple/libc++_shared.so" \
    "$stage/lib/$abi/libc++_shared.so"

"$build_tools/aapt2" compile --dir "$repo_root/obsidian/android/res" -o "$out/obsidian-res.zip"
"$build_tools/aapt2" link \
    -o "$out/obsidian-base.apk" \
    -I "$android_jar" \
    --manifest "$repo_root/obsidian/android/AndroidManifest.xml" \
    --min-sdk-version "$min_sdk" \
    --target-sdk-version "$target_sdk" \
    --version-code 1 \
    --version-name 0.1.0 \
    "$out/obsidian-res.zip"
cp "$out/obsidian-base.apk" "$out/obsidian-unsigned.apk"
(
    cd "$stage"
    # Store native libraries uncompressed so zipalign can enforce 16 KB pages.
    zip -q -X -0 -r "$out/obsidian-unsigned.apk" "lib/$abi"
)
"$build_tools/zipalign" -P 16 -f 4 "$out/obsidian-unsigned.apk" "$out/obsidian-aligned.apk"

keystore="${CINNABAR_ANDROID_KEYSTORE:-$out/obsidian-test.keystore}"
key_alias="${CINNABAR_ANDROID_KEY_ALIAS:-obsidian-test}"
if [[ -z "${CINNABAR_ANDROID_KEYSTORE:-}" ]]; then
    export CINNABAR_ANDROID_STORE_PASSWORD=android
    export CINNABAR_ANDROID_KEY_PASSWORD=android
    [[ -f "$keystore" ]] || keytool -genkeypair -keystore "$keystore" -storepass android \
        -keypass android -alias "$key_alias" -keyalg RSA -keysize 2048 -validity 10000 \
        -dname "CN=OBSIDIAN Android test"
fi
: "${CINNABAR_ANDROID_STORE_PASSWORD:?set the keystore password for a supplied keystore}"
: "${CINNABAR_ANDROID_KEY_PASSWORD:?set the key password for a supplied keystore}"
apk="$out/Obsidian-0.1.0-arm64-v8a.apk"
"$build_tools/apksigner" sign \
    --ks "$keystore" --ks-key-alias "$key_alias" \
    --ks-pass env:CINNABAR_ANDROID_STORE_PASSWORD \
    --key-pass env:CINNABAR_ANDROID_KEY_PASSWORD \
    --out "$apk" "$out/obsidian-aligned.apk"
"$build_tools/apksigner" verify --verbose --print-certs "$apk"
"$build_tools/zipalign" -c -P 16 4 "$apk"
echo "$apk"
