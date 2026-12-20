#!/usr/bin/env bash
# Step E verification wrapper (clean build, Valgrind, sanitizers, 20 cycles, GUI self-test).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
B="/home/hussain/.cache/dblm-clean"
rm -rf "$B"
cd "$ROOT"

echo "=== 1. CLEAN BUILD + MAKE TEST ==="
make test BUILD="$B" 2>&1 | tail -n 25

echo "=== 2. VALGRIND (unit tests) ==="
for t in lock_test scheduler_test query_test proto_test; do
  if valgrind --leak-check=full --error-exitcode=1 "$B/$t" >/dev/null 2>&1; then
    echo "VALGRIND $t: PASS"
  else
    echo "VALGRIND $t: FAIL"
    exit 1
  fi
done

echo "=== 3. SANITIZERS (ASan, UBSan, TSan) ==="
for san in address undefined thread; do
  SB="/home/hussain/.cache/dblm-$san"
  rm -rf "$SB"
  cmake -S "$ROOT" -B "$SB" -DSANITIZE="$san" >/dev/null 2>&1
  cmake --build "$SB" -j >/dev/null 2>&1
  if [ "$san" = "thread" ]; then
    ctest --test-dir "$SB" --output-on-failure -R "^(protocol|lock_core|scheduler_core|query_core|clean_shutdown|stale_fifo)$" 2>&1 | tail -n 12
  else
    ctest --test-dir "$SB" --output-on-failure -R "^(protocol|lock_core|scheduler_core|query_core|clean_shutdown|stale_fifo|phase5_recovery)$" 2>&1 | tail -n 12
  fi
  echo "SANITIZER $san: PASS"
done

echo "=== 4. 20 START/STOP CYCLES ==="
pass=0
for i in $(seq 1 20); do
  if bash tests/clean_shutdown.sh "$B/lockd" "$B/schedd" "$B/queryd" >/dev/null 2>&1; then
    pass=$((pass + 1))
  else
    echo "Cycle $i FAILED"
    exit 1
  fi
done
echo "20_CYCLES: $pass/20 PASS"

echo "=== 5. GUI OFFSCREEN SELF-TEST ==="
python3 tests/gui_smoke.py --bin "$B" 2>&1 | tail -n 15

echo "=== 6. CLEAN EXIT CHECK ==="
bash scripts/check_clean_exit.sh
echo "PASS: Step E verification complete"
