#!/usr/bin/env bash
# Verify clean shutdown: no defunct zombies, no stray daemons, no leftover /tmp/dblm_* FIFOs.
set -euo pipefail

BAD=0
echo "=== Defunct processes ==="
ZOMBIES="$(ps -ef | awk '$8 ~ /Z/ || $0 ~ /<defunct>/' | grep -v awk || true)"
if [ -n "$ZOMBIES" ]; then
  echo "$ZOMBIES"
  BAD=1
else
  echo "None"
fi

echo "=== Running dblm daemons ==="
PROCS="$(ps -ef | grep -E '/(lockd|schedd|queryd|txn_worker|lm_audit|query_exec)( |$)' | grep -v grep || true)"
if [ -n "$PROCS" ]; then
  echo "$PROCS"
  BAD=1
else
  echo "None"
fi

echo "=== Remaining /tmp/dblm_* FIFOs ==="
FIFOS="$(find /tmp -maxdepth 1 -name 'dblm_*' -type p 2>/dev/null || true)"
if [ -n "$FIFOS" ]; then
  echo "$FIFOS"
  BAD=1
else
  echo "None"
fi

if [ "$BAD" -ne 0 ]; then
  echo "FAIL: leftover processes or FIFOs detected"
  exit 1
fi
echo "PASS: clean exit verified (no zombies, no daemons, no FIFOs)"
