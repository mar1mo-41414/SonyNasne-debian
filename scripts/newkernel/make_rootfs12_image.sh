#!/usr/bin/env bash
# build_rootfs12.sh で作った Debian 12 の rootfs ディレクトリから、ext4 のイメージ(ループ用)を作る。
#   使い方: sudo scripts/newkernel/make_rootfs12_image.sh <rootfsディレクトリ> <出力 root.img> [サイズ MiB(既定1024)]
set -euo pipefail
SRC="${1:?rootfs ディレクトリ}"; OUT="${2:?出力ファイル}"; MB="${3:-1024}"
[ "$(id -u)" -eq 0 ] || { echo "root が必要です" >&2; exit 1; }
rm -f "$OUT"
truncate -s "${MB}M" "$OUT"
# 配布イメージ(2026-12-18 方針: p3 へ直接書き、初回起動で p3 いっぱいまで広げる)。
#   ジャーナルあり(HDD に直置きなので電源断対策。サイズは広げても変わらないので 128MiB を最初から確保)、
#   -i 32768(広げたあとの inode 数。既定の 16384 だと広げても 1GiB 時点で足りず、録画用には多すぎる)
mkfs.ext4 -q -F -L nasne-root -O ^metadata_csum,^64bit -J size=128 -i 32768 -d "$SRC" "$OUT"
e2fsck -fn "$OUT" | tail -1
ls -ls "$OUT"
