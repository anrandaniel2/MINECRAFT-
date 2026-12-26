# Project OBSIDIAN — native C++ Bedrock client

Obsidian is the from-scratch C++ implementation of the Cinnabar Bedrock
client (see `../README.md` and `../plan.md` at the repository root for the
product definition). It replaces the Rust/Bevy/wgpu client with a
dependency-light native engine while keeping the same architecture:

- The **Go core** (`../core/`) still owns Xbox authentication, encryption,
  RakNet/NetherNet transport, Realms, presence and local worlds.
- Obsidian speaks the same framed bridge protocol (schema 1) over the
  `control.sock` / `session.sock` endpoints, and consumes the same
  Bedrock wire protocol (2259 / game 1.26.70) forwarded by the core.
- Rendering is a hand-written **Vulkan** engine with runtime loader
  resolution — no link-time Vulkan dependency, no X11 headers at build
  time (the desktop window layer dlopens `libX11.so.6`).

## Layout

| Path | Contents |
| --- | --- |
| `include/obsidian/` | Public headers (core math, JSON, bridge, wire, world, sim, meshing, UI, game runtime, render abstraction, audio, platform) |
| `src/` | Implementations; `vulkan_renderer.cpp` is the Vulkan engine, `render.cpp` the NullRenderer + frustum |
| `shaders/` | GLSL 450 sources (terrain/entity/ui/particle/sky/blit) |
| `shaders/generated/` | SPIR-V compiled to C++ headers (committed; regenerate as below) |
| `tools/compile_shaders.js` | Shader compiler (glslang WASM via Node) |
| `tests/smoke_tests.cpp` | Dependency-free smoke tests (JSON, wire, palette, meshing, fixed-step runtime, renderer abstraction) |

## Build

Requirements: CMake ≥ 3.16, a C++20 compiler, and the Vulkan-Headers
CMake package (`VulkanHeaders`) purely for declarations — the loader is
resolved at runtime (`libvulkan.so.1`).

```sh
cmake -S obsidian -B build-obsidian -DCMAKE_BUILD_TYPE=Release
cmake --build build-obsidian -j
ctest --test-dir build-obsidian
```

Useful options: `-DOBSIDIAN_BUILD_VULKAN=OFF` (core + NullRenderer only),
`-DOBSIDIAN_BUILD_CLIENT=OFF`.

Run:

```sh
./build-obsidian/obsidian                      # windowed if a display exists
./build-obsidian/obsidian --headless           # offscreen
./build-obsidian/obsidian --headless --frames 120 --screenshot out.ppm
./build-obsidian/obsidian --null --frames 5    # force NullRenderer
```

When no Vulkan ICD is present the client prints the reason and falls
back to the NullRenderer instead of failing.

## Regenerating shaders

The SPIR-V headers are committed, so normal builds need neither Node nor
glslang. After editing `shaders/*.vert|frag`, regenerate with:

```sh
npm pack @webgpu/glslang@0.0.15   # or set OBSIDIAN_GLSLANG_JS
node obsidian/tools/compile_shaders.js
```

## Status / honesty notes

- The full tree compiles warning-free and the smoke tests pass
  (`ctest`), including fixed-step runtime, palette decode and meshing
  unit checks.
- A **device-level Vulkan run has not yet been captured**: the build
  sandbox that produced this code has no Vulkan ICD (no Mesa/SwiftShader
  driver), so `vkCreateInstance` returns `VK_ERROR_INCOMPATIBLE_DRIVER`
  and the client exercises its NullRenderer fallback. The loader path
  itself (dlopen, symbol resolution, graceful failure) is validated.
  First validation target: any lavapipe/SwiftShader/real GPU machine —
  run `./obsidian --headless --screenshot out.ppm` and confirm a
  non-black frame, then check with `VK_LAYER_KHRONOS_validation`.
- Offscreen captures skip the GPU UI pass (the software rasterizer in
  `ui.cpp` is the reference path for the same draw list).
- Android packaging is not wired up yet (`platform::AndroidState` exists;
  the Java/GameActivity shell remains future work).
