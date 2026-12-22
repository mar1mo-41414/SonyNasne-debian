#!/bin/bash
# BKNL(SPI のカーネル B スロット)に入れる「常時救援」セグメントを作る。
#   使い方: build_bknl_rescue.sh <作業ディレクトリ> <dropbearmulti> <テンプレート SPI(全体ダンプ。BKNL セグメントの形を借りる)> [dev]
#   できるもの: <作業ディレクトリ>/BKNL_rescue.bin(BKNL スロットへそのまま書けるセグメント)
#   既定は配布用ビルド(local.env を読まず、鍵なし)。第4引数に dev を渡すと local.env の ip=/netconsole= を焼き込む(自分の機体の観測用。配布禁止)。
#   前提: newkernel/build.sh が通る環境、zopfli(apt install zopfli)、dropbearmulti は build_dropbear_rescue.sh で作ったもの。
#   計画・容量: docs/claude/2026-12-18-bknl-rescue-replacement-plan.md
set -euo pipefail
WORK="${1:?usage: build_bknl_rescue.sh <workdir> <dropbearmulti> <template_spi> [dev]}"
DB="${2:?dropbearmulti}"; TPL="${3:?template spi}"; MODE="${4:-dist}"
HERE="$(cd "$(dirname "$0")" && pwd)"; NK="$(cd "$HERE/.." && pwd)"; ROOT="$(cd "$NK/.." && pwd)"
mkdir -p "$WORK"
INIT_DEFS=-DRESCUE_ALWAYS bash "$HERE/mk_rescue_root.sh" "$WORK/root_bknl" "$DB" - >/dev/null
[ "$MODE" = dev ] || export NASNE_NO_LOCAL_ENV=1
# 救援カーネルは systemd を動かさない。配布イメージ(systemd)のために nasne_defconfig へ足した設定(cgroup・名前空間・seccomp・
# fanotify・autofs・tmpfs/ext4 の ACL、IPv6、configfs など)は、救援側では切って、スロット(2,621,440 B)に収める(足したままだと約 64KB 超える)。
SYSTEMD_ONLY="-d CGROUPS -d NAMESPACES -d SECCOMP_FILTER -d SECCOMP -d FANOTIFY -d AUTOFS_FS -d TMPFS_POSIX_ACL -d TMPFS_XATTR -d EXT4_FS_POSIX_ACL -d EXT4_FS_SECURITY -d IPV6 -d CONFIGFS_FS"
XC_CONFIG_EXTRA="-e RD_XZ -d RD_GZIP -e INITRAMFS_COMPRESSION_XZ -d INITRAMFS_COMPRESSION_GZIP --set-val INITRAMFS_ROOT_UID -1 --set-val INITRAMFS_ROOT_GID -1 $SYSTEMD_ONLY" \
  INITRAMFS="$WORK/root_bknl" OUT_DIR="$WORK/kernel" "$NK/build.sh" > "$WORK/kernel-build.log" 2>&1
python3 "$HERE/zopfli_segment.py" "$TPL" "$WORK/BKNL_rescue.bin" --kernel "$WORK/kernel/vmlinux.knl.bin" --slot BKNL --iters 50
python3 "$ROOT/scripts/build_knl.py" verify "$WORK/BKNL_rescue.bin"
SZ=$(stat -c %s "$WORK/BKNL_rescue.bin"); echo "BKNL セグメント $SZ B(上限 2621440、余り $((2621440 - SZ)) B)"
[ "$SZ" -le 2621440 ] || { echo "スロットに収まりません" >&2; exit 1; }
