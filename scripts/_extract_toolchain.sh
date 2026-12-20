#!/usr/bin/env bash
set -euo pipefail
cd /tmp/xv6-debs
apt-get download binutils-riscv64-linux-gnu=2.46-3ubuntu2
DEST="$HOME/.local/xv6-prefix"
mkdir -p "$DEST"
shopt -s nullglob
for deb in *.deb; do
  echo "extract $deb"
  dpkg-deb -x "$deb" "$DEST"
done
echo "---- check ----"
ls -l "$DEST/usr/bin/riscv64-linux-gnu-gcc" "$DEST/usr/bin/qemu-system-riscv64"
"$DEST/usr/bin/riscv64-linux-gnu-gcc" --version | head -1
# qemu may need extra libs
export LD_LIBRARY_PATH="$DEST/usr/lib/x86_64-linux-gnu:${LD_LIBRARY_PATH:-}"
"$DEST/usr/bin/qemu-system-riscv64" --version | head -1 || ldd "$DEST/usr/bin/qemu-system-riscv64" | grep 'not found' || true
