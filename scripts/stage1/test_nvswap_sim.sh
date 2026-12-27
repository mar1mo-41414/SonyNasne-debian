#!/usr/bin/env bash
# test_nvswap_sim.sh — mngfix_hook.sh の「3. HDD 換装(nvswap)」と、mngfix の nvshow/nvreg を、実機なしで試す。
#   MIPS 版の mngfix を qemu-user で動かし、偽の hdparm・偽の NV(jffs2 のかわりに普通のディレクトリ)・偽の sys1 を使う。
#   必要: mipsel-linux-gnu-gcc、qemu-mipsel-static、busybox(sh の構文互換)
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/../.." && pwd)
W=$(mktemp -d "${TMPDIR:-/tmp}/nvswap_sim.XXXXXX"); trap 'rm -rf "$W"' EXIT
fail() { echo "NG: $*" >&2; exit 1; }
ok() { echo "OK: $*"; }

# --- mngfix をビルド(MIPS 静的)。qemu で動かすラッパーを MF にする ---
mipsel-linux-gnu-gcc -nostdlib -static -fno-pic -mno-abicalls -mips32r2 -O2 -ffreestanding -fno-tree-loop-distribute-patterns \
    -fno-stack-protector -e __start -Wall -o "$W/mngfix.mips" "$ROOT/scripts/tools/mngfix.c"
printf '#!/bin/sh\nexec qemu-mipsel-static %s "$@"\n' "$W/mngfix.mips" > "$W/mngfix"; chmod 755 "$W/mngfix"
"$W/mngfix" selftest | grep -q "selftest: OK" || fail "mngfix selftest"

# --- 偽の hdparm(シリアルとモデルは環境変数で変える) ---
mkdir -p "$W/bin"
cat > "$W/bin/hdparm" <<'EOF'
#!/bin/sh
echo "ATA device, with non-removable media"
echo "	Model Number:       ${FAKE_MODEL:-EXAMPLE NEWMODEL01}"
echo "	Serial Number:      ${FAKE_SERIAL:-NEWDISK0001}"
EOF
chmod 755 "$W/bin/hdparm"

# --- フックから nvswap のブロックだけ取り出す ---
sed -n '/# nvswap_begin/,/# nvswap_end/p' "$ROOT/scripts/stage1/mngfix_hook.sh" > "$W/block.sh"
[ -s "$W/block.sh" ] || fail "フックに nvswap のブロックが無い"
busybox sh -n "$W/block.sh" || fail "busybox sh の構文エラー"

# --- 偽の NV の登録表を、実機と同じ形式で作る(旧 HDD OLDDISK0001 + 外付け USB の 2 レコード) ---
python3 -I - "$ROOT" "$W/nv_template" <<'EOF'
import os, struct, sys, zlib
sys.path.insert(0, sys.argv[1] + "/scripts")
import dlm_crypto as dc
out = sys.argv[2]; os.makedirs(out)
def rec(flag, name, fs, vendor, model, serial):
    r = bytearray(1044); struct.pack_into("<I", r, 0, flag)
    for off, txt in ((4, name), (260, fs), (276, vendor), (532, model), (788, serial)):
        r[off:off + len(txt.encode())] = txt.encode()
    return bytes(r)
def table(recs):
    plain = b"".join(recs); plain += b"\0" * (8192 - len(plain))
    return struct.pack("<I", zlib.crc32(plain) & 0xffffffff) + bytes(dc.NasneBlowfish().chain_encrypt(plain))
internal = rec(1, "hdd0", "xfs", "ATA", "EXAMPLE MODEL000", "OLDDISK0001")
usb = rec(0, "", "vfat", "Example USB", "Example USB Storage", "EXTOLD0001")
open(out + "/10000100", "wb").write(table([internal, usb]))
open(out + "/20000100", "wb").write(table([internal, usb]))          # 実機の NV は、2 つの表とも内蔵+外付けの 2 レコード
open(out + "/10000102", "wb").write(table([internal]))               # (試験 11 用)内蔵だけの表
open(out + "/10000101", "wb").write(table([]))
open(out + "/20000101", "wb").write(table([]))
open(out + "/10001100", "wb").write(b"\x01" * 260)
EOF

