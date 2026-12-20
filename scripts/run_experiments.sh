#!/usr/bin/env bash
# Run all G13 headless experiments (M1, M2, M3, and extra recovery) and render graphs/*.png.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${BUILD:-/home/hussain/.cache/dblm-build}"
GRAPHS="$ROOT/graphs"
mkdir -p "$GRAPHS"

echo "=== Building app binaries into $BUILD ==="
cmake -S "$ROOT" -B "$BUILD"
cmake --build "$BUILD" -j

echo "=== Compiling headless M1/M2/M3 experiment runner ==="
gcc -O2 -Wall -Wextra -std=c11 \
  -I"$ROOT/module1-242763/include" \
  -I"$ROOT/module2-242838/include" \
  -I"$ROOT/module3-242748/include" \
  "$ROOT/scripts/experiments.c" \
  "$ROOT/module1-242763/src/lock_table.c" \
  "$ROOT/module2-242838/src/scheduler.c" \
  "$ROOT/module3-242748/src/parser.c" \
  "$ROOT/module3-242748/src/buffer_pool.c" \
  "$ROOT/module3-242748/src/database.c" \
  -lm -o "$BUILD/run_experiments"

echo "=== Running M1, M2, M3 experiments (5 reps per point, fixed seeds) ==="
"$BUILD/run_experiments" "$GRAPHS"

echo "=== Running extra-feature kill-recovery experiment (5 reps, timeout=2000 ms) ==="
bash "$ROOT/extra-feature/workload.sh" --bin "$BUILD" --repeats 5 --timeout-ms 2000 --output "$GRAPHS"

echo "=== Plotting all graphs ==="
python3 "$ROOT/scripts/plot_experiments.py" --graphs "$GRAPHS"
echo "PASS: all experiments and plots complete"
