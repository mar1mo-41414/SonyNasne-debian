#!/bin/sh
# nasne を、Debian 側から「公式ファーム(v2.60)」へ戻す(外付け書き込み器・HDD の取り外しは要らない)。
#
# 実行文脈: 配布版の起動(init_boot_conv)の「回復経路・分岐2」で、sys2(/dev/sda2、ext3)へ switch_root された直後。
#   sys2 の /installer.sh として PID1 から呼ばれる(変換インストーラーと同じ入口。この時点で p3 はマウントされていない)。
#   stage_return_ofw.sh が、sys2 の /installer.sh をこのファイルに差し替え、p3 の「完了の印」を外して、次の起動でここへ落とす。
#
# 仕事(すべて冪等。電源断で止まっても、次の起動で同じ入口から続きをやる):
#   0. 入力の検査(破壊的な操作の前に全部)。公式 v2.60 の 3 セグメント(sys1 の 33004400/、更新前の控え)の SHA-256、
#      SPI のバックアップ(sys1 の spi_backup/spi_mtd0.bin)の SHA-256、同梱物の SHA-256。1 つでも違えば、何もせずに止まる。
#      バックアップを使わないとき(SPI_MODE=official)は、バックアップの代わりに、今の SPI の KNL スロット A・RFS の
#      先頭 64KB 以降が、公式パッケージから導いた内容(同梱の a_rest.bin・rfs_rest.bin)と一致することを確かめる(違えば止まる)
#   1. p3: XFS を作り直し(公式と同じオプション)、p3init の初期構造(.hai・録画 DB の雛形・空のディレクトリ群)を展開
#   2. sys1: 公式の v2.60 一式(トップの 00550066/00110022 と、両バンク)を置く。変換の痕跡(boot/ 等)はまだ消さない
#   2b. NV(旧 HDD 無しの換装。EXPECT に NV_NEW_SHA256 があるときだけ): 本体の NV(/dev/mtd1)が覚えている「内蔵 HDD」の登録が今の HDD と
#      違うとき、公式は固まる。stage_return_ofw.py が内蔵のレコードだけを今の HDD に書き換えて作った NV(nv_new.bin)を、SPI を書く前に書く。
#      元の NV は sys1 の spi_backup/nv_before_hddfix.bin に残す。途中で電源が落ちたら、次の起動で最初から書き直す(元の NV と一致する
#      バックアップがあるときだけ)。外付けなど、ほかのレコード・世代は変えていない NV
#   3. SPI: 変換が書いた 3 箇所を、バックアップの内容へ戻す。順序は「RFS 先頭 → BKNL(スロット B)→ KNL 先頭(スロット A)」。
#      A を最後にすることで、途中で電源が切れても、起動できる状態(ローダー/救援、または公式)が残る
#   4. 書き戻した SPI 全体をバックアップと突き合わせ、一致したら、変換の痕跡を片付けて再起動。
#      バックアップを使わないとき(SPI_MODE=official)は、書く前の SPI 全体を控えておき、「控え + 3 箇所を導いた内容に置き換えたもの」と
#      突き合わせる(= 3 箇所以外は 1 バイトも変わっていない)
#
# 環境変数(試験用): SYS1_DEV P3_DEV MTD_DEV MTD_NV_DEV RET D MTDTOOL TEST(1 のとき: 再起動しない・proc/dev をマウントしない・DHCP しない)
PATH=/bin:/sbin:/usr/bin:/usr/sbin
export PATH
: "${SYS1_DEV:=/dev/sda1}" "${P3_DEV:=/dev/sda3}" "${MTD_DEV:=/dev/mtd0}" "${MTD_NV_DEV:=/dev/mtd1}"
: "${RET:=/ret}" "${D:=/disk0}" "${MTDTOOL:=$RET/mtdtool}" "${P3:=/p3}"
STATE="$D/.ofw-return-state"
LOGF="$D/ofw-return.log"

log() {
	echo "ofw-return: $*"
	[ -d "$D" ] && echo "$(date '+%F %T') $*" >> "$LOGF" 2>/dev/null
}

fail() {
	log "FAILED: $* — 停止します(破壊的な操作の前なら、何も変わっていません)"
	sync
	while true; do sleep 3600; done
}

