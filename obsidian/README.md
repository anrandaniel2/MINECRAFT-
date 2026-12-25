# Obsidian (C++ client, stage 1 foundation)

Status: **foundation only.** This directory is not a playable client. The Rust
Cinnabar client in the repository root remains the functional reference and the
shipped product. Nothing here replaces it yet.

## What exists

| Component | Path | State |
| --- | --- | --- |
| Local-stream frame codec | `src/bridge/frame_codec.*` | Implemented and tested. Byte-compatible with `crates/bridge/src/framed.rs` (u32 big-endian length, nonempty, bounded by `MAX_FRAME_LEN` = 64 MiB, header checked before buffering). |
| GPU device and queue selection policy | `src/render/device_selection.*` | Implemented and tested as pure logic. Integrated GPUs are preferred; timeline semaphores and graphics+present are required. |
| Vulkan loader probe | `src/render/vulkan_probe.cpp` | **Not written.** Built only when the Vulkan loader is found; the sandbox has no loader, so it cannot be built or run here. |

Tests: `ctest` runs `frame_codec_test` and `device_selection_test`. Both pass
under AddressSanitizer and UBSan with GCC 12.

## Build

```sh
cmake -S obsidian -B build/obsidian -G Ninja
cmake --build build/obsidian
ctest --test-dir build/obsidian --output-on-failure
```

Requires C++20 and CMake 3.22 or newer.

## Not yet done

- No Vulkan instance, device, swapchain, render graph or shaders.
- No platform window or input layer.
- No connection to the Go core: `connect_session` and the session handshake are
  not ported. The codec is the only part of the boundary implemented.
- No world, chunk, entity, physics, UI, audio or asset code.
- No Android build. The existing `packaging/android` path is untouched.
- No parity tests against the Rust client, and no performance measurements.

## Open decisions

- `AGENTS.md` says client behavior is written in Rust and that Go owns Go-library
  integrations. A C++ client conflicts with that policy. Ownership of the
  replacement must be settled before C++ code takes over any Rust crate's role.
- Rewriting every subsystem in one step is not a controlled migration. The
  reimplementation has to proceed one owner at a time, with the Rust crate as the
  behavioral oracle for each.
