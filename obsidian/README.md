# OBSIDIAN native client migration

OBSIDIAN is an independent C++20 client experiment in this checkout. It does **not** link or embed the Rust/Bevy/wgpu reference renderer. The existing Go `core/` remains the owner of Xbox authentication, encryption, RakNet, NetherNet, Realms, resource-pack transfer, and session management.

## Current controlled slice

Implemented and tested at the unit level:

- Native math, input, voxel world, greedy chunk meshing, basic movement/collision, asset/atlas, WAV, UI scene, and audio contracts.
- Unix bridge framing and JSON-RPC control/session clients, including big-endian stream frames, Bedrock varuint32 batch lengths, bounded control I/O, owner-checked endpoints, and best-effort socket-buffer tuning.
- Reference-aligned UI batch rules for screen-space filter groups and backdrop/filter depth restrictions.
- A runtime-loaded Vulkan device/renderer with indexed mesh draws, depth testing, push-constant transforms, and headless RGBA readback.
- A native `obsidian` executable with `--status` and an offscreen chunk-rendering mode.

This is not yet a complete Minecraft client. Window surfaces, Android integration, the full session/application lifecycle, entity/UI/particle pipelines, resource-pack application, gameplay parity, and hardware performance acceptance remain open. The reference application is still the fallback; OBSIDIAN has not replaced it.

## Build

Requirements are CMake 3.22+, a C++20 compiler, and glslang for compiling the two terrain shaders. Vulkan headers and the other small dependencies are vendored under `third_party/`; the Vulkan loader and ICD are runtime dependencies.

```sh
cmake -S obsidian -B obsidian/build -G Ninja \
  -DOBSIDIAN_GLSLANG_VALIDATOR=/path/to/glslangValidator
cmake --build obsidian/build -j2
ctest --test-dir obsidian/build --output-on-failure
```

If glslang is not installed, provide `OBSIDIAN_SHADER_OUTPUT_DIR` containing `terrain.vert.spv` and `terrain.frag.spv`. The build deliberately does not substitute another renderer or silent placeholder shaders.

Run the native status client against a separately running Go core:

```sh
obsidian/build/obsidian --status --socket-dir /path/to/core-socket-directory
```

Render a native chunk offscreen (the output is a diagnostic PPM, not a game capture):

```sh
obsidian/build/obsidian --headless --width 640 --height 360 \
  --output /tmp/obsidian-frame.ppm
```

Windowed mode is intentionally rejected with an explanatory error until a native surface adapter is implemented.

## Verification status

- `obsidian_tests` covers math/world/mesh, atlas and path handling, WAV constraints, UI validation, basic physics, bridge codecs, endpoint derivation (including Unicode and non-UTF-8 paths), and real Unix socket RPC/session exchanges. The socket tests also cover stalled control requests and oversized pack chunks.
- `obsidian_vulkan_smoke` is a 64×64 rasterization/readback test covering repeated frames and a 32×32 resize/readback. It returns CTest skip code 77 when compiled shaders or the Vulkan loader are unavailable; initialization/render failures are failures. In this environment it passed on SwiftShader, as did the native cube PPM path and a three-frame run; this is software-renderer evidence, not hardware qualification.
- `obsidian_benchmark` is a CPU meshing microbenchmark only. It is not a frame-rate, mobile GPU, join-time, or parity measurement.

No retail-Bedrock comparison, full multiplayer run, UI visual comparison, Android build, or equivalent-hardware renderer benchmark has completed. See [docs/migration.md](docs/migration.md) for the migration gates and [docs/benchmarks.md](docs/benchmarks.md) for measurement limits.
