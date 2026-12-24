#!/bin/sh
# Rebuild and rerun all mirror benchmarks in this directory.
# Requires only a C compiler; no Rust toolchain, assets, or Go core needed.
set -eu
cd "$(dirname "$0")"
cc -O3 -std=c11 -Wall -Wextra -o palette_updates_bench palette_updates_bench.c
./palette_updates_bench
cc -O3 -std=c11 -Wall -Wextra -o hashbench hashbench.c
./hashbench
cc -O3 -std=c11 -Wall -Wextra -o queuebench queuebench.c
./queuebench
