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
		# --- 3. HDD 換装(録画の持ち越し): 本体の NV(SPI の jffs2)にある「登録 HDD の表」を、いま挿してある HDD に合わせる。
		#        公式は NV に覚えている HDD と実際の HDD が食い違うと、起動の約 40 秒後に固まる。録画の入った別 HDD へ換装するとき、
		#        PC の `nasne_hdd_rebuild.py swap` が sys1 に nvswap.request(中身は serial=<新 HDD のシリアル>)を置く。
		#        いま挿してある HDD のシリアルがそれと一致するときだけ、表の内蔵 HDD のレコード(ほかの登録はそのまま)を書き換え、
		#        nvswap.done に改名する(1 回だけ)。SPI を取り外す必要はない。書き換え前の 2 ファイルは sys1 の spi_backup/ に残す。
		#        外付け USB の HDD を新しいものへ換えて録画を持ち越すときは、リクエストに ext-vendor= / ext-model= / ext-serial= も入る
		#        (PC の `nasne_hdd_rebuild.py swap-ext`。serial= は、挿してある内蔵 HDD のシリアル=この本体の内蔵 HDD)。そのときは表の外付け(vfat)の
		#        レコードも書き換える。外付け HDD は USB で、このフックの時点では見えないことがあるので、挿してあるかは確かめない ---
		# nvswap_begin
		if [ -f $D/nvswap.request ]; then
			NVD=${NVD:-/var/opt/dtvtuner/nv/ffs}
			HD=${HD:-/dev/sda}
			want=$(sed -n 's/^serial=//p' $D/nvswap.request | head -n 1)
			ev=$(sed -n 's/^ext-vendor=//p' $D/nvswap.request | head -n 1)
			em=$(sed -n 's/^ext-model=//p' $D/nvswap.request | head -n 1)
			es=$(sed -n 's/^ext-serial=//p' $D/nvswap.request | head -n 1)
			serial=$(hdparm -I $HD 2>/dev/null | awk '/Serial Number/ { print $3 }')
			model=$(hdparm -I $HD 2>/dev/null | awk -F: '/Model Number/ { sub(/^[ \t]+/, "", $2); print substr($2, 1, 16) }')
			echo "nvswap: リクエストあり(期待シリアル='$want' 実際のシリアル='$serial' モデル='$model')"
			if [ -z "$want" ] || [ -z "$serial" ] || [ -z "$model" ]; then
				echo "nvswap: シリアル/モデルを取れない → 何もしない(リクエストは残す)"
			elif [ "$want" != "$serial" ]; then
				echo "nvswap: このリクエストは別の HDD 用 → 何もしない(リクエストは残す)"
			elif [ ! -f $NVD/10000100 ] || [ ! -f $NVD/20000100 ]; then
				echo "nvswap: NV の登録表が見つからない(NV が未マウント、または空) → 何もしない(リクエストは残す)"
				grep -e ffs -e jffs2 /proc/mounts
				ls -l $NVD
			else
				n=1
				while [ -e $D/spi_backup/nvswap_before_$n ]; do n=$((n+1)); done
				BK=$D/spi_backup/nvswap_before_$n
				mkdir -p $BK
				cp -p $NVD/10000100 $NVD/20000100 $BK/ && echo "nvswap: 書き換え前の登録表を保存: $BK" || echo "nvswap: 保存に失敗"
				echo "nvswap: 書き換え前の登録表:"
				for t in 10000100 20000100; do echo " $t"; $MF nvshow $NVD/$t; done
				ok=1
				extapplied=0
				extmatched=0
				if [ -n "$ev$em$es" ] && { [ -z "$ev" ] || [ -z "$em" ] || [ -z "$es" ]; }; then
					echo "nvswap: ext-vendor / ext-model / ext-serial が揃っていない → 何もしない(リクエストは残す)"
					ok=0
				fi
				if [ $ok -eq 1 ]; then
					for t in 10000100 20000100; do
						$MF nvreg $NVD/$t ATA "$model" "$serial"
						rc=$?
						echo "nvswap: nvreg $t rc=$rc"
						case $rc in 0|10) ;; *) ok=0 ;; esac
						if [ -n "$es" ]; then
							# 外付けのレコードは、2 ファイルの片方にしか無いことがある(実機で確認。登録・解除のたびに片方ずつ書くらしい)。
							# レコードが無いファイル(rc=3)はそのままにして、どれか 1 つに適用できれば成功とする
							$MF nvregext $NVD/$t "$ev" "$em" "$es"
							rc=$?
							echo "nvswap: nvregext $t rc=$rc"
							case $rc in
								0|10) extapplied=1 ;;
								3) echo "nvswap: $t には外付けのレコードが無い(そのまま)" ;;
								*) ok=0 ;;
							esac
						fi
					done
					if [ -n "$es" ] && [ $extapplied -eq 0 ]; then
						echo "nvswap: どちらの表にも外付けのレコードが無い(外付けが登録されていない?) → 失敗扱い"
						ok=0
					fi
				fi
				sync
				# 書き込みがすべて成功したときだけ、読み直して、新しい HDD と一致していることを確かめる(一致なら rc=10)。
				# (nvreg / nvregext は一致していなければ書き換えるので、書き込みを飛ばした・失敗したときに確認で書いてはいけない)
				if [ $ok -eq 1 ]; then
					for t in 10000100 20000100; do
						$MF nvreg $NVD/$t ATA "$model" "$serial" > /dev/null 2>&1
						[ $? -eq 10 ] || ok=0
						if [ -n "$es" ]; then
							$MF nvregext $NVD/$t "$ev" "$em" "$es" > /dev/null 2>&1
							case $? in
								10) extmatched=1 ;;
								3) ;;
								*) ok=0 ;;
							esac
						fi
					done
					[ -n "$es" ] && [ $extmatched -eq 0 ] && ok=0
				fi
				if [ $ok -eq 1 ]; then
					echo "nvswap: 完了(NV の登録 HDD を $model / $serial にした)"
					[ -n "$es" ] && echo "nvswap: 外付けの登録も '$ev' / '$em' / $es にした"
					for t in 10000100 20000100; do echo " $t"; $MF nvshow $NVD/$t; done
					mv $D/nvswap.request $D/nvswap.done
					echo "applied $(date 2>/dev/null) serial=$serial model=$model ext-serial=$es" >> $D/nvswap.done
				else
					echo "nvswap: 失敗(リクエストは残す。元の登録表は $BK にある)"
				fi
			fi
		fi
		# nvswap_end
		ls -l $D
	} >> $LOG 2>&1
	sync
	[ -n "$M" ] && umount /tmp/mngfix_s1
) || true
# ---- mngfix ここまで ----
