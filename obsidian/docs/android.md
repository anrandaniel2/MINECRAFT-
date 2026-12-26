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

## Reading a black screen

A frame that presents only the clear colour is not "the GPU did nothing"; every one of the four
reasons found so far was a contract mismatch that the headless capture can reproduce. Run the same
build with `--screenshot` and look at the PNG before touching the device:

```
obsidian --screenshot=/tmp/shot.png --backend=reference --width=640 --height=360
```

The capture after the fixes below holds sky, lit terrain and the HUD instead of one flat colour; the
repository's architecture policy forbids committed images, so it stays out of the tree — regenerate it
with the command above.

1. **Viewport was the maximum swapchain extent.** `render_graph` stamped every pass with
   `caps().max_swapchain_extent` (16384x16384 on desktop) instead of leaving the area empty so the
   backend could use the surface. The viewport then covered a 16384-pixel square and all geometry
   landed outside the framebuffer. An empty `PassDesc::render_area` now means "the whole surface" in
   both backends; `obsidian_render_tests/empty_render_area_covers_the_whole_surface` pins it.
2. **Front-face winding disagreed with Vulkan.** A block's top face, projected through
   `render::Camera`, has a negative signed area in the framebuffer's y-down coordinates, i.e. it is
   counter-clockwise. The pipelines declared `VK_FRONT_FACE_CLOCKWISE` and the reference backend
   treated the same side as back, so *both* backends culled every terrain triangle.
   `obsidian_render_tests/block_faces_are_front_facing_counter_clockwise` derives the expected side
   from the camera instead of from a hand-written triangle.
3. **Sky light decayed one level per block straight down.** `initialize_column` decremented the level
   at every step, so all open sky held level 1 out of 15: meshed faces came out at 1/15 brightness
   and the terrain read as black despite correct geometry. Skylight now only loses the block's own
   attenuation, which is what makes a roof cast a sharp shadow.
4. **Everything was seeded, so nothing finished.** Seeding queued every open-air cell (~64k nodes
   per column, ~28 ms) into a propagation queue drained 2048 nodes per tick, so meshes were always
   built before their light arrived. Seeding now writes the open-sky levels directly and queues only
   the frontier (the cells bordering something darker, derived from a per-column sky-top height map);
   a column costs about 2 ms and drains in one bounded call. `LightEngine::take_dirty_columns()` also
   lets the renderer remesh what late light touched instead of leaving those sections dark.

Because a device can crash for reasons a tombstone explains better than a guess, the headless
client is also run under sanitizers after a change like this: a 90-frame reference capture built with
`-fsanitize=address,undefined` is clean (no ASan, UBSan or leak report), and a 30-frame streaming
benchmark built with `-fsanitize=thread` reports no races across the streamer, the light queue and the
renderer. Those runs exercise the same code the device executes; they do not exercise Vulkan.

Two smaller faults surfaced while chasing the above: the block registry's atlas tile indices did not
match `assets::builtin_tile_names()` (grass drew with stone, dirt with grass —
`obsidian_render_tests/builtin_blocks_use_their_own_textures` and
`builtin_atlas_tiles_match_the_block_registry` now pin the mapping), and the camera could spawn
before its column existed, which put the player under the world where gravity dropped it into the
void. The player is now placed on the surface as soon as the spawn column arrives, and the
"keyboard fallback" that walked forward when no touch input was present only applies to the
benchmark camera.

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
