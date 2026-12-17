#!/usr/bin/env bash
# 自前 miniroot(nminit + cpio.gz)をビルドする。
#   使い方: build.sh [出力ディレクトリ(既定 ./out)]
#   できるもの: nminit(静的バイナリ)、miniroot.cpio、miniroot.cpio.gz
#   qemu-mipsel-static があれば selftest も実行する。
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${1:-$HERE/out}"; mkdir -p "$OUT"
CC="${CROSS_COMPILE:-mipsel-linux-gnu-}"
CFLAGS=(-EL -mips32r2 -msoft-float -mno-abicalls -fno-pic -mno-shared
        -ffreestanding -fno-builtin -nostdlib -static -O2 -Wall
        -fno-stack-protector)
"${CC}gcc" "${CFLAGS[@]}" -Wl,-e,_start -o "$OUT/nminit" \
  "$HERE/nminit.c" "$HERE/nminit_sys.S" "$HERE/../chainloader/blowfish.c" \
  "$HERE/../chainloader/puff.c" "$HERE/../chainloader/crc32.c" -lgcc
"${CC}size" "$OUT/nminit"
if command -v qemu-mipsel-static >/dev/null 2>&1; then
  echo "== nminit selftest (qemu-mipsel-static) =="
  qemu-mipsel-static "$OUT/nminit" selftest
fi
sed "s|@NMINIT@|$OUT/nminit|g" "$HERE/miniroot.spec" > "$OUT/miniroot.spec.gen"
python3 "$HERE/make_cpio.py" "$OUT/miniroot.spec.gen" "$OUT/miniroot.cpio"
python3 -c "
import gzip, sys
data = open('$OUT/miniroot.cpio','rb').read()
with open('$OUT/miniroot.cpio.gz','wb') as f:
    with gzip.GzipFile(filename='', mode='wb', compresslevel=9, mtime=0, fileobj=f) as g:
        g.write(data)
print('cpio.gz written')
"
ls -l "$OUT/miniroot.cpio.gz"
