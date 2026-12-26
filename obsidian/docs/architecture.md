# Native architecture

```text
obsidian CLI / Android NativeActivity
  ├── core/       math, input, world, meshing, basic physics, assets, WAV, UI scenes
  ├── bridge/     existing Go control/session socket contract (no network protocol duplication)
  ├── android/    NativeActivity, ANativeWindow lifecycle, touch input, embedded SPIR-V
  └── render/     runtime Vulkan loader → owned device/resources → indexed mesh pipeline
                         ├── optional headless RGBA readback
                         └── Android swapchain/presentation path

Go bedrock-core (unchanged)
  └── Xbox auth, encryption, RakNet/NetherNet/Realms, packs, sessions
```

## Ownership and lifetimes

- `obsidian_core` owns CPU-side values and deterministic algorithms. `World::snapshot` gives meshing workers immutable chunk copies; it does not share mutable world locks.
- `obsidian_bridge` owns socket descriptors and frame decoders. Session writes are serialized; control calls use one connection per RPC. The Go core remains the only owner of upstream network state.
- `obsidian_vulkan` resolves entry points at runtime. `VulkanRenderer::Impl` owns all Vulkan handles and destroys them in dependency order after device idle. Initialization failures clean up partial state.
- `obsidian` is a diagnostic/native application shell. The Android `obsidian_android` shared library is a controlled NativeActivity/cube-rendering shell, not yet the full game lifecycle or a complete windowed client.
- On Android, `VulkanRenderer::create_surface()` retains the `ANativeWindow` until initialization. Initialization creates the surface, selects a present-capable queue, creates the swapchain and framebuffers, and presents completed frames. Desktop/headless initialization does not require WSI extensions.

## Data flow for the current render slice

A `Chunk` is meshed into layer-specific `TerrainVertex` arrays. The application converts those arrays to the render vertex layout, uploads vertex/index buffers through staging buffers, and records an indexed draw with a push-constant view-projection matrix. The terrain render pass writes color and depth attachments. With capture enabled, a barrier transitions the color image for a transfer copy into a host-visible readback buffer.

On Android, the same scene is rendered into an acquired swapchain image with acquire/render/present semaphores; the render pass ends in `VK_IMAGE_LAYOUT_PRESENT_SRC_KHR`. This path is intentionally small enough to test. It is not a substitute for the reference's chunk publication, material, entity, UI, or presentation schedulers.

## Dependency and license policy

C++20, RAII, explicit ownership, vendored headers with notices, and no Rust renderer linkage are required. New platform backends must preserve these boundaries and add their own tests and license notices.
