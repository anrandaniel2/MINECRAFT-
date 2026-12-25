# Obsidian agent instructions

Obsidian is a native C++ Minecraft Bedrock client with its own Vulkan renderer, tuned for mobile
CPUs and GPUs. It replaces the Rust client in this repository, which stays the behavioral reference
until a replacement is validated. The Go core (`core/`) is the networking layer and is preserved.

## Scope and hard limits

- **Do not modify `core/`, `go.work`, or any Go file.** Go multiplayer (Xbox auth, Bedrock protocol,
  RakNet, NetherNet, Realms, encryption, resource-pack transfer) is out of scope. Obsidian talks to it
  only through the existing local stream contract in `crates/bridge/` and `core/internal/bridgecontract`.
- Do not delete or rewrite the Rust crates while a C++ replacement is unvalidated. Port one owner at a
  time, using the Rust crate as the oracle for observable behavior.
- Do not claim parity, performance or platform support without a test or measurement that shows it.
  Label every unverified item as unverified in `obsidian/README.md`.
- Never commit game assets, Mojang files, `.local/` carriers, credentials, traces or captures.

## Layout

| Path | Owns |
| --- | --- |
| `obsidian/src/bridge` | Local stream to the Go core: frame codec, endpoint discovery, session client. |
| `obsidian/src/render` | Vulkan device, queue and swapchain code; device-selection policy. |
| `obsidian/src/...` (future) | World, meshing, entities, UI, input, audio, assets, gameplay, each one owner. |
| `obsidian/tests` | Unit tests. Each test binary covers one module and runs under sanitizers in CI. |
| `obsidian/CMakeLists.txt` | The only build entry point for C++ code. |

Layering: `bridge` and pure policy code depend on nothing platform-specific. Vulkan code depends on
`render` only. Gameplay and UI must not include Vulkan headers. Dependencies flow downward; a
lower module never includes a higher one.

## C++ standards

- C++20, compiled with `-Wall -Wextra -Wpedantic`; warnings are errors in CI once the toolchain
  matrix exists.
- RAII for every resource. Handles are typed (`enum class` or distinct wrapper types), never raw
  integers passed across module boundaries.
- Raw pointers are non-owning observers only. Ownership is `std::unique_ptr`, `std::vector` or a
  value type.
- No global mutable state. Time is passed in by the caller; only the edge code reads the clock.
- No exceptions cross the Vulkan or C ABI boundary. Inside the module, use exceptions only for
  protocol and programmer errors, and document each throw.
- No allocations in per-frame hot paths: reuse buffers, reserve capacity, and avoid virtual calls
  in per-vertex or per-block loops.

## Rendering rules (mobile first)

- Vulkan 1.1 is the baseline. Use timeline semaphores and synchronization2 only when the device
  reports them; keep a fallback path.
- Assume tile-based GPUs (Adreno, Mali, Apple). Prefer render passes with `loadOp`/`storeOp` set
  to `DONT_CARE` when the contents are not needed, transient attachments for depth and
  intermediates, and few render-pass breaks per frame.
- Keep draw calls batched by material. Terrain uses texture arrays or an atlas, never per-block
  descriptor changes.
- Bound the number of frames in flight, and never map GPU memory the GPU may still read.
- Thermal behavior is a requirement: cap workload by measured frame time, not by a fixed quality
  guess, and report throttling rather than hiding it.
- Visual output must match the reference client at equivalent settings. A rendering shortcut that
  changes the look needs an explicit, documented setting.

## Preservation rules

- UI: the existing JSON-UI and OreUI contracts and the Rust screen layouts are the reference. Do not
  redesign screens. Screenshot comparisons against the reference are required before a screen is
  marked ported.
- Gameplay: movement, physics, block interaction, inventory and timing follow the Rust implementation
  exactly where a server can observe them. Pin each such value with a test.
- Protocol: frame limits and framing match `crates/bridge/src/framed.rs`. Never impose stricter
  limits than the reference, and reject malformed framing while skipping odd but well-formed data.

## Tests and verification

- Build and test with CMake: `cmake -S obsidian -B build/obsidian -G Ninja` then
  `cmake --build build/obsidian` and `ctest --test-dir build/obsidian --output-on-failure`.
