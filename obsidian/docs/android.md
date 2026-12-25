# Android APK

The APK ships the C++ client, not the reference Rust client. Everything else in the packaging
pipeline is the repository's own: `.github/workflows/android.yml` runs
`packaging/android/build-apk.sh`, which cross-compiles with the NDK version pinned in
`packaging/android/runtime.json`, renders the Java shell, and signs the result with a throwaway key.

```
# The Android workflow runs on a PR that touches obsidian/** or packaging/android/**
gh run list --workflow=android.yml
gh run download <run-id> -n cinnabar-android-arm64     # cinnabar-<version>-arm64-v8a.apk
```

A second workflow, `Obsidian Android client`, builds only the native library
(`bash packaging/android/build-apk.sh --client-only`, about a minute on a cold runner) so a compile
error in `obsidian/` does not wait behind the Rust asset tools; a failure reprints its compiler
errors as GitHub annotations.

`CINNABAR_ANDROID_CLIENT` picks the client that becomes the APK's native library: `obsidian` (default)
or `rust` (the reference crate, kept as a fallback while parity work continues).

## How the C++ client gets into the APK

`obsidian/CMakeLists.txt` builds a **shared library** called `libobsidian.so` on Android instead of an
executable, because Android only executes packaged native code. Two details make that work:

* `ANativeActivity_onCreate` (in `src/platform/android.cpp`) installs the lifecycle callbacks and
  starts the engine on its own thread, so `onCreate` returns and the system can deliver the surface.
* `src/platform/android_jni.cpp` is the Java shell's native half. It registers the natives the
  activities call and provides the calls they answer.

`packaging/android/build-apk.sh` runs the same CMake build the desktop uses, with the NDK toolchain
file, `ANDROID_ABI=arm64-v8a`, `ANDROID_STL=c++_shared`, and 16 KB page alignment. Shaders are
compiled into the binary (`tools/embed_shaders.py`), so the APK needs no shader directory; the
desktop build still prefers `shaders/spirv/` on disk when it exists.

## Startup path

1. `BootstrapActivity` (Java) unpacks the shipped resources into `filesDir/resources`, then calls the
   native `prepare(filesDir, nativeLibraryDir, attempt)`.
2. That native call publishes both directories (`android::set_app_dirs`), so `platform::Paths` no
   longer guesses a package name, and returns null: the game can start.
3. `CinnabarActivity` (a `NativeActivity`) loads `libobsidian.so`; the engine waits for the
   `ANativeWindow`, creates the Vulkan device on it, and reports readiness after its first presented
   frame via `startupProgress({"kind":"ready"}, generation)`. A failed start calls `startupFailed`,
   so a failure is readable instead of hidden under the startup overlay.
4. Per frame the engine drains Android's `AInputQueue` (`android::pump_input`) and folds hardware
   mouse/keyboard ingress latched by the Java listeners into the same platform event queue.

## Reading a device crash

The client logs through `base::Log`, which writes to **logcat** on Android (`adb logcat -s obsidian`);
stderr goes nowhere there, so before that change a device build was a black box and only a tombstone
told us anything. A tombstone names the aborting frame directly: the first one we received ended in
`LightEngine::initialize_column` on a `ThreadPool` worker, which is why light is now seeded by the
thread that installs the column (`world_tests`, `docs/parity.md`).

That tombstone also showed the engine running on the **reference (CPU) rasteriser**: Vulkan
initialisation failed on the device and the client fell back, logging the reason at error level. Pull
`adb logcat -s obsidian` for a line starting `Vulkan unavailable (` to see which call refused.

## What is wired, and what is not

A verified build (run 51849643497, ten minutes end to end) produced
`Cinnabar-0.4.1-arm64-v8a.apk`, 57.8 MB, containing `lib/arm64-v8a/libobsidian.so` (721 KB after
stripping; the same code is 19 MB on a desktop build before stripping) next to `libc++_shared.so`,
the Go core (`libbedrock_core.so`), the asset tools and the box64 pieces. The APK is signed with the
throwaway test key, so installing a later build means uninstalling first.

Wired: window and surface lifecycle, pause/resume (the loop idles instead of submitting), rotation
and resize, embedded shaders, resource root from the setup activity, touch/key/mouse events into the
platform queue, startup readiness and failure reporting, Vulkan backend selection on a real device
(`libvulkan.so` is loaded at runtime).

Not wired yet, and therefore not claimed: the Minecraft ownership gate and the asset *download* that
the reference client's setup step performs (the APK ships the resources instead); the Go core is not
launched in-process, so login, Realms and multiplayer need the core bridge to be started by the
platform layer; gameplay touch controls consume the event queue but only the look/stick axes are
bound; perf numbers on Adreno/Mali are still unmeasured (`docs/performance.md`).
