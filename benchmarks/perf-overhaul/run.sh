#!/bin/sh
# Rebuild and rerun the palette batch-update mirror benchmark.
# Requires only a C compiler; no Rust toolchain, assets, or Go core needed.
set -eu
cd "$(dirname "$0")"
cc -O3 -std=c11 -Wall -Wextra -o palette_updates_bench palette_updates_bench.c
./palette_updates_bench
