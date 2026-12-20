#!/usr/bin/env bash
# Shared Phase 0 regression test for a FIFO left behind by a crash.
set -eu
grant=/tmp/dblm_lock_grant
abort=/tmp/dblm_lock_abort
if [[ -e "$grant" || -L "$grant" || -e "$abort" || -L "$abort" ]]; then
  echo "Refusing to replace an existing FIFO" >&2
  exit 1
fi
pid=
cleanup() {
  if [[ -n "$pid" ]]; then kill -TERM "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi
  rm -f "$grant" "$abort"
}
trap cleanup EXIT
mkfifo -m 600 "$grant"
# VIVA: keep the old inode open so the replacement cannot reuse its inode number.
exec 9<>"$grant"
old=$(stat -Lc '%d:%i' /proc/$$/fd/9)
"$1" & pid=$!
ready=0
for n in {1..100}; do
  if [[ -p "$grant" && -p "$abort" ]]; then ready=1; break; fi
  kill -0 "$pid" 2>/dev/null || break
  sleep 0.05
done
[[ "$ready" = 1 ]] || { echo "Startup timed out"; exit 1; }
new=$(stat -Lc '%d:%i' "$grant")
[[ "$old" != "$new" ]] || { echo "Stale FIFO was not replaced"; exit 1; }
kill -TERM "$pid"
wait "$pid"
pid=
[[ ! -e "$grant" && ! -e "$abort" ]]
echo "PASS: stale FIFO replaced, startup and shutdown completed"