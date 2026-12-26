# Controlled migration and ownership

## Boundaries

The reference path remains `cinnabar` (Rust/Bevy/wgpu) → local socket → `bedrock-core` (Go). OBSIDIAN's bridge client speaks the existing local contract; it does not implement a second authentication, encryption, RakNet, NetherNet, Realm, or resource-pack protocol. No file under `core/` is replaced by this migration slice.

The native renderer owns its Vulkan instance, device, queues, command pool, buffers, images, render pass, pipeline, and loader lifetime. It does not call the Rust renderer or embed it behind a facade.

## Stage gates

1. **Native contracts:** deterministic unit tests for math, world access, meshing, assets, WAV, UI, input, and basic physics. Passing these tests does not establish Bedrock parity.
2. **Bridge conformance:** fragmented frames, malformed lengths, endpoint derivation (including Unicode/non-UTF-8 paths), bounded control I/O, and Unix socket exchanges. Live Xbox/session tests remain required.
3. **Native render slice:** compile shaders, create a Vulkan device, draw indexed geometry with depth, and verify offscreen pixels. The 64×64 triangle smoke test (including repeated frames and resize/readback), native cube PPM path, and three-frame run passed on SwiftShader in this environment. Android swapchain presentation is implemented and CI-built; hardware and on-device window presentation qualification are separate stages.
4. **Application migration:** connect the native application to the existing Go session without duplicating networking; port gameplay, input, OreUI/JSON-UI, audio, and resource packs with regression comparisons.
5. **Platform and performance:** Android/desktop packaging, equivalent-hardware frame/join/streaming measurements, and retail-Bedrock acceptance.

## Known gaps in this slice

- Physics is a basic axis-separated controller. It does not implement the reference simulator's stepping, depenetration, climbable blocks, complete liquid behavior, jump cooldown, or all movement modes. Unloaded-chunk collision policy is not yet equivalent to the reference's context-specific barriers: the reference can pause prediction when the player's feet section is absent, while this controller currently only fails closed through solid lookups.
- The renderer currently supports non-instanced indexed terrain draws. Instancing, material/atlas sampling, and entity/UI/particle pipelines are not implemented. Desktop native windows and Android hardware/runtime qualification remain open; the Android swapchain path is a controlled demo, not full presentation parity.
- Asset and audio modules are contracts and decoders, not an integrated resource-pack/audio playback system. The audio engine's queue lifecycle still needs an asynchronous backend and completion tests.
- The Go core is unchanged and remains authoritative for network behavior. OBSIDIAN's status/session clients have not completed a live authenticated join.
- No claim of visual, gameplay, multiplayer, resource-pack, input, or performance parity is made.

Each later stage must leave the reference available until the replacement has demonstrated the relevant behavior. Missing evidence stays explicit in this document and in the final report.