sha_of() { sha256sum "$1" 2>/dev/null | cut -d' ' -f1; }
have_state() { grep -qx "$1" "$STATE" 2>/dev/null; }
set_state() { echo "$1" >> "$STATE"; sync; log "state: $1"; }

# ---------- 基本のマウント ----------
if [ -z "$TEST" ]; then
	mkdir -p /proc /sys /dev /tmp "$D" "$P3"
	mount -t proc proc /proc 2>/dev/null
	mount -t sysfs sysfs /sys 2>/dev/null
	mount -t devtmpfs devtmpfs /dev 2>/dev/null
	mkdir -p /dev/pts; mount -t devpts devpts /dev/pts 2>/dev/null
	[ -c /dev/kmsg ] || mknod /dev/kmsg c 1 11 2>/dev/null
	[ -c /dev/kmsg ] && exec </dev/null >/dev/kmsg 2>&1
fi
mkdir -p "$D" "$P3"
mount -t ext3 "$SYS1_DEV" "$D" 2>/dev/null || mount -t ext4 "$SYS1_DEV" "$D" 2>/dev/null || {
	echo "ofw-return: sys1 をマウントできない — 停止"; while true; do sleep 3600; done; }
log "start (RET=$RET, SYS1=$SYS1_DEV, P3=$P3_DEV, MTD=$MTD_DEV)"

[ -f "$RET/ARMED" ] || fail "$RET/ARMED が無い(このスクリプトは stage_return_ofw.sh で装填されたときだけ動く)"
. "$RET/EXPECT" || fail "EXPECT を読めない"
: "${SPI_MODE:=backup}"

# ---------- 0. 入力の検査(破壊的な操作の前に、全部) ----------
OFWB="$D/33004400"
for f in 00110022 00220033 00440055 00550066; do
	[ -f "$OFWB/$f.dlm" ] || fail "公式の控え $OFWB/$f.dlm が無い"
done
got=$(cat "$OFWB/00220033.dlm" "$OFWB/00440055.dlm" "$OFWB/00550066.dlm" | sha256sum | cut -d' ' -f1)
[ "$got" = "$OFW_PKG_SHA256" ] || fail "公式 v2.60 の控え(33004400/)の SHA-256 が違う: $got"
SPI_FILES=""
if [ "$SPI_MODE" = official ]; then
	# バックアップを使わない: 公式パッケージから導いた a_rest・rfs_rest と、今の SPI を突き合わせる(読むだけ)
	SPI_FILES="a_rest.bin rfs_rest.bin"
else
	BK="$D/spi_backup/spi_mtd0.bin"
	[ -f "$BK" ] || fail "SPI のバックアップ $BK が無い"
	[ "$(stat -c %s "$BK")" = "13631488" ] || fail "SPI のバックアップのサイズが違う"
	[ "$(sha_of "$BK")" = "$BACKUP_SHA256" ] || fail "SPI のバックアップの SHA-256 が違う"
fi
for f in p3init.tar mtdtool rfs_head.bin b_slot.bin a_head.bin $SPI_FILES p3patch/manifest p3patch/blob; do
	want=$(grep " $f\$" "$RET/SUMS" | cut -d' ' -f1)
	[ -n "$want" ] && [ "$(sha_of "$RET/$f")" = "$want" ] || fail "同梱物 $f の SHA-256 が違う"
