#!/usr/bin/env bash
set -euo pipefail
DEST="$HOME/.local/xv6-prefix"
export PATH="$DEST/usr/bin:$PATH"
echo "sysroot: $(riscv64-linux-gnu-gcc -print-sysroot)"
echo "search:"
riscv64-linux-gnu-gcc -print-search-dirs | head -20
echo "---- unshare ----"
if unshare --user --map-root-user --mount true 2>/tmp/unshare.err; then
  echo UNSHARE_OK
else
  echo UNSHARE_FAIL
  cat /tmp/unshare.err
fi
echo "---- dirs ----"
ls -d "$DEST/usr/riscv64-linux-gnu" "$DEST/usr/lib/gcc-cross" "$DEST/usr/share/qemu" 2>&1 | head
