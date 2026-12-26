# Benchmark status

`obsidian_benchmark` measures CPU chunk meshing iterations and prints elapsed seconds plus a checksum. It is a diagnostic microbenchmark, not an acceptance measurement.

```sh
obsidian/build/obsidian_benchmark
```

A meaningful renderer benchmark must additionally record:

- exact adapter, driver, ICD, resolution, render scale, and settings;
- the same native scene and frame sequence for both implementations;
- CPU frame preparation, upload, GPU execution, presentation, and join/streaming phases separately;
- average and percentile frame times, p99/p99.9 hitches, and retained memory;
- repeated paired runs on equivalent hardware, without competing builds or gameplay.

No such renderer measurement has been run. In particular, the offscreen smoke test and CPU meshing benchmark do not measure mobile GPU performance, displayed frame pacing, join time, or Bedrock parity.