run_block() {   # run_block <sys1> <nvdir> : フックの nvswap ブロックを実行して、出力を返す(サブシェルで、実機と同じ変数名)
    ( set +e; D=$1; NVD=$2; MF="$W/mngfix"; HD=/dev/null; export D NVD MF HD; PATH="$W/bin:$PATH"; . "$W/block.sh" ) 2>&1
}
fresh() { rm -rf "$W/sys1" "$W/nv"; mkdir -p "$W/sys1/spi_backup"; cp -r "$W/nv_template" "$W/nv"; }
same() { cmp -s "$1" "$2"; }

# ===== 1. 正常: 旧 HDD の登録を新しい HDD に書き換える。外付け USB の登録は残る =====
fresh; printf 'serial=NEWDISK0001\n' > "$W/sys1/nvswap.request"
out=$(run_block "$W/sys1" "$W/nv")
echo "$out" | grep -q "nvswap: 完了" || { echo "$out"; fail "1: 完了にならない"; }
[ ! -e "$W/sys1/nvswap.request" ] && [ -f "$W/sys1/nvswap.done" ] || fail "1: request が done に改名されていない"
"$W/mngfix" nvshow "$W/nv/10000100" | grep -q "シリアル='NEWDISK0001'" || fail "1: 10000100 が書き換わっていない"
"$W/mngfix" nvshow "$W/nv/10000100" | grep -q "Example USB Storage" || fail "1: 外付け USB の登録が消えた"
"$W/mngfix" nvshow "$W/nv/20000100" | grep -q "モデル='EXAMPLE NEWMODEL'" || fail "1: 20000100 のモデルが違う"
same "$W/nv/10000101" "$W/nv_template/10000101" && same "$W/nv/10001100" "$W/nv_template/10001100" || fail "1: 触らないはずのファイルが変わった"
bk=$(ls -d "$W/sys1/spi_backup/nvswap_before_1") && same "$bk/10000100" "$W/nv_template/10000100" && same "$bk/20000100" "$W/nv_template/20000100" || fail "1: 書き換え前の保存が元と一致しない"
ls "$W/nv" | grep -q nvtmp && fail "1: 一時ファイルが残った"
ok "1. 正常(内蔵 HDD の登録だけ書き換え、外付け USB の登録・他のファイルはそのまま、元を保存、request→done)"

# ===== 2. 再実行: request が無いので何もしない =====
cp -r "$W/nv" "$W/nv_after1"
out=$(run_block "$W/sys1" "$W/nv"); [ -z "$out" ] || fail "2: request が無いのに何か出力した: $out"
diff -r "$W/nv" "$W/nv_after1" >/dev/null || fail "2: NV が変わった"
ok "2. request が無ければ何もしない(冪等)"

# ===== 3. シリアルが違う HDD が挿さっている: 何もしない(request は残る) =====
fresh; printf 'serial=NEWDISK0001\n' > "$W/sys1/nvswap.request"
out=$(FAKE_SERIAL=ZZZ999 run_block "$W/sys1" "$W/nv")
echo "$out" | grep -q "別の HDD 用" || { echo "$out"; fail "3: 別 HDD と判定しない"; }
[ -f "$W/sys1/nvswap.request" ] && diff -r "$W/nv" "$W/nv_template" >/dev/null || fail "3: 書き換えてしまった/request が消えた"
ok "3. 別の HDD が挿さっていれば何もしない(request は残る)"

# ===== 4. NV が見つからない(未マウント/空): 何もしない =====
fresh; printf 'serial=NEWDISK0001\n' > "$W/sys1/nvswap.request"; rm -rf "$W/nv"; mkdir "$W/nv"
out=$(run_block "$W/sys1" "$W/nv")
echo "$out" | grep -q "NV の登録表が見つからない" || { echo "$out"; fail "4: 判定しない"; }
[ -f "$W/sys1/nvswap.request" ] || fail "4: request が消えた"
ok "4. NV の登録表が無ければ何もしない"

# ===== 5. 内蔵 HDD のレコードが無い表(空表): 失敗扱いで request は残る。元は保存される =====
fresh; printf 'serial=NEWDISK0001\n' > "$W/sys1/nvswap.request"; cp "$W/nv_template/10000101" "$W/nv/10000100"
out=$(run_block "$W/sys1" "$W/nv")
echo "$out" | grep -q "nvswap: 失敗" || { echo "$out"; fail "5: 失敗にならない"; }
[ -f "$W/sys1/nvswap.request" ] && [ ! -e "$W/sys1/nvswap.done" ] || fail "5: request が消えた/done ができた"
ok "5. 内蔵 HDD のレコードが無ければ失敗扱い(request は残す)"

