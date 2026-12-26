# Parity status

This file is the honest scoreboard. "Preserved" means the behaviour exists in Obsidian and is
covered by a test or a captured artifact in this repository. "Partial" names exactly what is missing.
"Not started" is not used for things that exist in a degraded form; those are Partial.

## Networking core (Go)

| Area | Status | Notes |
| --- | --- | --- |
| Xbox auth, Bedrock protocol, RakNet, NetherNet, Realms, encryption, pack transfer | **Preserved** | `core/` is untouched. Obsidian speaks the same local bridge: 4-byte big-endian length frames, kinds 1..6 (`include/obsidian/net/frame_codec.hpp`), `control.sock` JSON-RPC (`control_client.cpp`), `session.sock` batching (`session_client.cpp`). |
| Socket discovery (`session.sock`, `.addr` files, hashed long paths) | **Preserved** | `discover_session_socket` follows the same convention; the hash differs (FNV-1a instead of SHA-256) but the core publishes the path, so both work. |
| Login client-data claims | **Preserved** | `build_client_data` emits the claim names the JWT uses; a signed-in core ignores `ThirdPartyName`. |
| Gameplay packet decoding (entities, inventories, chat) | **Partial** | Transport, batching and handoff decode exist; per-packet gameplay handling is not written yet, so a joined session receives packets but only chat/disconnect/transfer are surfaced. |

## World and simulation

| Area | Status | Notes |
| --- | --- | --- |
| Chunk storage (16x384x16, sections -4..19, sky+block light) | **Preserved** | `world/chunk.*`; empty sections cost nothing until written. |
| Block palette + block behaviour flags | **Partial** | 12 built-in blocks with solid/opaque/liquid/light/tint/faces; pack-driven registry from `block-projection` carriers is not parsed yet. |
| Skylight + block light propagation | **Preserved** | Two-phase BFS with removal (`world/light.cpp`); a placed opaque block shadows its column, a removed torch does not leave a halo. Seeding runs where the column is installed (`world_tests`), not on the producing worker: concurrent queue growth corrupted the heap and killed the app. |
| Terrain streaming (distance ordering, bounded apply) | **Preserved** | `world/streaming.cpp`; producers run on the shared pool, installation is budgeted per frame. A producer may touch only the column it was handed: the light engine, the world map and the mesh store belong to the frame thread that installs it (`LightEngine` traps a second thread in debug builds). |
| Face culling, ambient occlusion, flat face light | **Preserved** | `meshing/chunk_mesher.cpp`. |
| Smooth lighting (per-vertex light gradients) | **Partial** | Not implemented; the mesher uses flat face light + per-vertex AO, which is Bedrock's "smooth lighting off" path. Documented as a deliberate deviation, not an accident. |
| Vanilla world generation | **Not claimed** | `TerrainGenerator` is Obsidian's deterministic local generator (value-noise hills, water fill, trees). It is not vanilla generation and is not presented as such. |
| Movement constants, step-up, water/fly modes | **Partial** | Gravity 0.08, jump 0.42, friction 0.6/0.91, walk/sprint/sneak/fly speeds are Bedrock's; collision is swept and substepped. Per-tick parity against the retail client has not been measured, so these are **provisional**. |
| Block targeting (DDA raycast), place/break rules | **Preserved** | `sim/interaction.cpp`, including the "do not seal the player in" placement check. |
| Inventory, crafting, animations, entities, weather, particles | **Not started** | The next milestone. Screens exist for inventory and hotbar; item logic and crafting do not. |

## UI

| Area | Status | Notes |
| --- | --- | --- |
| OreUI theme (palette, metrics) | **Preserved** | `ui/theme.cpp`, values overridable from a pack document. |
| JSON-UI layout subset | **Partial** | `ui/layout.cpp` resolves `size` (absolute, `%`, `%c`, `default`), `offset`, `anchor_from`/`anchor_to`, `layer`, `visible`, `enabled`, nested `controls` and `#bindings`. Properties listed in `LayoutDiagnostics` are reported, never silently dropped. |
| Screens: startup, title, HUD, pause, inventory, settings, chat, disconnect | **Partial** | All are drawn from code that mirrors the pack's structure and uses the pack's `startup-screen.json` metrics when present. They are not yet **driven** by the pack's per-screen JSON-UI documents; that port is the remaining work for "full UI preservation". |
| Text | **Partial** | Built-in 5x7 bitmap font with real metrics (layout, wrapping). Pack TTFs are not rasterised yet. |
| Screenshot regression tests | **Partial** | Captures are produced (`--screenshot=`), and the reference rasteriser has PNG round-trip goldens. Golden images for every key screen are not pinned yet. |

## Renderer

| Area | Status | Notes |
| --- | --- | --- |
| Vulkan device, allocator, swapchain, pipelines, frame pacing | **Compiles** | `gpu/vulkan/*`; verified to build and to fail gracefully without a driver. Not executed on hardware in this environment (no Vulkan loader/ICD, no phone). |
| Reference (CPU) backend | **Runs** | Full `gpu::Device` implementation; used for CI, goldens and the headless client. |
| Render graph (ordering, culling, transient aliasing, barriers) | **Runs** | Four passes per frame, stats exposed. |
| Terrain rendering | **Partial** | Mesh cache, uploads, culling, front-to-back / back-to-front ordering all run and submit draws, but the CPU backend currently composites only the pass clear colour, so terrain and UI pixels do not appear in headless captures. **This is an open bug**, not a parity decision. |
| Sky gradient, entities, particles | **Partial** | Pipelines, shaders and vertex formats exist; the sky pass draw was removed from the frame because it painted over the scene. |
| Mobile optimisations | **Implemented, unmeasured** | Two frames in flight, DontCare depth store, no MSAA, nearest filtering, 24-byte terrain vertices, one atlas, bounded uploads, per-frame pools. None of these are performance claims until measured on a device. |
