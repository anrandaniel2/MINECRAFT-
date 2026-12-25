# Obsidian (C++ client)

Status: **early foundation.** Obsidian is not a playable client yet. The Rust client in the
repository root (`crates/`, `app/`) is still the shipped product and the behavioral reference.
Go core (`core/`) is unchanged and remains the multiplayer layer.

## Implemented and tested

| Component | Files | Verification |
| --- | --- | --- |
| Local-stream frame codec | `src/bridge/frame_codec.*` | `frame_codec_test`: u32 big-endian prefix, zero-length and oversize rejection before buffering, split and back-to-back frames. Same wire format as `crates/bridge/src/framed.rs`. |
| Session endpoint path | `src/bridge/endpoint.*` | `endpoint_test`: normalization and hashed-fallback vectors copied from `crates/bridge/src/endpoint.rs`. |
| Session client (POSIX) | `src/bridge/session_client.*` | `session_client_test`: real Unix socket with an in-process listener. Checks readiness (mode 0600), socket type, owner, round trip, back-to-back frames, timeout, peer close. |
| SHA-256 | `src/support/sha256.*` | `sha256_test`: FIPS 180-4 vectors. Needed for the endpoint fallback name. |
| Result type | `src/support/result.h` | Used because GCC 12 lacks `std::expected`. Exercised by the tests above. |
| GPU device-selection policy | `src/render/device_selection.*` | `device_selection_test` with synthetic devices: API version, timeline semaphores, graphics and present queues, integrated-first ranking. |
| Vulkan 1.1 probe | `src/render/vulkan_probe.*` | `vulkan_probe_test`: runs the real loader. Reports "no driver" and skips device checks when none is installed. |

All six test binaries pass under AddressSanitizer and UBSan with GCC 12 in the development sandbox.

## Verified only partly

- **Vulkan devices.** The sandbox has the Vulkan loader (built from Khronos source) but no driver,
  so the device path of the probe has not run on a real device there. CI installs Mesa's lavapipe
  (`mesa-vulkan-drivers`) and runs the same test on it; see `.github/workflows/obsidian.yml`.
- **Session against the real Go core.** The client is tested against an in-process listener that
  publishes the endpoint the way the core does. It has not yet been run against a built
  `bedrock-core` binary. That is the next integration test to add.

## Not started

- Swapchain, logical device, render graph, shaders, frame scheduling.
- Window, input, audio, asset loading, world, meshing, entities, physics, gameplay, UI, JSON-UI and
  OreUI ports.
- Android and other platform builds.
- Parity tests against the Rust client, screenshot comparisons, and any performance measurement.

## Build and test

```sh
cmake -S obsidian -B build/obsidian -G Ninja -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined"
cmake --build build/obsidian
ctest --test-dir build/obsidian --output-on-failure
```

Requires C++20, CMake 3.22 or newer, and the Vulkan loader and headers (`libvulkan-dev` on Debian and
Ubuntu). Without the loader the Vulkan probe is skipped by CMake and only the core tests build.

The Vulkan headers are a build-time dependency under the Khronos license. Nothing from the loader or
headers ships in this tree yet; when a binary that links the loader is packaged, its license notice
must be added to `THIRD_PARTY_NOTICES.md`.

## Open decisions

- `AGENTS.md` was rewritten for this project. The synced delivery block at its end is unchanged.
- The Rust-side policy in `tools/architecture/policy.toml` does not cover C++ modules. Obsidian has
  no architecture gate yet; its layering rules are in `AGENTS.md`.
- Porting order. The next owners are the Go-core session handshake (`crates/client-session`
  equivalent), then the renderer swapchain, then terrain. Each one uses the matching Rust crate as the
  oracle.
