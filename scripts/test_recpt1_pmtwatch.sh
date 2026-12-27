#!/bin/bash
# nasne-recpt1 の PMT 解析・受信中の PMT 監視の単体試験(Issue #33: 開いたあとに増える第 2 音声)。
# 本体の該当部分を抜き出し、mipsel(実機と同じ 32 ビット)でビルドして qemu-user で動かす。
# 必要: mipsel-linux-gnu-gcc(libc6-dev-mipsel-cross)、qemu-mipsel-static
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=${1:-$HERE/../packaging/nasne-recpt1/nasne_recpt1.c}
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
H=$W/recpt1_extract.h
{
	echo '/* 自動生成: test_recpt1_pmtwatch.sh が nasne_recpt1.c から抜き出した */'
	echo 'typedef unsigned long u_long_dummy;'
	# 1. MAX_AUDIO と struct svc
	awk '/^#define MAX_SEC 32/{f=1} f{print} /^static struct svc svcs\[MAX_SEC\]/{exit}' "$SRC"
	# 2. parse_pmt
	awk '/^\/\* PMT\(完全なセクション s/{f=1} /^static void feed\(/{exit} f{print}' "$SRC"
	# 3. crc32_mpeg
	awk '/^static unsigned long crc32_mpeg\(.*\) \{/{f=1} f{print} f&&/^}/{exit}' "$SRC"
	# 4. 受信中の PMT 監視
	awk '/^static unsigned long crc32_mpeg\(.*\);$/{f=1} /^static void set\(unsigned long off/{exit} f{print}' "$SRC"
} > "$H"
for need in "parse_pmt" "pmt_watch_feed" "pmt_audio_new" "crc32_mpeg" "struct svc {"; do
	grep -q "$need" "$H" || { echo "抜き出しに失敗: $need が無い" >&2; exit 2; }
done
mipsel-linux-gnu-gcc -static -O1 -Wall -Wno-unused-function -Wno-unused-variable -I"$W" -o "$W/t" "$HERE/test_recpt1_pmtwatch.c"
qemu-mipsel-static "$W/t"
