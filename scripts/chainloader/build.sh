#!/usr/bin/env bash
# チェーンローダー(xcloader)をビルドする。
#   使い方: build.sh [出力ディレクトリ(既定 ./out)]
#   できるもの: xcloader.elf、xcloader.bin(生バイナリ)、
#               xcloader.knl.bin(先頭 0x40000 のゼロ埋め込み。KNL ペイロード用)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${1:-$HERE/out}"; mkdir -p "$OUT"
CC="${CROSS_COMPILE:-mipsel-linux-gnu-}"
CFLAGS=(-EL -mips32r2 -msoft-float -mno-abicalls -fno-pic -mno-shared -ffreestanding -fno-builtin -nostdlib -O2 -Wall
        -fno-tree-loop-distribute-patterns -fno-stack-protector -fno-delete-null-pointer-checks -mno-llsc)
"${CC}gcc" "${CFLAGS[@]}" -Wa,-mips32r2 -c "$HERE/start.S" -o "$OUT/start.o"
OBJS=("$OUT/start.o")
for f in main net netboot sata ext3 spi bknl cfg blowfish sha256 puff crc32 dbgmon; do
  "${CC}gcc" "${CFLAGS[@]}" -c "$HERE/$f.c" -o "$OUT/$f.o"
  OBJS+=("$OUT/$f.o")
done
"${CC}gcc" "${CFLAGS[@]}" -static -Wl,-T,"$HERE/link.ld" -Wl,--build-id=none -o "$OUT/xcloader.elf" "${OBJS[@]}" -lgcc
"${CC}objcopy" -O binary -S "$OUT/xcloader.elf" "$OUT/xcloader.bin"
{ head -c $((0x40000)) /dev/zero; cat "$OUT/xcloader.bin"; } > "$OUT/xcloader.knl.bin"
"${CC}size" "$OUT/xcloader.elf"
ls -l "$OUT/xcloader.bin" "$OUT/xcloader.knl.bin"
echo "エントリ: $(LC_ALL=C "${CC}readelf" -h "$OUT/xcloader.elf" | awk '/Entry point/{print $4}')"
