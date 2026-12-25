# Performance: what is measured, what is not

## Measured in this environment

Environment: 2 vCPU, ~3 GB RAM, no GPU, no Vulkan loader or ICD. Therefore **every number here is a
CPU-path number from the reference rasteriser**. It says nothing about a phone GPU, and the project's
targets (90 FPS baseline, 120 FPS goal, better 1% lows than the reference client) cannot be
demonstrated here.

Commands and results (`obsidian` built with GCC 12.2, `-O2 -g`, `RelWithDebInfo`):

```
./obsidian --benchmark --benchmark-frames=30 --backend=reference --width=320 --height=180
  frames=30 avg=77.99ms (12.8 fps) p50=73.26 p95=126.69 p99=153.33 1%low=162.70ms (6.1 fps)
  world columns=58 draws=669 passes=4 culled=0

./obsidian --screenshot=/tmp/shot.png --backend=reference --width=800 --height=450
  frames=90 avg=44.56ms (22.4 fps) p50=25.28 p95=144.51 p99=158.46 min=0.36 max=165.53
```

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
