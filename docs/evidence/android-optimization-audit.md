# Android performance audit (code-read, unmeasured)

This audit records what the repository already does for Android performance, which gaps
remain by code inspection, and what must be measured on hardware before any change is
claimed as an improvement. It contains **no benchmark results** and no code changes.

## Why nothing was measured

The authoring environment could not build or run the client:

- No Rust toolchain (`rust-toolchain.toml` pins 1.99.0), Go, JDK, Android SDK or NDK.
- Outbound access reached only GitHub, npm and PyPI. `index.crates.io`, `proxy.golang.org`,
  `dl.google.com` and `static.rust-lang.org` were unreachable, so the Bevy/wgpu dependency
  graph could not be fetched.
- 2 vCPUs and about 3.9 GB RAM, and no arm64 device.

Consequently no `cargo check`, benchmark, Simpleperf, Perfetto or on-device capture was run.
Per `AGENTS.md`, improvements are not claimed without benchmarks, so none are claimed here.

## Already implemented (do not duplicate)

| Area | Where | Notes |
| --- | --- | --- |
| Android worker cap | `crates/chunk-pipeline/src/stream/workers.rs` (`worker_core_budget`) | World pool capped at 4 threads on Android; `CINNABAR_CORES` can lower it. |
| Frame-rate cap and refresh request | `app/src/frame_pacing.rs`, `app/src/frame_pacing/refresh_cap.rs`, `packaging/android/CinnabarActivity.java` (`setFrameRateLimit`, `displayRefreshMillihertz`) | Uses `Surface.setFrameRate`; reads the display's current refresh, so system Battery Saver limits apply. |
| Dynamic resolution (GPU-bound) | `app/src/camera/dynamic_resolution.rs`, `docs/render-resolution.md` | Steps 85→50%, hysteresis, trial raises, 75% default cap on Android, opt-out for shader packs. |
| Render scale and FSR1 | `docs/render-resolution.md` | Upscale, RCAS sharpening, native-resolution UI. |
| Hardware tiers and presets | `crates/launcher/src/menu/settings_options/video_presets.rs`, `crates/oreui/src/settings/presets.rs` | Low/Mid/High tier detection from the adapter; Minimum, Performance, Balanced, Quality, Ultra presets. |
| Shader pipeline caching | `crates/render/src/actor_render*`, `crates/launcher/src/install_layout.rs` | `PipelineCache` in use; on-disk persistence across launches was not verified. |
| Batched terrain draws on Adreno | `docs/evidence/android-terrain-draw-path.md` | Measured on Galaxy S20 FE (Adreno 650): batched path 26.0 fps vs 21.6 fps per-section. |
| Performance budgets (CI) | `docs/benchmarks.md`, `tools/devtool/instruction-budgets/` | Callgrind instruction and allocation counters; report-only until rollout ends. |
| Frame attribution history | `docs/evidence/frame-breakdown*.md`, `docs/evidence/render-stall-pooling.md` | Earlier desktop stall and pooling work. |

## Confirmed gaps (absence verified by grep over Java, Rust, Go and Markdown)

1. **Memory-pressure response.** No `onTrimMemory`, `onLowMemory` or `ComponentCallbacks2`
   handling exists in `packaging/android/` or any Rust crate. Caches are not released when
   Android reports pressure, so low-RAM devices keep their full working set.
2. **Thermal awareness.** No `PowerManager` thermal status, `getCurrentThermalStatus` or
   thermal listener exists. Sustained load is never reduced in response to throttling.
3. **Named power presets.** The Settings presets are Minimum, Performance, Balanced, Quality
   and Ultra. There is no Maximum Performance or Battery Saver preset that also governs frame
   cap, dynamic-resolution floor and background work together.
4. **Background work policy on Android.** Nothing lowers worker count or background work
   when the app is backgrounded or the device is in Battery Saver beyond the refresh-rate
   limit.

## Requires measurement (not decidable from code reading)

- Chunk meshing and lighting cost per chunk, and whether visible chunks are prioritised
  ahead of distant ones in the streaming queue.
- Allocation rate in the meshing and entity-update hot paths (use `test-instructions`).
- GPU upload volume during sustained movement and whether redundant buffer writes occur.
- Descriptor and bind-group churn per frame.
- Memory growth over long sessions (resource packs, mesh cache, entity storage).
- Frame-time percentiles, 1% and 0.1% lows, input latency, startup time and thermal drift.

## Recommended order once a measuring environment exists

1. Capture a baseline on a profileable APK (`CINNABAR_ANDROID_PROFILEABLE=true`) on a
   mid-range arm64 device, under the same scene, render distance and video settings:
   - empty world, dense terrain, high render distance, fast movement, frequent chunk
     updates, and a 30-minute session;
   - record frame-time percentiles, CPU per thread (Simpleperf), GPU frame time, RSS and
     thermal status per run; three runs each, same device and temperature.
2. Add `onTrimMemory`/`onLowMemory` forwarding through the existing JNI path in
   `packaging/android/client/src/android.rs`, releasing only reclaimable caches.
3. Add thermal-status reporting (API 29+) feeding the existing dynamic-resolution and frame
   cap inputs, with hysteresis; never lowering settings the user chose explicitly.
4. Add Maximum Performance / Balanced / Battery Saver as presets that set frame cap, render
   scale floor and background work, leaving explicit user overrides intact.
5. Re-run the same baseline scenes and report before/after with the same device, build
   commit, APK SHA-256 and settings.

## Environment needed to continue

- A machine with the pinned Rust toolchain, reachable crates.io, Go with the Gophertunnel
  module proxy, the Android SDK/NDK pinned in `packaging/android/runtime.json`, and an
  arm64 test device.
- `make assets` for local carriers (Minecraft EULA prompt).
