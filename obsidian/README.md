# Project OBSIDIAN

OBSIDIAN is an experimental C++20 client for Cinnabar. It is separate from the default Rust client. The Go core remains responsible for Xbox authentication, encryption, RakNet, NetherNet, Realms and resource-pack/session transport. The native client currently implements the bridge, world and simulation foundations, and a Vulkan-rendered OreUI home screen; it is not a playable replacement for the Rust client.

## Build and run

Requirements: a C++20 compiler, CMake 3.24+, Ninja, a Vulkan 1.0 loader and headers, Python 3 and Go for the bridge tests. The checkout’s original Cinnabar artwork and fonts are used; no Mojang assets are bundled by OBSIDIAN.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 4
build/obsidian/obsidian --version
build/obsidian/obsidian --screenshot reports/obsidian/home.png --width 1280 --height 720
```

Set `VK_ICD_FILENAMES` to a Vulkan ICD manifest when the host has no usable driver. The native screenshot tests use Google SwiftShader revision `8c473a111d30c193683b93600b6f571940800d08`. `OBSIDIAN_ASSETS` can point to a separate copy of the checkout’s `assets/` directory. The renderer reports missing required artwork or fonts instead of silently substituting them.

Run the native and bridge checks:

```sh
ctest --test-dir build --output-on-failure -j 2
```

The screenshot tests render 1280×720 and 480×340, repeat each render for determinism and compare with the checked-in SwiftShader baselines. They do not establish Rust/native pixel parity. The Go fixture drives the real native bridge executable over Unix sockets and checks handoff, pack data, batches, transfer and disconnect.

## Android

Rust remains the default Android host. To build an opt-in native Vulkan home-screen APK, use the Android SDK/NDK pins from `packaging/android/runtime.json`:

```sh
ANDROID_HOME=/path/to/sdk CINNABAR_ANDROID_OBSIDIAN=true \
  bash packaging/android/build-apk.sh
```

The native activity reuses the existing setup flow, immersive mode and original artwork. Surface setup failures are reported and fall back to the Rust activity. Home hit targets are currently logged; they do not yet start a native game session. The Android JNI library and Java host are cross-compiled in CI; device rendering and lifecycle acceptance remain open.

To build only the standalone native home-screen APK, without Rust, Go or BDS:

```sh
ANDROID_HOME=/path/to/sdk bash packaging/android/build-obsidian-apk.sh
```

The APK is written to `reports/obsidian/Obsidian-<version>-arm64-v8a.apk`. It uses a separate application ID (`app.cinnabar.obsidian`) and a generated test signing key unless `OBSIDIAN_ANDROID_KEYSTORE` and `OBSIDIAN_ANDROID_KEY_ALIAS` are set. It does not provide gameplay or authentication.

## Benchmarks and limits

```sh
build/obsidian/obsidian --benchmark 120 --width 1280 --height 720
```

This reports headless frame-time percentiles, including readback and GPU completion. SwiftShader measurements are not hardware performance evidence. The 90+ FPS mobile target (120+ where supported), real-window presentation, Rust/native visual parity, gameplay joins and in-world rendering are not verified here.

## Source map

- `src/bridge/`: framed Unix/Windows IPC, generated contract and session messages.
- `src/world/`: sparse sections, packed palettes and basic face meshing.
- `src/game/`: f32 vectors, collision clipping and a 20 Hz tick clock.
- `src/ui/` and `src/render/`: responsive OreUI home scene, atlas, fonts and Vulkan rendering.
- `src/platform/android.cpp`: opt-in JNI surface, draw and touch host.
- `tools/compile_shaders.js`: regenerates SPIR-V and the checked-in C++ shader header using `@webgpu/glslang` 0.0.15.

The vendored stb headers are pinned to revision `21866938dc8288aec83f31bb02e655a0d3847cd7`; their license is in `third_party/stb-LICENSE`.
