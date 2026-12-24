# Palette batch-update benchmark

Before/after measurement for `PalettedStorage::apply_runtime_updates`
(`crates/world/src/palette.rs`), the batch path behind every multi-block server
update, piston/inventory-driven edit, and biome palette rewrite.

`palette_updates_bench.c` is a faithful algorithmic mirror of the Rust code,
compiled with `cc -O3`. Variants:

| Variant | Change measured |
|---|---|
| V0 | Original code: std `HashMap`/`HashSet` (SipHash-1-3), two 4096-cell scans with per-cell runtime division |
| V1 | Only the hasher swapped to hashbrown's foldhash |
| V2 | V1 + scan-1 results cached (no second unpack) |
| V4 | V1 + word-at-a-time unpack + sorted-update merge walk |
| V5 | V1 + word-at-a-time unpack + direct-indexed final-update arrays + word-at-a-time packing (**implemented in Rust**) |

Hash tables in the harness use open addressing at hashbrown's 7/8 load factor
with identical capacity sizing for both hashers, so V0→V1 isolates the hash
function (real SipHash-1-3 vs foldhash folded-multiply for integer keys).
V4 and V0 must produce byte-identical palettes/words/counts; the harness
verifies checksum equality across all variants per config and aborts on mismatch.

Caveat: absolute nanoseconds vary with CPU; treat ratios as the signal. The
harness calls the palette-index helper out-of-line, so V0/V1/V2 pay a call cost
the inlined Rust avoids — the *ratios* between variants are conservative for
the structural changes (V2/V4/V5) and exact for the hasher change (V0 vs V1).

Run: `./run.sh` (needs only `cc`). Latest captured output: `results.txt`.
Reproduce on a Rust toolchain with `cargo bench -p world` for the in-tree
Criterion suites (`docs/benchmarks.md`); this harness exists because the
sandbox used for the change had no Rust toolchain or Mojang assets.

## Round 2: hasher swaps and light-queue study

Two further harnesses (same mirror methodology):

- `hashbench.c` — SipHash-1-3 vs foldhash hit-lookup cost for u32, u64,
  `(usize, u64)` tuple, and identifier-string keys (the key shapes used by the
  json-ui LRU caches and the particles bookkeeping/atlas/interner maps, which
  this round moved from std SipHash to hashbrown). Measured 1.3x-1.8x lower
  hash+probe cost per lookup. See `hashbench_results.txt`.
- `queuebench.c` — std VecDeque ring vs a Vec+head-index FIFO for the world
  light solver's increase/darken queues. The Vec+head variant measured
  *slower* (1.46 vs 1.23 ns/op), so the solver queues were left unchanged;
  see `queuebench_results.txt`.