- Sanitizer runs (`-fsanitize=address,undefined`) are required for any change to memory-owning code.
- Tests never sleep. Wait on a condition with a bounded timeout passed in by the test.
- Tests that need a Vulkan driver or an installed asset carrier skip with a named missing-fixture
  message; they are not disabled.
- Parity tests compare Obsidian with the Rust client on the same scenario: deterministic packet
  bodies byte for byte, and timing separately.

## Documentation

- Keep `obsidian/README.md` accurate: list what is implemented, tested, unverified and missing.
- Give helpers doc comments that state their contract. Do not write comments that repeat a signature
  or that carry process notes.
- The Rust docs under `docs/` and `plan.md` describe the reference client. Update them only when
  Rust behavior changes.

## Branches and delivery

- Work on the branch named in the session note. Do not create or push other branches.
- Commit with descriptive messages. Push with `git push origin <branch>`. Open PRs against `dev`.
- Use the `gh` CLI for pull requests and checks. Never merge without explicit owner authorization.
- Before a PR that changes C++ code: run the CMake build and `ctest` from a clean build directory.
- The synced delivery block below is managed by an external workflow and must stay byte-identical.

<!-- agents-block:start -->
<!-- source: agent-workflows 9479643 sha256:0ab9565a21fa6b0f1263aa45c529cb48c3d6c701c68f57295c91ee530924cbaf -->
- Investigate solo and read-only. For code PRs, run `converge-pr` before readiness or merge. Use Claude Code’s native workflow or pipe JSON to the installed command or Codex launcher in `delivery-loop`. Name it in delegated briefs. Follow stricter repo gates. Check access first and leave the PR open if unavailable.
- Only the owner can skip review. Quote that instruction in the PR body. A changed head needs fresh evidence. After interruption, verify local and remote state before repeating writes. Resume in the same checkout with the same inputs or report the last checked commit and open findings.
- Before coding, find the component that owns the data across repos. Keep one independently shippable behavior per PR. Write up to five verifiable outcomes without prescribing implementation. Only the owner settles product decisions. Get explicit owner authorization for merges, force-pushes, deploys and spending. Decide and report the rest. A size budget is optional and never gates delivery.
- Keep new behavior out of a PR under review or after `Clean head` unless the owner changes its scope. Track unrelated work separately.
- For risky changes, including copying, re-deriving or re-rendering data another component serves or adding a heavy runtime dependency, get two independent designs across the workspace. Choose the smaller one meeting the outcomes. Record ownership, lifetime, failure and rollout in a design note.
- For a fix, show the regression test failing on the old code. Delete what the change replaces.
- Give every role the current outcomes separately from builder notes. Verify each outcome on the draft and proposed fixes. Never weaken checks or undo requested behavior to satisfy review. Change test expectations only when the request warrants it.
- Run one independent review. If it hands back findings, fix them, push and rerun it, up to three rounds per PR, without asking the owner. Add a second opinion for `deep: true` or unresolved prior P0/P1 findings. Size or simplification advice alone never warrants a rewrite. Settle P0/P1 findings with up to two locally verified fix attempts before pushing.
- Require a realistic trigger and material effect. Cover all public API uses the contract permits. Open P0 and P1 findings block readiness and merge; P2/P3 findings are advisory follow-ups. Report the assumption and consequence. P2 fixes add no state, timers, flags or layers. Revert fixes that cause new findings.
- Read advisory bots once on the final head. Settle open findings (verifying fixes or arbitrating P0/P1 rejections), note missing results and never wait for bots. Post replies only with authorization.
- Require green mandatory checks and, where used, Review record on the current head before readiness or merge. Only review tooling writes a clean SHA. Only the owner writes `owner-accepted`. Before handoff or any approval or review request, send **Independent reviewer status** in chat (reviewers, fallback, SHA, counts, fixes and verifiers, required CI and Review record). Include the **Finding / Status / Was it right?** table even if empty. Cover prior risks, repeats and bots with verdicts and evidence. Ask questions last. Finish required device checks before release.
- End the PR body with a `Built by` line naming every builder’s agent and model.
<!-- agents-block:end -->