done
[ -e "$MTD_DEV" ] || fail "$MTD_DEV が無い"
[ -e "$P3_DEV" ] || fail "$P3_DEV が無い"
# NV(旧 HDD 無しの換装): 同梱の nv_new.bin と、今の NV が「準備したときの NV」か(違えば、何も書かずに止まる)
NV_FIX=0
NVBK="$D/spi_backup/nv_before_hddfix.bin"
if [ -n "$NV_NEW_SHA256" ]; then
	NV_FIX=1
	[ -e "$MTD_NV_DEV" ] || fail "$MTD_NV_DEV が無い"
	want=$(grep " nv_new.bin\$" "$RET/SUMS" | cut -d' ' -f1)
	[ -n "$want" ] && [ "$want" = "$NV_NEW_SHA256" ] && [ "$(sha_of "$RET/nv_new.bin")" = "$want" ] || fail "同梱物 nv_new.bin の SHA-256 が違う"
	if ! have_state nv; then
		"$MTDTOOL" dump "$MTD_NV_DEV" 0x0 0x2f0000 "$RET/nv_cur.bin" >/dev/null || fail "NV の読み出し"
		cur=$(sha_of "$RET/nv_cur.bin")
		if [ "$cur" = "$NV_ORIG_SHA256" ] || [ "$cur" = "$NV_NEW_SHA256" ]; then
			:
		elif [ -f "$NVBK" ] && [ "$(sha_of "$NVBK")" = "$NV_ORIG_SHA256" ]; then
			log "NV: 書き込みの途中で止まった状態(元の NV のバックアップと一致するものが sys1 にある)。最初から書き直す"
		else
			fail "今の NV(SHA-256 $cur)が、準備したときの NV($NV_ORIG_SHA256)と違う(準備のあとで NV が変わった)。何も書かずに止まる"
		fi
	fi
fi
if [ "$SPI_MODE" = official ]; then
	# 今の SPI が、変換直後の想定の状態か(KNL スロット A・RFS の先頭 64KB 以降が公式 v2.60 のまま)。違えば、何も書かずに止まる
	"$MTDTOOL" dump "$MTD_DEV" 0x110000 "$A_REST_LEN" "$RET/cur_a_rest.bin" >/dev/null || fail "SPI(KNL スロット A)の読み出し"
	cmp -s "$RET/cur_a_rest.bin" "$RET/a_rest.bin" || fail "今の SPI の KNL スロット A が、公式 v2.60 の本体と一致しない(想定外の SPI。何も書かずに止まる)"
	"$MTDTOOL" dump "$MTD_DEV" 0x610000 "$RFS_REST_LEN" "$RET/cur_rfs_rest.bin" >/dev/null || fail "SPI(RFS)の読み出し"
	cmp -s "$RET/cur_rfs_rest.bin" "$RET/rfs_rest.bin" || fail "今の SPI の RFS が、公式 v2.60 の本体と一致しない(想定外の SPI。何も書かずに止まる)"
	rm -f "$RET/cur_a_rest.bin" "$RET/cur_rfs_rest.bin"
	log "SPI: バックアップ無し。今の SPI の KNL スロット A・RFS は公式 v2.60 の本体と一致(組み直して戻せる状態)"
fi
log "入力の検査 OK"

# ---------- 1. p3(XFS を作り直し、p3init の初期構造を置く) ----------
# nasne 自身の mkfs.xfs は実デバイスに対して壊れた結果で失敗する(ファイルの上では成功する)ので使わない。
# PC の mkfs.xfs で作った「空の XFS」の、書かれた部分だけのパッチ(p3patch)を dd で当てる。
if ! have_state p3; then
	log "p3: XFS のパッチを当てる(PC の mkfs.xfs で作ったもの)"
	while read t a b c d; do
		case $t in
		Z) dd if=/dev/zero of="$P3_DEV" bs=4096 seek="$a" count="$b" conv=notrunc 2>>"$LOGF" || fail "p3 のログ領域のゼロ埋め" ;;
		D) dd if="$RET/p3patch/blob" of="$P3_DEV" bs=4096 skip="$b" seek="$a" count="$c" conv=notrunc 2>>"$LOGF" || fail "p3 のパッチ書き込み($a)"
		   sync
		   got=$(dd if="$P3_DEV" bs=4096 skip="$a" count="$c" 2>/dev/null | sha256sum | cut -d' ' -f1)
		   [ "$got" = "$d" ] || fail "p3 のパッチの読み戻しが一致しない($a)" ;;
		esac
	done < "$RET/p3patch/manifest"
	sync
	mount -t xfs "$P3_DEV" "$P3" || fail "XFS をマウントできない"
	tar -xf "$RET/p3init.tar" -C "$P3" || { umount "$P3"; fail "p3init の展開"; }
	[ -f "$P3/00000000.hai" ] && [ -f "$P3/00000015/10000000.dat" ] || { umount "$P3"; fail "p3init の展開結果が不完全"; }
	want=$(grep " 00000000.hai\$" "$RET/SUMS" | cut -d' ' -f1)
	[ "$(sha_of "$P3/00000000.hai")" = "$want" ] || { umount "$P3"; fail ".hai が一致しない"; }
	sync; umount "$P3" || fail "p3 の umount"
	set_state p3
