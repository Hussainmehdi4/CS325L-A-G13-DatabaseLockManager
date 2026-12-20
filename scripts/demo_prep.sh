#!/usr/bin/env bash
# Prepare environment for G13 15-minute live demo.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${BUILD:-$ROOT/build}"

cd "$ROOT"
if [ "${1:-}" != "" ]; then
  echo "Checking out tag/commit: $1"
  git checkout "$1"
fi

echo "=== Building G13 app ==="
cmake -S "$ROOT" -B "$BUILD"
cmake --build "$BUILD" -j

echo "=== Checking xv6 toolchain & building combined patch ==="
if command -v qemu-system-riscv64 >/dev/null 2>&1 && command -v riscv64-linux-gnu-gcc >/dev/null 2>&1; then
  make -C "$ROOT/xv6" -j"$(nproc)" fs.img kernel/kernel
  echo "xv6 ready. Launch in another terminal: cd xv6 && make qemu CPUS=2"
else
  echo "NOTE: install qemu-system-misc gcc-riscv64-linux-gnu to build/boot xv6"
fi

echo "=== Graphs available ==="
ls -lh "$ROOT/graphs"/*.png 2>/dev/null || echo "Run scripts/run_experiments.sh first"
echo "Demo prep complete. Start GUI with: $BUILD/dblm_gui"