# ===== 6. 壊れた表(CRC 不一致): 失敗扱い、ファイルはそのまま =====
fresh; printf 'serial=NEWDISK0001\n' > "$W/sys1/nvswap.request"; printf '\xff' | dd of="$W/nv/10000100" bs=1 seek=100 conv=notrunc 2>/dev/null
cp "$W/nv/10000100" "$W/broken"
out=$(run_block "$W/sys1" "$W/nv"); echo "$out" | grep -q "nvswap: 失敗" || { echo "$out"; fail "6: 失敗にならない"; }
same "$W/nv/10000100" "$W/broken" || fail "6: 壊れた表を書き換えた"
ok "6. CRC が合わない表には書かない"

# ===== 7. 途中まで成功(20000100 だけ失敗)したあとの再試行で、完了する =====
fresh; printf 'serial=NEWDISK0001\n' > "$W/sys1/nvswap.request"; cp "$W/nv_template/10000101" "$W/nv/20000100"
run_block "$W/sys1" "$W/nv" > /dev/null
[ -f "$W/sys1/nvswap.request" ] || fail "7: 失敗したのに request が消えた"
cp "$W/nv_template/20000100" "$W/nv/20000100"      # 直った想定
out=$(run_block "$W/sys1" "$W/nv"); echo "$out" | grep -q "nvswap: 完了" || { echo "$out"; fail "7: 再試行で完了しない"; }
"$W/mngfix" nvshow "$W/nv/20000100" | grep -q "シリアル='NEWDISK0001'" || fail "7: 20000100 が書き換わっていない"
[ -d "$W/sys1/spi_backup/nvswap_before_2" ] || fail "7: 2 回目の保存先(nvswap_before_2)が無い"
ok "7. 失敗したら request を残し、再試行で完了する(保存先は番号が増える)"

# ===== 8. 空き不足で書けない場合の一時ファイル後始末: 読み取り専用ディレクトリ(root でない場合) =====
if [ "$(id -u)" != 0 ]; then
    fresh; printf 'serial=NEWDISK0001\n' > "$W/sys1/nvswap.request"; chmod a-w "$W/nv"
    out=$(run_block "$W/sys1" "$W/nv"); chmod u+w "$W/nv"
    echo "$out" | grep -q "nvswap: 失敗" || { echo "$out"; fail "8: 書けないのに失敗にならない"; }
    same "$W/nv/10000100" "$W/nv_template/10000100" || fail "8: 元のファイルが変わった"
    ok "8. 書けないときは元のファイルを触らず、失敗扱い"
fi
# ===== 9. 外付けの換装: 内蔵はそのまま(すでに一致)で、外付け(vfat)のレコードだけが新しい USB HDD になる =====
fresh; printf 'serial=OLDDISK0001\next-vendor=Example SSD\next-model=Example SSD\next-serial=EXTNEW0001\n' > "$W/sys1/nvswap.request"
out=$(FAKE_MODEL="EXAMPLE MODEL000" FAKE_SERIAL=OLDDISK0001 run_block "$W/sys1" "$W/nv")
echo "$out" | grep -q "nvswap: 完了" || { echo "$out"; fail "9: 完了にならない"; }
echo "$out" | grep -q "外付けの登録も" || fail "9: 外付けの完了表示が無い"
[ -f "$W/sys1/nvswap.done" ] && [ ! -e "$W/sys1/nvswap.request" ] || fail "9: request が done に改名されていない"
"$W/mngfix" nvshow "$W/nv/10000100" | grep -q "ベンダ='Example SSD' モデル='Example SSD' シリアル='EXTNEW0001'" || fail "9: 10000100 の外付けが書き換わっていない"
"$W/mngfix" nvshow "$W/nv/20000100" | grep -q "ベンダ='Example SSD' モデル='Example SSD' シリアル='EXTNEW0001'" || fail "9: 20000100 の外付けが書き換わっていない"
"$W/mngfix" nvshow "$W/nv/10000100" | grep -q "名前='hdd0'.*シリアル='OLDDISK0001'" || fail "9: 内蔵のレコードが変わった"
"$W/mngfix" nvshow "$W/nv/10000100" | grep -q "Example USB Storage" && fail "9: 古い外付けの登録が残った"
same "$W/nv/10000101" "$W/nv_template/10000101" && same "$W/nv/10001100" "$W/nv_template/10001100" || fail "9: 触らないはずのファイルが変わった"
ok "9. 外付けの換装(外付け vfat のレコードだけが新しい識別になり、内蔵・他のファイルはそのまま)"