else
	log "p3: 済み(スキップ)"
fi

# ---------- 2. sys1(公式の v2.60 一式を、トップと両バンクへ) ----------
if ! have_state sys1; then
	log "sys1: 公式 v2.60 を置く"
	cp "$OFWB/00550066.dlm" "$D/00550066.dlm.tmp" && sync && mv "$D/00550066.dlm.tmp" "$D/00550066.dlm" || fail "トップの 00550066.dlm"
	cp "$OFWB/00110022.dlm" "$D/00110022.dlm.tmp" && sync && mv "$D/00110022.dlm.tmp" "$D/00110022.dlm" || fail "トップの 00110022.dlm"
	rm -f "$D/00CC00DD.dlm"
	rm -rf "$D/11002200"
	mkdir -m 700 "$D/11002200" || fail "11002200"
	for f in 00110022 00220033 00440055 00550066; do
		cp "$OFWB/$f.dlm" "$D/11002200/$f.dlm" || fail "11002200/$f.dlm"
	done
	sync
	for f in 00110022 00220033 00440055 00550066; do
		cmp "$OFWB/$f.dlm" "$D/11002200/$f.dlm" || fail "11002200/$f.dlm の照合"
	done
	cmp "$OFWB/00550066.dlm" "$D/00550066.dlm" && cmp "$OFWB/00110022.dlm" "$D/00110022.dlm" || fail "トップの照合"
	set_state sys1
else
	log "sys1: 済み(スキップ)"
fi

# ---------- 2b. NV(旧 HDD 無しの換装): 内蔵 HDD のレコードだけを今の HDD にした NV を書く ----------
if [ "$NV_FIX" = 1 ]; then
	if ! have_state nv; then
		if [ "$cur" = "$NV_NEW_SHA256" ]; then
			log "nv: 新しい NV が既に書かれている(スキップ)"
		else
			mkdir -p "$D/spi_backup"
			if [ ! -f "$NVBK" ]; then
				cp "$RET/nv_cur.bin" "$NVBK.tmp" && sync && mv "$NVBK.tmp" "$NVBK" || fail "元の NV のバックアップ($NVBK)"
				log "nv: 元の NV を $NVBK に残した"
			fi
			log "nv: NV(内蔵 HDD の登録を今の HDD に)を書き込む"
			"$MTDTOOL" flash "$MTD_NV_DEV" 0x0 "$RET/nv_new.bin" || fail "NV の書き込み"
			"$MTDTOOL" dump "$MTD_NV_DEV" 0x0 0x2f0000 "$RET/nv_after.bin" >/dev/null || fail "NV の読み戻し"
			cmp "$RET/nv_after.bin" "$RET/nv_new.bin" || fail "NV の読み戻しが書いたものと一致しない"
			rm -f "$RET/nv_after.bin"
		fi
		rm -f "$RET/nv_cur.bin"
		set_state nv
	else
		log "nv: 済み(スキップ)"
	fi
fi

# ---------- 3. SPI(RFS 先頭 → BKNL → KNL 先頭の順。A を最後に) ----------
if ! have_state spi; then
	if [ "$SPI_MODE" = official ]; then
		# 書く前の SPI 全体を控える(最後の突き合わせ用。電源断で途中から再開しても、3 箇所は同じ内容で上書きされるので問題ない)
		"$MTDTOOL" dump "$MTD_DEV" 0x0 0xd00000 "$RET/mtd_before.bin" >/dev/null || fail "SPI 全体の読み出し(書く前の控え)"
	fi
	log "spi: RFS 先頭(0x600000)"
	"$MTDTOOL" flash "$MTD_DEV" 0x600000 "$RET/rfs_head.bin" || fail "RFS 先頭の書き込み"
	"$MTDTOOL" verify "$MTD_DEV" 0x600000 "$RET/rfs_head.bin" || fail "RFS 先頭の検証"
	log "spi: BKNL スロット(0x380000)"
	"$MTDTOOL" flash "$MTD_DEV" 0x380000 "$RET/b_slot.bin" || fail "BKNL スロットの書き込み"
	"$MTDTOOL" verify "$MTD_DEV" 0x380000 "$RET/b_slot.bin" || fail "BKNL スロットの検証"
	log "spi: KNL スロット A の先頭(0x100000)"
	"$MTDTOOL" flash "$MTD_DEV" 0x100000 "$RET/a_head.bin" || fail "KNL 先頭の書き込み"
	"$MTDTOOL" verify "$MTD_DEV" 0x100000 "$RET/a_head.bin" || fail "KNL 先頭の検証"
	set_state spi
