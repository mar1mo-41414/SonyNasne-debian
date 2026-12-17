#!/bin/bash
# 救援ブート S1 の initramfs ルート (root_rescue) を組み立てる。
# 使い方: ./mk_rescue_root.sh <出力ディレクトリ> <dropbearmulti> [authorized_keys|-]
#   authorized_keys は公開鍵だけのファイル (機体の /root/.ssh/authorized_keys を使う)。
#   省略または "-" なら鍵を埋め込まない配布版 (鍵は起動時に sys1 の /nasne-rescue/authorized_keys から読む、RESCUE_ALWAYS 版)。
#   秘密鍵は一切含めない。ホスト鍵はイメージに含めず、救援起動時に生成する。
#   環境変数 INIT_DEFS="-DRESCUE_ALWAYS" で /init を BKNL 用の常時救援版にする。
set -eu
OUT="${1:?usage: mk_rescue_root.sh <out_dir> <dropbearmulti> [authorized_keys|-]}"
DB="${2:?dropbearmulti binary required}"
AK="${3:--}"
INIT_DEFS="${INIT_DEFS:-}"
HERE=$(cd "$(dirname "$0")" && pwd)		# newkernel/rescue
INITDIR="$HERE/../initramfs"
CC=${CC:-mipsel-linux-gnu-gcc}
STRIP=${STRIP:-mipsel-linux-gnu-strip}
CFLAGS="-nostdlib -static -fno-pic -mno-abicalls -mips32r2 -Os -fno-builtin"

rm -rf "$OUT"
mkdir -p "$OUT"/{bin,usr/sbin,usr/bin,etc/dropbear,root/.ssh,dev/pts,proc,sys,p3,newroot,tmp,var/run}

# /init (init_rescue.c + dhcp.c) と /bin/sh (rescue_sh.c)
$CC $CFLAGS $INIT_DEFS -e __start -o "$OUT/init" "$INITDIR/init_rescue.c" "$INITDIR/dhcp.c"
$CC $CFLAGS -e __start -o "$OUT/bin/sh" "$INITDIR/rescue_sh.c"
$STRIP "$OUT/init" "$OUT/bin/sh"
chmod 755 "$OUT/init" "$OUT/bin/sh"

# dropbear (multi 本体 + dropbearkey シンボリックリンク)
cp "$DB" "$OUT/usr/sbin/dropbear"
chmod 755 "$OUT/usr/sbin/dropbear"
ln -s ../sbin/dropbear "$OUT/usr/bin/dropbearkey"

# アカウント (公開鍵認証のみ。パスワードは使わない)
cat > "$OUT/etc/passwd" <<'EOF'
root:*:0:0:root:/root:/bin/sh
nobody:*:65534:65534:nobody:/:/bin/sh
EOF
cat > "$OUT/etc/group" <<'EOF'
root:*:0:
nogroup:*:65534:
EOF
cat > "$OUT/etc/shadow" <<'EOF'
root:*:19000:0:99999:7:::
nobody:*:19000:0:99999:7:::
EOF
chmod 644 "$OUT/etc/passwd" "$OUT/etc/group"
chmod 600 "$OUT/etc/shadow"
chmod 700 "$OUT/etc/dropbear" "$OUT/root/.ssh"
chmod 755 "$OUT/root"
if [ "$AK" != "-" ]; then
  cp "$AK" "$OUT/root/.ssh/authorized_keys"
  chmod 600 "$OUT/root/.ssh/authorized_keys"
fi
chmod 1777 "$OUT/tmp"

echo "== root_rescue: $OUT"
find "$OUT" -type f -exec ls -l {} \;
find "$OUT" -type l -exec ls -l {} \;
du -sb "$OUT"
