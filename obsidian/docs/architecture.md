# Native architecture

```text
obsidian CLI / future native application
  ├── core/       math, input, world, meshing, basic physics, assets, WAV, UI scenes
  ├── bridge/     existing Go control/session socket contract (no network protocol duplication)
  └── render/     runtime Vulkan loader → owned device/resources → indexed mesh pipeline
                         └── optional headless RGBA readback

Go bedrock-core (unchanged)
  └── Xbox auth, encryption, RakNet/NetherNet/Realms, packs, sessions
```

## Ownership and lifetimes

- `obsidian_core` owns CPU-side values and deterministic algorithms. `World::snapshot` gives meshing workers immutable chunk copies; it does not share mutable world locks.
- `obsidian_bridge` owns socket descriptors and frame decoders. Session writes are serialized; control calls use one connection per RPC. The Go core remains the only owner of upstream network state.
- `obsidian_vulkan` resolves entry points at runtime. `VulkanRenderer::Impl` owns all Vulkan handles and destroys them in dependency order after device idle. Initialization failures clean up partial state.
- `obsidian` is a diagnostic/native application shell. It is not yet the full game lifecycle or a windowed client.

## Data flow for the current render slice

A `Chunk` is meshed into layer-specific `TerrainVertex` arrays. The application converts those arrays to the render vertex layout, uploads vertex/index buffers through staging buffers, and records an indexed draw with a push-constant view-projection matrix. The terrain render pass writes color and depth attachments. With capture enabled, a barrier transitions the color image for a transfer copy into a host-visible readback buffer.

This path is intentionally small enough to test. It is not a substitute for the reference's chunk publication, material, entity, UI, or presentation schedulers.

## Dependency and license policy

C++20, RAII, explicit ownership, vendored headers with notices, and no Rust renderer linkage are required. New platform backends must preserve these boundaries and add their own tests and license notices.
