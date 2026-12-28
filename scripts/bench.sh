#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p results
for n in 10000 100000 1000000; do
  ./build/lsm_bench "$n" | tee "results/run-$n.txt"
done
