#!/usr/bin/env bash
set -euo pipefail
DEST="$HOME/.local/xv6-prefix"
STAGE=/tmp/xv6-qemu
rm -rf "$STAGE"
mkdir -p "$STAGE"
cd "$STAGE"
mapfile -t pkgs < <(apt-cache depends --recurse --no-recommends --no-suggests \
  --no-conflicts --no-breaks --no-replaces --no-enhances qemu-system-riscv \
  | grep -E '^[a-zA-Z0-9]' | sed 's/:amd64//;s/:any//' | sort -u)
need=()
for p in "${pkgs[@]}"; do
  dpkg -s "$p" >/dev/null 2>&1 || need+=("$p")
done
echo "MISSING ${#need[@]}"
printf '  %s\n' "${need[@]}"
apt-get download "${need[@]}"
for deb in *.deb; do
  dpkg-deb -x "$deb" "$DEST"
done
export PATH="$DEST/usr/bin:$PATH"
export LD_LIBRARY_PATH="$DEST/usr/lib/x86_64-linux-gnu:${LD_LIBRARY_PATH:-}"
qemu-system-riscv64 --version | head -1
riscv64-linux-gnu-gcc --version | head -1
ldd "$(command -v qemu-system-riscv64)" | grep 'not found' || echo "qemu libs OK"
