#!/usr/bin/env bash
# Apply patches/combined.patch to a clean xv6 checkout, build it, and run all 3 tests in QEMU.
# Usage: bash scripts/verify_patches.sh [path-to-clean-xv6]
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PATCH="$ROOT/patches/combined.patch"
CLEAN_SRC="${1:-}"
TMPDIR="$(mktemp -d /tmp/xv6-verify.XXXXXX)"
trap 'rm -rf "$TMPDIR"' EXIT

if [ ! -f "$PATCH" ]; then
  echo "Missing patch: $PATCH" >&2
  exit 1
fi

if ! command -v qemu-system-riscv64 >/dev/null 2>&1 || ! command -v riscv64-linux-gnu-gcc >/dev/null 2>&1; then
  echo "BLOCKED: missing qemu-system-riscv64 or riscv64-linux-gnu-gcc." >&2
  echo "Install with: sudo apt update && sudo apt install -y qemu-system-misc gcc-riscv64-linux-gnu" >&2
  exit 2
fi

if [ -n "$CLEAN_SRC" ] && [ -d "$CLEAN_SRC" ]; then
  cp -r "$CLEAN_SRC" "$TMPDIR/xv6"
else
  git clone --depth 1 https://github.com/mit-pdos/xv6-riscv.git "$TMPDIR/xv6"
fi

cd "$TMPDIR/xv6"
# Strip leading xv6/ prefix if patch was created with git diff from repo root.
if grep -q '^diff --git a/xv6/' "$PATCH" || grep -q '^--- a/xv6/' "$PATCH"; then
  patch -p2 < "$PATCH"
else
  patch -p1 < "$PATCH"
fi

make -j"$(nproc)" fs.img kernel/kernel

# Wait for the xv6 shell prompt before typing. Sending the three commands
# during boot drops the first character ("locktest" becomes "ocktest").
python3 - << 'PY'
import os, select, subprocess, sys, time

cwd = os.getcwd()
proc = subprocess.Popen(
    ["make", "qemu", "CPUS=2"],
    cwd=cwd,
    stdin=subprocess.PIPE,
    stdout=subprocess.PIPE,
    stderr=subprocess.STDOUT,
)
fd = proc.stdout.fileno()
os.set_blocking(fd, False)
data = b""

def pump(timeout, stop=None, start=0):
    global data
    deadline = time.time() + timeout
    while time.time() < deadline:
        if stop is not None and data.find(stop, start) != -1:
            return True
        remaining = deadline - time.time()
        if remaining <= 0:
            break
        ready, _, _ = select.select([fd], [], [], min(0.2, remaining))
        if not ready:
            continue
        chunk = os.read(fd, 4096)
        if not chunk:
            return False
        data += chunk
        sys.stdout.buffer.write(chunk)
        sys.stdout.buffer.flush()
        if stop is not None and data.find(stop, start) != -1:
            return True
    return stop is not None and data.find(stop, start) != -1

if not pump(40, b"$ ", 0):
    print("FAIL: xv6 shell prompt never appeared", file=sys.stderr)
    proc.kill()
    sys.exit(1)

for cmd, limit in ((b"locktest\n", 30), (b"quantumtest\n", 40), (b"procstattest\n", 30)):
    start = len(data)
    proc.stdin.write(cmd)
    proc.stdin.flush()
    if not pump(limit, b"$ ", start):
        print(f"FAIL: timed out waiting for shell after {cmd!r}", file=sys.stderr)

proc.terminate()
try:
    proc.wait(timeout=5)
except subprocess.TimeoutExpired:
    proc.kill()

text = data.decode("utf-8", "replace")
failed = False
for name in ("locktest", "quantumtest", "procstattest"):
    if f"PASS: {name} ALL PASSED" in text:
        print(f"RESULT {name}: PASS")
    else:
        print(f"RESULT {name}: FAIL")
        failed = True
sys.exit(1 if failed else 0)
PY
