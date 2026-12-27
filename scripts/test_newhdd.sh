#!/bin/bash
# nasne_hdd_rebuild.py newhdd(旧 HDD 無しの換装)を、ループデバイスの模擬 HDD で試験する。root が要る(loop・mount)。
#   sudo bash scripts/test_newhdd.sh <公式 v2.60 の KRST3101_0260_SECURE.dlm>
# 実際の HDD の識別(device_identity)と「sys1 と p3 が同じ HDD か」の判定は、模擬の値に差し替える(それ以外は本物の処理)。
# マウント先は /mnt/newhdd_test の下(/mnt 直下は使わない)。
set -u
[ "$(id -u)" = 0 ] || { echo "root で実行してください: sudo bash $0"; exit 1; }
REPO=$(cd "$(dirname "$0")/.." && pwd)
PKG=${1:-}
[ -f "$PKG" ] || { echo "公式パッケージが無い: $PKG"; exit 1; }
M=/mnt/newhdd_test; W=$(mktemp -d)
pass=0; fail=0
ok() { pass=$((pass+1)); }
ng() { fail=$((fail+1)); echo "NG: $*"; }
cleanup() { umount "$M/sys1" "$M/p3" "$M/ext" 2>/dev/null; losetup -D 2>/dev/null; rm -rf "$W"; rmdir "$M/sys1" "$M/p3" "$M/ext" "$M" 2>/dev/null; }
trap cleanup EXIT
mkdir -p "$M/sys1" "$M/p3" "$M/ext"

truncate -s 300M "$W/sys1.img"; truncate -s 600M "$W/p3.img"
L1=$(losetup -f --show "$W/sys1.img"); L3=$(losetup -f --show "$W/p3.img")
mkfs.ext3 -q "$L1"; mkfs.xfs -q "$L3"
mount "$L1" "$M/sys1"; mount "$L3" "$M/p3"

CHIP=0123456789abcdef
# 外付けの .hai(個体ID 入り)を、本物と同じ作りで用意する(nasne_hai.py)
mkdir -p "$W/hai"
python3 -I "$REPO/scripts/nasne_hai.py" gen "$W/hai" --chipid $CHIP --vendor EXTVENDOR --model "EXT Storage" --serial EXTSERIAL0001 >/dev/null 2>&1 \
  || python3 -I "$REPO/scripts/nasne_hai.py" gen --outdir "$W/hai" --chipid $CHIP --vendor EXTVENDOR --model "EXT Storage" --serial EXTSERIAL0001 >/dev/null 2>&1
[ -f "$W/hai/00000000.hai" ] && ok || ng ".hai を作れない(nasne_hai.py の使い方)"

run() {  # run <追加の引数…>: 模擬の識別で newhdd を実行
python3 -I - "$@" <<PY
import sys, os
sys.path.insert(0, "$REPO/scripts")
import nasne_hdd_rebuild as R, nasne_hai
nasne_hai.device_identity = lambda dev: ("ATA", "TESTDISK DEAD", "DEADSERIAL0001")
R._disk_of = lambda path: "/dev/sdTEST"
sys.argv = ["nasne_hdd_rebuild.py", "newhdd", "$PKG", "--sys1", "$M/sys1", "--p3", "$M/p3"] + sys.argv[1:]
R.main()
PY
}

# 1. 引数の誤り: 個体ID の指定が無い / 両方 / 不正
run > "$W/o1.txt" 2>&1; [ $? -ne 0 ] && grep -q "どちらか 1 つ" "$W/o1.txt" && ok || ng "個体ID 無しを拒否しない"
run --chipid xyz > "$W/o2.txt" 2>&1; [ $? -ne 0 ] && grep -q "16 桁の 16 進ではない" "$W/o2.txt" && ok || ng "不正な個体ID を拒否しない"
[ -z "$(ls -A "$M/p3" | grep -v lost+found)" ] && [ ! -e "$M/sys1/nvswap.request" ] && ok || ng "拒否したのに書いた"
# 2. 空でない p3 は拒否する(録画を守る)
touch "$M/p3/some_recording"; run --chipid $CHIP > "$W/o3.txt" 2>&1; [ $? -ne 0 ] && grep -q "空ではない" "$W/o3.txt" && [ ! -e "$M/sys1/nvswap.request" ] && ok || ng "空でない p3 を拒否しない"
rm -f "$M/p3/some_recording"
# 3. 正常: 外付けの .hai から個体ID を読む
run --chipid-from "$W/hai" > "$W/o4.txt" 2>&1; rc=$?
[ $rc = 0 ] && ok || { ng "newhdd が失敗(rc=$rc)"; tail -5 "$W/o4.txt"; }
[ -f "$M/sys1/00550066.dlm" ] && [ ! -e "$M/sys1/00110022.dlm" ] && ok || ng "sys1 の自己修復版 dlm"
grep -qx "serial=DEADSERIAL0001" "$M/sys1/nvswap.request" && grep -qx "model=TESTDISK DEAD" "$M/sys1/nvswap.request" && ok || ng "nvswap.request の中身: $(cat "$M/sys1/nvswap.request" 2>&1)"
[ -f "$M/p3/00000000.hai" ] && [ -f "$M/p3/00000000.hai" ] && [ -f "$M/p3/00000015/10000000.dat" ] && [ -d "$M/p3/00000021/00000001" ] && ok || ng "p3 の初期構造"
# .hai の個体ID と、新 HDD のシリアルが入っていること
python3 -I - <<PY && ok || ng ".hai の中身"
import sys
sys.path.insert(0, "$REPO/scripts")
import nasne_hai
st, calc, _, f = nasne_hai.decode(open("$M/p3/00000000.hai", "rb").read())
g = lambda k: f[k].decode() if isinstance(f[k], bytes) else f[k]
assert st == calc, "検査和"
assert g("chipid") == "$CHIP", g("chipid")
assert g("serial").startswith("DEADSERIAL0001"), g("serial")
PY
# 録画DBの雛形の世代(既定 2)
python3 -I - <<PY && ok || ng "録画DBの雛形の世代"
import sys
sys.path.insert(0, "$REPO/scripts")
import nasne_db
xml, crc_ok, _ = nasne_db.parse(open("$M/p3/00000015/10000000.dat", "rb").read(102400)[:121] if False else open("$M/p3/00000015/10000000.dat", "rb").read().rstrip(b"\0"))
assert crc_ok and b"<gen>00000002</gen>" in xml, xml
PY
# 4. 00110022.dlm(sys1。本体が作る管理ファイル)からも個体ID を読める。final で作った実物の 00110022.dlm を使う
python3 -I - <<PY && ok || ng "00110022.dlm から個体ID"
import sys, argparse, tempfile
sys.path.insert(0, "$REPO/scripts")
import nasne_hdd_rebuild as R
R.ALLOW_UNMOUNTED = True
d = tempfile.mkdtemp()
R.cmd_final(argparse.Namespace(package="$PKG", sys1=d, chipid="$CHIP"))
got = R._chipid_from(d)
assert got == "$CHIP", got
assert R._chipid_from(d + "/00110022.dlm") == "$CHIP"
try:
    R._chipid_from("/nonexistent")
    raise AssertionError("存在しない場所を受け付けた")
except SystemExit as e:
    assert "個体 ID を読めない" in str(e)
PY
echo "結果: $pass 項目 OK、$fail 項目 NG"
[ "$fail" = 0 ]
