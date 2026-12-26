# OBSIDIAN Android APK

The standalone OBSIDIAN Android target is a controlled NativeActivity demo. It renders the native
cube scene through an `ANativeWindow` Vulkan swapchain, embeds both terrain SPIR-V modules in
`libobsidian_android.so`, supports touch rotation and Back, and handles window/lifecycle changes.
It does **not** include the Go session, Minecraft assets, multiplayer, gameplay parity, or a full
application lifecycle.

## Build

Use the Android platform, build-tools, and NDK versions pinned in
`packaging/android/runtime.json`. CMake, Ninja, glslang, a JDK, Python 3, and zip are also required.
From the repository root:

```sh
ANDROID_HOME=/path/to/android-sdk CINNABAR_ANDROID_CLIENT=obsidian \
  bash packaging/android/build-apk.sh
```

The canonical builder dispatches to `packaging/android/build-obsidian-apk.sh`. It cross-compiles for
`arm64-v8a`, checks the ELF machine, packages uncompressed native libraries, aligns them for 16 KB
pages, and signs/verifies the result with `apksigner`. The output is:

```text
target/android/Obsidian-0.1.0-arm64-v8a.apk
```

Without `CINNABAR_ANDROID_KEYSTORE`, the script generates a test key. A test-signed APK cannot update
an installation signed with a different key; uninstall the earlier test installation first if needed.
The Android CI workflow uploads the APK as the `obsidian-android-arm64` artifact.

## Install and verify

```sh
adb install -r target/android/Obsidian-0.1.0-arm64-v8a.apk
"$ANDROID_HOME/build-tools/35.0.0/apksigner" verify --verbose --print-certs \
  target/android/Obsidian-0.1.0-arm64-v8a.apk
"$ANDROID_HOME/build-tools/35.0.0/zipalign" -c -P 16 4 \
  target/android/Obsidian-0.1.0-arm64-v8a.apk
```

The APK package is `app.obsidian.client`, its launcher is `android.app.NativeActivity`, and its
native library name is `obsidian_android`. CI compilation, signing, local PKCS#7/digest verification,
ELF architecture inspection, and alignment checks do not establish Android device or emulator
runtime correctness. Hardware GPU qualification, presentation testing, and live-session/gameplay
acceptance remain separate.
