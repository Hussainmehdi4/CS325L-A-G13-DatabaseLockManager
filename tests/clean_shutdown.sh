#!/usr/bin/env bash
# Owner: shared. Check signal shutdown and FIFO ownership.
set -eu
paths=(/tmp/dblm_lock_req /tmp/dblm_lock_grant /tmp/dblm_lock_abort /tmp/dblm_txn_ops /tmp/dblm_result)
for path in "${paths[@]}"; do
  if [[ -e "$path" || -L "$path" ]]; then
    echo "Refusing to run while $path exists" >&2
    exit 1
  fi
done
pids=()
cleanup() {
  for pid in "${pids[@]}"; do kill -TERM "$pid" 2>/dev/null || true; done
  for pid in "${pids[@]}"; do wait "$pid" 2>/dev/null || true; done
}
trap cleanup EXIT
for exe in "$@"; do "$exe" & pids+=("$!"); done
for attempt in {1..100}; do
  ready=1
  for path in "${paths[@]}"; do [[ -p "$path" ]] || ready=0; done
  (( ready )) && break
  sleep 0.05
done
(( ready )) || { echo "FIFO startup failed"; exit 1; }
for pid in "${pids[@]}"; do kill -INT "$pid"; done
for pid in "${pids[@]}"; do wait "$pid"; done
pids=()
for path in "${paths[@]}"; do
  [[ ! -e "$path" && ! -L "$path" ]] || { echo "Leftover: $path"; exit 1; }
done
echo "PASS: all daemons reaped and FIFOs removed"