else
	log "spi: 済み(スキップ)"
fi

# ---------- 4. SPI 全体を突き合わせる(バックアップ、または「書く前の控え + 導いた 3 箇所」) ----------
rm -f "$RET/mtd_after.bin"
"$MTDTOOL" dump "$MTD_DEV" 0x0 0xd00000 "$RET/mtd_after.bin" >/dev/null || fail "SPI の読み出し"
if [ "$SPI_MODE" = official ]; then
	if [ -f "$RET/mtd_before.bin" ]; then
		cp "$RET/mtd_before.bin" "$RET/mtd_expect.bin" || fail "期待する SPI の作成"
		# 64KB 単位: A 先頭=16、B スロット=56(2.5MB)、RFS 先頭=96
		dd if="$RET/a_head.bin" of="$RET/mtd_expect.bin" bs=65536 seek=16 conv=notrunc 2>>"$LOGF" || fail "期待する SPI の作成(A)"
		dd if="$RET/b_slot.bin" of="$RET/mtd_expect.bin" bs=65536 seek=56 conv=notrunc 2>>"$LOGF" || fail "期待する SPI の作成(B)"
		dd if="$RET/rfs_head.bin" of="$RET/mtd_expect.bin" bs=65536 seek=96 conv=notrunc 2>>"$LOGF" || fail "期待する SPI の作成(RFS)"
		if cmp "$RET/mtd_after.bin" "$RET/mtd_expect.bin"; then
			log "SPI 全体が、書く前の控え + 導いた 3 箇所と一致(3 箇所以外は変わっていない)"
		else
			fail "SPI 全体が期待と一致しない(再起動しない)"
		fi
		rm -f "$RET/mtd_expect.bin"
	else
		# 書く前の控えが無い(想定外)。3 箇所と、A・RFS の本体だけを確かめる
		log "書く前の控えが無いので、3 箇所と A・RFS の本体だけを確かめる"
		"$MTDTOOL" verify "$MTD_DEV" 0x100000 "$RET/a_head.bin" && "$MTDTOOL" verify "$MTD_DEV" 0x110000 "$RET/a_rest.bin" \
			&& "$MTDTOOL" verify "$MTD_DEV" 0x380000 "$RET/b_slot.bin" && "$MTDTOOL" verify "$MTD_DEV" 0x600000 "$RET/rfs_head.bin" \
			&& "$MTDTOOL" verify "$MTD_DEV" 0x610000 "$RET/rfs_rest.bin" || fail "SPI の 3 箇所の確認(再起動しない)"
	fi
	rm -f "$RET/mtd_before.bin"
elif cmp "$RET/mtd_after.bin" "$BK"; then
	log "SPI 全体がバックアップと一致"
else
	fail "SPI 全体がバックアップと一致しない(再起動しない)"
fi
rm -f "$RET/mtd_after.bin"

# ---------- 5. 変換の痕跡を片付けて、公式を起動する ----------
log "片付け"
rm -rf "$D/boot" "$D/nasne-rescue"
rm -f "$D"/.nasne-* "$D/.ofw-return-state.done"
# 公式の init は、sys2 の日付印が 00550066.dlm と違えば sys2 を作り直す(公式の更新と同じ経路)
rm -f /.nasne-dlm-date
echo "done" > "$D/.ofw-return-done"
log "完了。再起動します"
sync
if [ -z "$TEST" ]; then
	rm -f "$STATE"
	rm -rf "$RET"
	sync
	umount "$D" 2>/dev/null
	reboot -f
	while true; do sleep 3600; done
fi
