# ---- mngfix: 不完全な 00110022.dlm を完全版にし、p3 が未初期化なら初期化する(procmng が起動する前に実行。2026-12-21) ----
# 公式 rootfs の startdtvtuner の先頭(rc.xcode4・procmng より前)に差し込むスニペット。冪等。
# 失敗しても公式の起動は止めない(すべて || true)。ログは sys1 の mngfix.log。
(
	D=/disk0
	M=
	n=0
	while [ ! -b /dev/sda1 ] && [ $n -lt 20 ]; do n=$((n+1)); sleep 1; done
	if [ ! -f $D/00110022.dlm ]; then
		mkdir -p /tmp/mngfix_s1
		mount /dev/sda1 /tmp/mngfix_s1 2>/dev/null && { D=/tmp/mngfix_s1; M=1; }
	fi
	LOG=$D/mngfix.log
	MF=/opt/dtvtuner/bin/mngfix
	{
		echo "== mngfix $(date 2>/dev/null) (sys1=$D) =="
		# --- 1. 00110022.dlm: 本体と、init が作ったバンクディレクトリ内のコピー(同じ不完全版)をすべて完全版にする ---
		$MF check $D/00110022.dlm
		for f in $D/00110022.dlm $D/11002200/00110022.dlm $D/33004400/00110022.dlm; do
			[ -f $f ] || continue
			$MF fix $f "Mon Jun 17 18:31:10 2013" "Mon Jul  9 11:26:32 2012"
			echo "fix $f rc=$?"
		done
		# --- 2. p3: 先頭 64KB が全てゼロ(区画だけあって未初期化)のときだけ、公式と同じ方法で XFS を作る。
		#        すでに何かが書かれている区画(XFS・ext など)には一切触れない ---
		P3=/dev/sda3
		if [ -b $P3 ] && [ -f /opt/dtvtuner/etc/p3init.tar.gz ]; then
			if $MF isblank $P3 65536; then
				echo "p3: 未初期化 → XFS を作る(公式の HDD 初期化と同じ mkfs.xfs)"
				ssz=$(hdparm -I /dev/sda 2>/dev/null | egrep "Physical Sector size: +[1-9]+" | awk '{ print $4 }')
				if [ "$ssz" = "4096" ]; then
					mkfs.xfs -s size=4096 -f -L user $P3
				else
					mkfs.xfs -f -L user $P3
				fi
				echo "mkfs.xfs rc=$?"
			fi
			# XFS が作られていて中身が空(lost+found 以外が無い)なら、初期構造と HDD 登録情報(.hai)を置く
			mkdir -p /tmp/mngfix_p3
			if mount -t xfs $P3 /tmp/mngfix_p3 2>/dev/null; then
				if [ ! -e /tmp/mngfix_p3/00000000.hai ] && [ -z "$(ls -A /tmp/mngfix_p3 | grep -v '^lost+found$')" ]; then
					CHIP=$($MF chipid $D/00110022.dlm)
					model=$(hdparm -I /dev/sda 2>/dev/null | awk -F: '/Model Number/ { sub(/^[ \t]+/, "", $2); print substr($2, 1, 16) }')
					serial=$(hdparm -I /dev/sda 2>/dev/null | awk '/Serial Number/ { print $3 }')
					echo "p3: 初期構造を置く(個体ID=$CHIP モデル='$model' シリアル='$serial')"
					tar xzf /opt/dtvtuner/etc/p3init.tar.gz -C /tmp/mngfix_p3
					dd if=/dev/urandom of=/tmp/mngfix_p3/00000021/00000005 bs=8 count=1 2>/dev/null
					$MF hai /tmp/mngfix_p3 "$CHIP" ATA "$model" "$serial"
					echo "p3 初期化 rc=$?"
				else
					echo "p3: XFS だが空ではない/登録済み → 何もしない"
				fi
				sync
				umount /tmp/mngfix_p3
			else
				echo "p3: XFS をマウントできない(何もしない)"
			fi
		fi
		ls -l $D
	} >> $LOG 2>&1
	sync
	[ -n "$M" ] && umount /tmp/mngfix_s1
) || true
# ---- mngfix ここまで ----