# ===== 10. 外付けの識別が一部しか無いリクエスト: 何も書かず、request は残る =====
fresh; printf 'serial=OLDDISK0001\next-serial=EXTNEW0001\n' > "$W/sys1/nvswap.request"
out=$(FAKE_MODEL="EXAMPLE NEWMODEL" FAKE_SERIAL=OLDDISK0001 run_block "$W/sys1" "$W/nv")      # モデルが NV の内蔵と違う(確認ループが書き込んでしまう不具合を検出するため)
echo "$out" | grep -q "揃っていない" || { echo "$out"; fail "10: 不完全を検出しない"; }
[ -f "$W/sys1/nvswap.request" ] && [ ! -e "$W/sys1/nvswap.done" ] || fail "10: request が消えた/done ができた"
diff -r "$W/nv" "$W/nv_template" >/dev/null || fail "10: 不完全なリクエストで NV を書き換えた"
ok "10. 外付けの識別が揃っていなければ何も書かない(request は残す)"

# ===== 11. 外付けのレコードが無い表(内蔵だけ)が混じる: 失敗扱い(request は残す) =====
fresh; printf 'serial=OLDDISK0001\next-vendor=V\next-model=M\next-serial=S1\n' > "$W/sys1/nvswap.request"; cp "$W/nv_template/10000102" "$W/nv/10000100"; cp "$W/nv_template/10000102" "$W/nv/20000100"
out=$(FAKE_MODEL="EXAMPLE MODEL000" FAKE_SERIAL=OLDDISK0001 run_block "$W/sys1" "$W/nv")
echo "$out" | grep -q "nvswap: 失敗" || { echo "$out"; fail "11: 外付けのレコードが無いのに失敗にならない"; }
[ -f "$W/sys1/nvswap.request" ] || fail "11: request が消えた"
ok "11. どちらの表にも外付けのレコードが無ければ失敗扱い"

# ===== 12. 外付けのレコードが片方の表にしか無い(実機の NV はこうなる): 無い表はそのまま、ある表だけ書き換えて完了 =====
fresh; printf 'serial=OLDDISK0001\next-vendor=Example SSD\next-model=Example SSD\next-serial=EXTNEW0001\n' > "$W/sys1/nvswap.request"; cp "$W/nv_template/10000102" "$W/nv/10000100"
out=$(FAKE_MODEL="EXAMPLE MODEL000" FAKE_SERIAL=OLDDISK0001 run_block "$W/sys1" "$W/nv")
echo "$out" | grep -q "nvswap: 完了" || { echo "$out"; fail "12: 完了にならない"; }
same "$W/nv/10000100" "$W/nv_template/10000102" || fail "12: 外付けのレコードが無い表を書き換えた"
"$W/mngfix" nvshow "$W/nv/20000100" | grep -q "ベンダ='Example SSD' モデル='Example SSD' シリアル='EXTNEW0001'" || fail "12: 外付けのある表が書き換わっていない"
[ -f "$W/sys1/nvswap.done" ] && [ ! -e "$W/sys1/nvswap.request" ] || fail "12: request が done に改名されていない"
cp -r "$W/nv" "$W/nv_after12"; printf 'serial=OLDDISK0001\next-vendor=Example SSD\next-model=Example SSD\next-serial=EXTNEW0001\n' > "$W/sys1/nvswap.request"
out=$(FAKE_MODEL="EXAMPLE MODEL000" FAKE_SERIAL=OLDDISK0001 run_block "$W/sys1" "$W/nv")
echo "$out" | grep -q "nvswap: 完了" || { echo "$out"; fail "12: 同じ依頼の再実行(すでに一致)が完了にならない"; }
diff -r "$W/nv" "$W/nv_after12" >/dev/null || fail "12: すでに一致なのに NV が変わった"
ok "12. 外付けのレコードが片方の表にしか無くても、ある表だけ書き換えて完了(すでに一致なら何も変えず完了)"
echo "すべて OK"
