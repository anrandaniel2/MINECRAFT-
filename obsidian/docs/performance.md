# Performance: what is measured, what is not

## Measured in this environment

Environment: 2 vCPU, ~3 GB RAM, no GPU, no Vulkan loader or ICD. Therefore **every number here is a
CPU-path number from the reference rasteriser**. It says nothing about a phone GPU, and the project's
targets (90 FPS baseline, 120 FPS goal, better 1% lows than the reference client) cannot be
demonstrated here.

Commands and results (`obsidian` built with GCC 12.2, `-O2 -g`, `RelWithDebInfo`):

```
./obsidian --benchmark --frames=30 --backend=reference --width=320 --height=180
  frames=30 avg=73.65ms (13.6 fps) p50=64.70 p95=137.04 p99=141.45 1%low=141.72ms (7.1 fps)
  world columns=59 draws=585 passes=3 culled=0

./obsidian --benchmark --frames=30 --backend=reference --width=640 --height=360
  frames=30 avg=125.55ms (8.0 fps) p50=121.72 p95=245.94 p99=262.78 1%low=269.26ms (3.7 fps)
  world columns=57 draws=746 passes=3 culled=0
```

Column lighting, measured with the same build (`/tmp/light_probe.cpp` in the session notes: one
generated column, seeded then drained): seeding writes the whole open-sky column and queues 87
frontier nodes; the drain finishes in a single bounded `process()` call and the whole column
(generate + seed + propagate) costs 1.9 ms. Before the frontier seeding it was 67.5k nodes and
28 ms per column, which is why lighting lagged the streamer and meshes were built dark.

The large p95/p99 spread is the CPU rasteriser, not the renderer design: the first frames also pay
for column generation and mesh uploads. It is reported because a benchmark that hides its tail is
not a benchmark.

## Not measured (and therefore not claimed)

* FPS on Adreno, Mali or Apple GPUs, at any resolution.
* Memory and thermal behaviour on a phone.
* Comparison with the reference client running on the same hardware.

Any figure for these would have to come from a device run with `--benchmark`, which prints the
backend, device name, resolution, render distance and FOV with the percentile report so two runs can
be compared honestly:

```
obsidian --benchmark --benchmark-frames=3600 --backend=vulkan --width=1920 --height=1080 --set render-distance=12
```

## What should move the numbers, and why

1. **One pass per tile for the world.** Colour and depth clears happen in the terrain pass, depth is
   stored with `DontCare`, and there is no mid-frame resolve, so a TBDR driver keeps the tile
   resident across opaque and translucent geometry.
2. **24-byte terrain vertices.** Positions are the only floats; UVs are 16-bit atlas texels and
   light/AO are bytes. A 16x16x384 column's mesh is ~25% smaller than a 32-byte layout.
3. **Culled meshing.** Hidden faces are never emitted; a column reports its own bounds so distant
   columns cost one frustum test.
4. **Bounded work per frame.** Column production is on worker threads; installation and mesh upload
   are budgeted, so a burst of arrivals cannot stretch a frame.
5. **Two frames in flight.** Three would add latency on a phone compositor and pressure the memory
   the chunk pipeline needs.
6. **Nearest filtering, no MSAA, no bloom, no shadow map.** Each of these would cost bandwidth that
   the terrain pass needs; Bedrock's own look has none of them at this quality tier.

Until (1)-(6) are measured on hardware, they are design arguments, not results.
