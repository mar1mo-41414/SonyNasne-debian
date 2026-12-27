# AGENTS.md — このリポジトリで作業する AI への指示書

このリポジトリは、Sony(SIE)製 **nasne**(CECH-ZNR2J を中心に、ZNR1J・CUHJ-15004 でも確認)を解析し、**Debian を動かす**ための公開リポジトリ。
作業を始める前に、この文書を最後まで読むこと。人間向けの概要は [README.md](README.md)、読む手順書の選び方は [docs/00](docs/00_where_to_start.md)、できる/できない/未解明は [docs/10](docs/10_status_and_limits.md)。

> この文書は「方針・手順・落とし穴・検証すべき内容」をまとめたもの。細かい事実(アドレス、プロトコル、実測値)は `docs/` にある。**この文書と `docs/` が食い違ったら `docs/` の新しい節を信じ、この文書を直す。**
> 秘密の値(パスワード、トークン、認証情報)は、コード・文書・コミット・ログのどこにも書かない。

---

## 1. 対象とゴール

| 項目 | 内容 |
|---|---|
| 機種 | nasne CECH-ZNR2J(2012 年発売の初期型)が主な検証機。ZNR1J・CUHJ-15004 の報告もある([docs/20](docs/20_compatibility_and_reports.md))。SoC は ViXS XCode4210(MIPS 74Kc、リトルエンディアン、32bit)、DDR3 512MB、SPI フラッシュ 16MB |
| ゴール | 公式ファームを通さずに、Debian を PID1 から動かす。地デジ/BS/CS の受信・B-CAS 復号・HTTP 配信(Mirakurun/EPGStation/tvheadend)まで。**公式ファームの nasne に `debian.dlm` を送るだけで変換できる配布版**を、Releases と apt で配る |
| 現在の到達点 | **Debian 12 配布版(開発版)**: Linux 6.12 LTS + Debian 12(systemd)。公式の更新経路で `debian.dlm` を送って変換し、SPI のチェーンローダーが HDD の `sys1` からカーネルを読んで起動する。MCU・LED・USB・ネットワーク・チューナー・B-CAS が動き、カーネルとソフトは `apt` で更新できる([docs/28](docs/28_debian12_distribution.md))。**従来版**: 自前ビルドの Linux 2.6.29 + Debian 7 (wheezy)(`nasne_setup.py` で導入) |
| 公式 FW | 解析対象としては扱うが、**配布しない**(`.dlm`、SPI ダンプ、`SampleData/` は公開しない) |
| 録画データ | 本体(`.dat`)は DTCP-IP で保護されており**対象外**(`.hai` は HDD 登録情報で、録画データそのものではない。[docs/15](docs/15_p3_structure_and_hai.md)) |

起動の連鎖(重要):

```
【配布版】boot ROM → U-Boot 1.1.3 (SPI 0x10000, XOR難読化) → 4段目 BFWF (0x50000)
        → KNL スロット A: チェーンローダー(A/B のフォールバックは CRC 失敗時だけ)
        → HDD の sys1(ext3)の /boot/vmlinux.bin(非圧縮の 6.12。読めなければ BKNL = 救援カーネル)
        → 内蔵 initramfs → HDD の p3 の root.img(ext4)を / にして systemd

【従来版・自分で SPI に書く 6.12】… → KNL スロット A (0x100000〜0x37ffff。gzip後 2,621,376B 以内) に、カーネル本体を直接置く
        → 内蔵 initramfs → HDD の p3 (XFS) の root.img へ switch_root → sysvinit
```

セキュアブートは**無い**(署名検証なし。「あるかも」と書いた過去の記述は誤りと確定済み。docs/02、docs/10 参照)。

---

## 2. 絶対に守ること(安全規則)

実機の SPI フラッシュを壊すと、**外付けの書き込み器(CH341A や Raspberry Pi Pico など)で書き直さないと復旧できない**ことがある(配布版には、背面の IP Reset ボタンの救援モードがある)。

1. **SPI への書き込みは、バックアップと復旧経路の確認が先**。KNL スロット A (`0x100000`) 以外の領域(U-Boot、4段目、FMAP、miniroot 等)は**触らない**。
2. **`mtdtool` の「拒否されるかのテスト」を許可範囲内(KNL=0x100000)でやらない**(過去に動作中カーネルの先頭 64KB を消した。範囲外が確実な `0x10000` で試す)。
3. **`mtdtool` を実機に置いてから**書く。nasne の `/tmp` は再起動で消える。`scp mtdtool` を忘れて `flash` が失敗しているのに出力の絞り込みで隠れ、古いカーネルで検証してしまった事故あり。書いた後は**読み戻して md5 を照合**する。
4. **ウォッチドッグ(MCU、約 333 秒)**: 公式経路を通らない起動では、MCU に `[0x20,0x01]` を I2C で書き続けないと約 333 秒ごとにリセットされる。`nasne-mcu-wd` サービスが担当。止めたら再起動ループになる。
5. **ワンセグ(PMT PID 0x1FC8〜0x1FCF)に `OPEN_SECUREDTS` を開かない**。ECM が無く(スクランブルなし)、開くとファームが止まる(電源の入れ直しが必要)。`nasne-recpt1` 1.4 は復号ストリームを使わず、PSI ストリームから直接出す。
5b. **PSI ストリームの読みに `recv_pt(1)` を毎周回呼ばない**。xcode4drv 1.2 以降、`timeout=1` の読み取りは即戻らず約 28ms 待つ(`Insert_Ioctl_Into_Timer_Queue()` の判定変更のため)。毎周回呼ぶと配信が約 17Mbps で頭打ちになる(Issue #36)。`nasne-recpt1` 1.5 は 250ms 間隔(`PSI_POLL_MS`)。
5c. **コマンドライン実行(recpt1 互換)は見張り役+作業役の 2 プロセスにして、ストリームを持つのは作業役**(`supervise()`、1.6)。mirakc などは SIGKILL でコマンドを止めるが、SIGKILL では何も後始末できず、ドライバは fd を閉じてもファーム側のストリームを閉じないので、残ると次の起動で全チャンネルが受信できなくなる(再起動でしか戻らない)。見張り役だけが殺されたときは、作業役が `PR_SET_PDEATHSIG` で自分で閉じる。両方が殺された場合に備え、開いているストリームを `/tmp/nasne-recpt1-streams-*` に記録し、次の起動が書き手の死を確認して閉じる。この機構を壊さない(`--no-supervise` は試験用)。
5d. **受信の試験の出力先を `/tmp` にしない**。`/tmp` は 64MB のメモリ上の領域で、3 秒の受信(約 4.5MB)を回ごとに別名で十数回書くと満杯になる。1.6 までは書き込みに失敗しても無言で取得 0 バイト・終了コード 0 になり、機体が詰まったように見えた(1.6.1 で「出力先に書き込めません」+終了コード 1)。取得 0 バイトで機体を疑う前に、`df /tmp` を見る。
5e. **復号ストリーム(`OPEN_SECUREDTS`)は、開く時点の PMT の音声 PID だけを通す**。受信中の PMT 監視(`pmt_watch_feed`)と、開き直し(`reopen_audio`、`open_secured` は GENERIC・ACTIVATE を触らない後半)を外さない・PSI ストリームの読みを減らさない(1.6.2、docs/11)。開き直しの間は映像・音声が約 1 秒途切れるのが仕様。PMT まわりを触ったら `scripts/test_recpt1_pmtwatch.sh` に加えて、**実際の境目**(`scripts/ts_audio_check.py eit` で音声が増える番組を探し、前後を受信して `audio` で見る)で確かめる。EIT の音声数と PMT は一致するとは限らない。
6. **tar を `/` に展開しない**(Debian 12 は usrmerge で `/lib → usr/lib`。展開で `/lib` が実ディレクトリに置き換わり ld.so が消えて全滅した)。ファイルは個別に scp/cp する。
7. **NV(不揮発領域)と HDD の食い違い**: 原本 NV に別 HDD を付けると公式 FW が固まる。Debian 機に `nvreset` dlm を使わない(docs/16)。HDD の扱いは docs/03、docs/04、docs/13 を確認し、取り違えない。**SMART が悪い HDD で実験を続けない**。
8. **`git reset --hard`、強制 push、履歴の書き換え、ブランチ削除**は、失われるものを説明して、確認を取ってから。
9. **ホスト側のシステム全体を変える操作**(`/etc`、systemd、ネットワーク、ファイアウォール、Docker daemon 設定など)は、必要性を説明して確認を取る。Python のパッケージはグローバルに入れない(`python3 -m venv .venv` と `python -m pip` を使う)。

物理操作が必要な作業(HDD の付け替え、USB の抜き差し、SPI ROM の付け替え、電源ケーブル)は、**人間に依頼する**。

---

## 3. リポジトリの構成

```
.
├── README.md / AGENTS.md                概要 / この文書
├── docs/                                手順書・技術文書(00 が振り分けリスト)
│   ├── 00_where_to_start.md             どの手順書を読むか
│   ├── 10_status_and_limits.md          できる/できない/未解明
│   ├── 20_compatibility_and_reports.md  対応状況のマトリクス(確認状況)
│   ├── 21_troubleshooting.md            トラブルシューティング
│   ├── 22_new_kernel_612.md             6.12 カーネルの記録と、自分でビルドして SPI に書く手順
│   ├── 23_kernel_feature_inventory.md   6.12 の機能一覧、省いたもの、追加できそうなもの
│   ├── 27_apt_repository.md             apt リポジトリの方針と、community の登録条件
│   ├── 28_debian12_distribution.md      Debian 12 配布版(debian.dlm)の仕組みと運用
│   └── release/                         配布版の手順書(USER_GUIDE)、ライセンス表記、GPL ソースの入手方法
├── packaging/                           apt 用パッケージ(nasne-system / nasne-xcode4drv / nasne-recpt1 / nasne-tools / nasne-kernel / nasne-mirakc)
├── newkernel/                           Linux 6.12 のビルド一式
│   ├── build.sh                         ビルド(overlay と patches を当てる)
│   ├── overlay/ patches/                SoC 固有のドライバ・defconfig・パッチ(GMAC, USB, MCU, LED 等)
│   ├── xc4drv/ xc4patches/              xcode4drv(チューナー/B-CAS/メディアエンジンのドライバ)の移植
│   ├── initramfs/                       内蔵 initramfs(init.c / init.sh)
│   └── rescue/                          救援カーネル(BKNL)のビルド
├── scripts/
│   ├── build_tools.sh                   nasne 用の小さな静的ツール(libc なし、MIPS32r2)をビルド
│   ├── tools/                           nasne_recpt1.c(受信サーバ)、mtdtool.c、i2cx.c、ts_analyze.py、各種実験
│   ├── watchdog/                        常駐サービス(nasne-mcu-wd、nasne-ledd、nasne-waked、nasne-recpt1-server、nasne-statusd …)
│   ├── newkernel/                       6.12 の rootfs 構築・サービス導入・早期コンソール受信(netlog.py)
│   ├── stage1/                          公式 HDD の `.dlm` 差し替えだけで Debian 直起動へ移行する仕組み(従来版)
│   ├── release/                         配布物(debian.dlm・vmlinux.bin・bknl.bin・root12.img.gz・.deb)のビルド(build_dist.sh)
│   ├── chainloader/ miniroot/ installer/ fromscratch/   チェーンローダー、自前 miniroot、インストーラー、KRST の組み立て
│   ├── push/                            公式アップデート経路で .dlm を送る(nasne_push.py)
│   ├── verify/                          検証用(リンク切れ検査 check_links.py・check_path_refs.py、TS 破損の長時間検査 soak_ts_monitor.py)
│   ├── nasne_setup.py                   一括ビルド/セットアップ
│   ├── nasne_mirakurun_conf.py          Mirakurun 設定の生成(`--dual` で 2 チューナー)
│   ├── fetch_gpl_sources.sh             SIE 公開 GPL ソースの取得(`gpl_src/` へ。sha256 検証つき)
│   └── nasne_db.py / dlm_crypto.py / build_dlm.py / build_knl.py / spi_*.py   暗号・SPI・DLM の解析/生成ツール
├── contrib/                             EPGStation / tvheadend / Samba / Home Assistant 連携
├── .githooks/ .linkcheck-ignore .pathref-ignore   コミット前のリンク切れ検査(§5.4)
└── local.env                            環境依存の設定(git 管理外。自分で作る。§4)
```

公式 FW・SPI ダンプなどは、リポジトリに入っていない・入れてはいけない。必要な場合は、自分の実機から取得する(手順は docs/04、docs/13、docs/16)。

---

## 4. 環境と実機の扱い

### ビルド環境

- クロスコンパイラ: `mipsel-linux-gnu-gcc`(Debian/Ubuntu: `apt install gcc-mipsel-linux-gnu`)。
- ユーザー空間ツールは libc なしでビルドする: `-nostdlib -static -fno-pic -mno-abicalls -mips32r2 -O2 -ffreestanding -fno-tree-loop-distribute-patterns -fno-stack-protector -e __start`(`memset` などの暗黙の呼び出しに注意)。`scripts/build_tools.sh` が全部やる。
- 巨大ファイル(カーネルツリー、`build_stage1/`)は Git に入れない。

### `local.env`

`newkernel/build.sh`、`scripts/newkernel/*.sh`、`newkernel/xc4drv/deploy.sh` が読む、環境依存の設定ファイル(git 管理外)。自分の環境に合わせて作る:

```sh
NASNE_IP=<nasne の IP アドレス>
NASNE_EXTRA_BOOTARGS=<カーネルに足す起動引数(任意)>
```

### nasne 実機への接続

```bash
source ./local.env
ssh -o PubkeyAcceptedAlgorithms=+ssh-rsa -o HostKeyAlgorithms=+ssh-rsa root@$NASNE_IP
```

- 従来版(Debian 7)の sshd は古い(OpenSSH 6.0)。**`ssh-rsa` の 2 オプションが毎回必須**。ed25519 鍵は使えない(RSA のみ)。`scp` も同様。
- 6.12 + Debian 12 側は、通常の ssh で入れる(ed25519 の鍵も可)。従来版と同じオプションでも通る。ホスト鍵は再起動や入れ替えで変わるので、実機だけは `-o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null` を付けてよい。
- nasne の `/tmp` は再起動で消える。root ファイルシステムは HDD の p3(XFS)の `root.img`。
- 実機が無応答になることがある。電源ケーブルを抜き差しするか、電源を遠隔で切り替えられる仕組み(スマートコンセントなど)で入れ直す。**off と on の間は 8 秒以上**あける。

### 早期コンソール

UART/JTAG は基板に**無い**(信号未結線、docs/01)。代わりに:
- **UDP ブロードキャスト(ポート 6666)の早期コンソール**を `scripts/newkernel/netlog.py` で受ける。
- 前面 LED(PWR=MCU、REC 赤=GPIO 0x100、LAN 橙=GPIO 0x200)の点灯パターンで起動段階を見る(`XCODE_LED_DEBUG`)。
- 状態ページ(ポート 8302)、ハートビートのログ(`/var/log/nasne-hb.log`)。

---

## 5. 典型的な作業の流れ

### 5.1 ユーザー空間ツール(`nasne-recpt1` など)の変更

```bash
sh scripts/build_tools.sh /tmp/out        # mtdtool, mcui2c, i2cx, nasne-recpt1 をビルド
```

実機へは、元のバイナリを退避してから、別名で転送して `mv` で原子的に置き換え、サービスを再起動する:

```bash
scp … root@$NASNE_IP:/usr/local/sbin/nasne-recpt1.new
ssh … 'cp -p /usr/local/sbin/nasne-recpt1 /usr/local/sbin/nasne-recpt1.bak-<理由> \
       && mv /usr/local/sbin/nasne-recpt1.new /usr/local/sbin/nasne-recpt1 \
       && /etc/init.d/nasne-recpt1-server restart'
```

- 試験は、別ポート(例 `--listen 8352`)で試作を動かして行うと、**本番のサービスを止めずに**確認できる。
- `pkill -f <名前>` は自分のシェルも殺しうる(exit 144)。**PID か `[b]racket` パターン**で止める。シェルスクリプトの `wait` は、引数なしだとバックグラウンドのサーバも待ってしまうので PID を指定する。

### 5.2 カーネル(6.12)の変更

```bash
newkernel/build.sh            # newkernel/out/new/vmlinux(.bin) と、KNL 用の gzip 後サイズが出る
scripts/release/build_dist.sh <出力先> --vmajor 3 --vsub N   # 配布物(debian.dlm・vmlinux.bin・bknl.bin・root12.img.gz・.deb)
```

- **上限**: gzip 後 2,621,376 バイト以内(KNL スロットの大きさ)は、**SPI に直接書く場合と、救援カーネル(BKNL)**に効く。配布版の本番カーネル(`vmlinux.bin`)は HDD から読むので効かない。機能を足すときは**サイズの増分を測る**(docs/23)。救援カーネルは、systemd 用の設定を足すと枠(2,621,440 バイト)から溢れるので、`-d` で削る。
- 配布版のカーネルの試験の順序: ①実機の `sys1` の `/boot/vmlinux.bin` を置き換える(元のファイルを `vmlinux.bin.dist` などに残す)→ ②再起動 → ③**地デジの連続受信を、開始コードの間隔で検査する**(§6.1。CC だけでは壊れを見逃す)→ ④元に戻して A/B。最終は `nasne-kernel` を `apt` で入れて、更新と巻き戻しを通す。
- SPI に直接書く場合の試験の順序(**安全な順**):
  1. 可能なら **kexec** で先に起動する(SPI に書かない。失敗しても電源を入れ直せば元に戻る。docs/22 参照)。
  2. 動いたら `mtdtool flash /dev/mtd0 0x100000 <knl.bin>` で KNL スロットへ。**書く前に現行を読み戻して保存**。書いた後、読み戻して md5 照合。
  3. 電源を入れ直して cold boot(kexec では旧カーネルが SoC を初期化済みなので、cold で動くかは別の確認)。
- ビルドは「パッチが適用済みか」を逆適用の dry-run で判定する。**既存パッチの内容を編集したら、ヘッダの行数も直す**(重複適用や `.rej` の原因になる)。
- 大きな変更の後は、**クリーンな環境(新しい VM や Docker など)**で一連のビルドを通す(毎回は不要)。

### 5.3 ドキュメントの書き分け

- `README.md`: 簡単な使い方と「現在確定している最新情報」だけ。
- **層を混ぜない**: 新しい情報は、層(【固定】【OFW】【CFW共通】【旧】【新】)を決めて、その層の文書か節に書く(§11.4、[docs/24](docs/24_layers.md))。
- 詳しい手順・技術的な背景・未解明の問題・既知の制限は `docs/` に書く(6.12 まわりは docs/22、確認状況は docs/20、できる/できない/未解明は docs/10)。README には長い経緯を書かない。
- このリポジトリは公開されている。文書・コード・コミットに、**環境固有の情報**(自分のホスト名、IP アドレス、シリアル番号、チップ ID、個人のアカウント名など)を書かない。一般化する(例: 「自宅サーバ」、`192.168.x.x`)。

### 5.4 コミット

- コミットメッセージは日本語、要点を 1 行目に。
- **リンクを貼る・直す・消す・移動したら、リンクを検査する**: `python3 scripts/verify/check_links.py`(git で追跡している `.md` の相対リンクとアンカーを調べる)。`git config core.hooksPath .githooks` で、コミット時に自動で走る。意図して許すものは `.linkcheck-ignore` に理由つきで書く。見出しの文言を変えると、アンカーが壊れる(§11.4)。
  同じ hook で `python3 scripts/verify/check_path_refs.py` も走る(ソースのコメント・docstring・バッククォートの中の `docs/…` `scripts/…` が実在するか。`docs/11` の略記は `docs/11_*` で解決、`.gitignore` 対象のビルド出力は許す、意図して許すものは `.pathref-ignore`)。ファイルを移動・改名・削除したら、これも通す。
- 公式 FW(`.dlm`)、SPI ダンプ、`SampleData/`、パスワード・トークンは**絶対にコミットしない**。コミット前に `git status` で確認する。
- 他人のリポジトリへの push、PR のマージ、外部への投稿は、確認を取ってから。

---

## 6. 検証の方針(何をどこまで確認するか)

**状態を 3 つに分けて書く**(README・docs・Issue の返信で徹底する):

| 状態 | 意味 |
|---|---|
| 検証済み | 実機で再現して確認した(何台で、どの構成で、を書く。確認状況は docs/20 に集約) |
| 検証不可 | 別の本体、別のファーム版、BS/CS の信号、別の HDD など、手元に無いものが要る。**報告者に頼る**と明記する |
| 後日検証 | HDD の付け替えなどの物理作業で足りる。まとめて人間に依頼する |

作業の優先順位: **物理操作が要らない静的解析** → **HDD 付け替えが不要な実機解析** → 物理操作が要るもの(まとめて依頼)。

**手元で再現できていないことを「直った」と書かない**。電波に依存しない部分(待機・ロック・プロセスの動作など)は手元で確認できるが、その場合も、**実運用と同じ経路**(クライアントの切断=SIGPIPE、SIGTERM、複数の同時接続)で試す。過去に、時間切れの正常終了だけを試して、切断時の不具合を見逃した。

### 6.1 変更ごとの検証チェックリスト

| 変更したもの | 最低限やること |
|---|---|
| `nasne_recpt1.c` | ①ビルドが通る ②別ポートで試作を起動して、単独の選局・配信が正常(`ts_analyze.py` で PAT/PMT、CC、TEI、スクランブル確認) ③異常終了・切断(SIGPIPE)・SIGTERM の各経路 ④複数セッション(ロックの取り合い)の動作 ⑤docs(`docs/11`、`docs/22`)に反映 |
| カーネル/ドライバ | kexec(または `sys1` の `vmlinux.bin` の置き換え)で起動 → ログ(netlog)で例外がない → 該当機能 → cold boot → 数十分〜数時間の安定。**地デジの連続受信は、`scripts/verify/soak_ts_monitor.py` で開始コードの間隔も見る**(映像・音声が壊れても CC は乱れないことがある。Issue #34)。**GMAC の MMC 割り込み**(カウンタが 2^31 に達すると割り込み嵐)のように、**長時間で出る問題**があるので、長時間の確認を省かない |
| USB / ストレージ | ホットプラグを複数回、読み書き中の抜き取り、`fsck`。過電流検出は未実装(基板の信号が不明) |
| 起床タイマ・電源 | `0x02 0x02` は書くと**即電源断**。`nasne-waked` 経由でのみ |
| SPI 書き込み | §2 の 1〜3。読み戻しの md5 を必ず記録 |
| Markdown のリンク・見出しを変えた、ファイルの移動・改名・削除をした | `python3 scripts/verify/check_links.py` と `python3 scripts/verify/check_path_refs.py`(§5.4)。通らないとコミットしない |
| 文書・成果物を公開する前 | 環境固有情報(ホスト名、IP、シリアル、チップ ID、認証情報)が無いか、公式 FW・SPI ダンプが混ざっていないか |

---

## 7. nasne-recpt1(受信サーバ)の設計メモ

最も更新が多いファイル。`scripts/tools/nasne_recpt1.c`(libc なし、1 ファイル、HTTP で `GET /tuner/<ch>?sid=0x…&sec=N`、`/status`、`/playlist.m3u8`)。

- 接続ごとに fork。ドライバの ioctl を直接叩く: `OPEN_PSI_STREAM`(入力選択 0=地デジ、1=衛星)、B-CAS の GENERIC ストリーム(0x2e open / 0x13 ACTIVATE / 0x2f close)、`OPEN_SECUREDTS`(0x30)、ストリームを閉じる(0x11)。`ACTIVATE` の `rv=2` は「カードがビジー」(即座に返る)。
- **`--dual-tuner`**: 地デジ(T、I2C 0x10)と衛星(S、0x11)を別のロック(`/tmp/nasne-recpt1-T.lock`、`-S.lock`)で扱う。B-CAS は 1 枚・1 エンジンなので共有ロック(`-bcas.lock`)。先着が最初の映像/音声を出す(=鍵を得る)まで最大 4 秒ロックを保持し、後着は ACTIVATE をバックオフ付きで再試行する。
- **担当プロセス方式(1.1 以降)**: 系統ごとに長寿命の担当プロセスを置き、新しい要求は接続の fd を `SCM_RIGHTS` で担当へ渡して、担当が `session()` を 1 件ずつ直列に処理する。**待機(linger)プロセスは廃止**した。**1.2 以降**は、親が起動時に GENERIC を 1 本だけ開いて ACTIVATE し、全担当が共有する(PR #20)。共有の GENERIC の作り直しは、もう一方の系統が受信していないときだけ行う(PR #21)。
- **GENERIC を閉じると、動いている他方が止まる**(カーネルログ `Boxster, [txc_write_input_done] … INPUT_DONE: Mips Failed`)。旧方式(待機 linger。1.0 以前)は、終了するセッションが他のセッションがなくなるまで GENERIC を閉じずに待ったが、短い間隔の切断が続くと待機プロセスが増殖した(Issue #12)。**担当プロセス方式では、GENERIC を担当(1.2 以降は親)が持ち続ける**ので、セッションの終了で閉じない。dual 時の開始失敗(`open_streams` の失敗)でも即時クローズしない(Issue #17)。
- `?si=1`: SI(EIT 等、暗号化されていない)だけを出す。B-CAS を使わないので、番組表の巡回に付けると、視聴中の ACTIVATE 競合を避けられる。
- Mirakurun の運用: `/app-config`、`/app-data` を永続化、`jobMaxRunning: 1`、番組表のジョブには `?si=1`。BS の既定のチャンネル名 101〜256 は使えない(`useSubCh=1`、`?sid=` が必要。`--sat`/`--fix-sat` あり)。
- 既知の未解決: ①他方の系統を視聴中に新しい系統を開くと、まれに復号の開始に失敗する(`ReceiveStream rv=6`、約 20 秒)。②多数のクライアントの頻繁な開閉でドライバが D 状態になる(検知のみ)。③長期稼働中の原因不明の無応答(観測中)。④衛星の受信中に地デジを短い間隔で切り替えると担当が D 状態になる(1.1 まで。1.2 で解消の報告。6.12 での確認はこれから)。⑤再起動のあと、まれに疎通が戻らない(電源の入れ直しで復帰。原因未解明)。
- BS/CS と 2 系統同時受信は、**実際に電波が来る環境でしか確認できない**。電波なしの環境では、待機・ロック・プロセスの動作までしか検証できない(§6)。

---

## 8. 積みタスクと方針

- **ブートローダの差し替えは「方式 A」**: KNL スロット A にチェーンローダーを入れ、HDD の `sys1` の `/boot/vmlinux.bin` を読んで起動する。**U-Boot と 4 段目は触らない**。**実装済み・配布済み**(配布版。[docs/28](docs/28_debian12_distribution.md))。4 段目の差し替え・U-Boot の差し替えは、理由がないのでやらない。
- **配布版の更新**: カーネルは `apt`(`nasne-kernel`)、ソフトは `apt`。チェーンローダーと救援カーネルは SPI を書くので、新しい `debian.dlm` で更新する。
- **Sony 由来のバイナリ(公式の `.dlm`・ビルド済みドライバ・SPI の内容)は配布しない**。配布版の `debian.dlm` は自作(チェーンローダー・自前 miniroot・インストーラー)で、GPL の公開ソースからビルドしたカーネル・`xcode4drv.ko` と Debian を含み、対応ソースの入手方法は `docs/release/GPL_SOURCE_OFFER.md` にある。そのうえで、面倒な手順はツール・スクリプトで吸収する(手作業の手順書にしない)。
- **Debian 13 は mipsel が無い**。Debian 12 が上限。
- そのほかの未解明・未検証は docs/10。

---

## 9. 落とし穴(過去に踏んだもの)

- **キャッシュ/DMA の試験**: バッファの種類(`mmap` の既定は `MAP_SHARED` の shmem)で結果が変わる。MIPS 74Kc は D-cache がエイリアスする(64KB 4-way)ので、`MAP_SHARED` と `O_DIRECT` の組み合わせで古い値が見える。まず private / malloc / shared を切り分けてから原因を探す。
- **実機のハングの原因を HDD に決めつけない**: ある固まりは HDD ではなく GMAC の MMC カウンタ割り込み嵐だった(MMC_RX_INTR_MASK 0x10c、TX 0x110、RX_IPC 0x200 をマスク)。
- **USB**: SDUH の間接レジスタ(EHCI は EOC 0x2004、OHCI は OOC 0x200c)。ctypes での usbfs 試験はオフセットを誤りやすいので C で書く。
- **ホスト全体の `sync`** は他の重い書き込みで何分も待たされる。`sync <file>` を使う。
- **PAT の差し替え**: `--sid` 指定時は単一サービスの PAT にして出力する。その PAT の program 0 の PID(network_PID)は、ファーム生成値の `0x1f` のままだと Mirakurun が NIT を辿れないため、実 NIT の `0x0010` に書き換えて CRC を再計算する(Issue #16)。SI のレーン(`is_si_pid`)は別扱い。
- **公式 FW に自作カーネルや観測シムを混ぜると不調になる**(クリーンな公式では、スキャン・録画ともできる)。
- **procmng の anti-tamper**: `LD_PRELOAD`/`IFS` を検出する。自前シムが原因の誤認が過去にあった。
- **ssh のホスト鍵**: 実機は再起動や入れ替えで鍵が変わる。なりすましと決めつけない(実機以外では警告を無視しない)。
- **推測を事実として書かない**。例: 「ACTIVATE の待ち時間を延ばせば直る」は誤りだった(`rv=2` は即時のビジー)。仮説は仮説と書き、実測で確定したものだけを README に書く。分からない設定項目名などを推測で書かない。

---

## 10. ログの収集と、Issue の出し方

不具合・検証の報告は、**再現できる最小の情報**を、**個体を特定できる情報を除いて**まとめる。AI が報告を代わりに作る場合も、受け取る場合も、同じ形に揃える。

### 10.1 ログの集め方(nasne 上で実行)

| 目的 | コマンド | 備考 |
|---|---|---|
| まず全体 | `nasne-report`(地デジの検出数も載せるなら `nasne-report --scan`) | 個体情報(MAC・IP・HDD のシリアル・個体 ID・局名・B-CAS 番号)を出さない作り。**まずこれを貼る** |
| カーネルのログ | `dmesg \| grep -E 'Boxster\|xcode\|Mips Failed\|Oops\|BUG\|hung\|blocked\|I/O error'` と、`dmesg \| tail -200` | `Boxster ... ReceiveStream ... return_value is 6` のように**大量に出る行は、件数(`grep -c`)と最初・最後の時刻だけ**でよい |
| 受信サーバ | `tail -n 300 /var/log/nasne-recpt1.log` | 行頭の `[数字]` は内部の時計(ミリ秒)で、時刻ではない。**事象の前後の `session start` 〜 `session end` を丸ごと**(途中で切らない)。`出力が止まった`・`B-CAS ACTIVATE失敗`・`generic stream`・`rv=` の行は特に重要 |
| 系統の状態 | `python3 -c "import urllib.request as u;print(u.urlopen('http://127.0.0.1:8301/status?detail').read().decode())"`(nasne には `curl`/`wget` が無い。PC からなら `curl http://<nasne>:8301/status?detail`) | 使用中の系統(`terrestrial=` `satellite=`)。状態ページ(8302)の JSON も有効 |
| 固まり・再起動 | `tail -n 60 /var/log/nasne-hb.log` | 1 分ごとの load・メモリ・eth0 のカウンタ・D 状態のプロセス数。**無応答の直前の傾向**が見える。再起動をまたぐので、再起動後でも読める |
| HDD | `smartctl -H -A /dev/sda` | **`-i` は出さない**(シリアルが入る) |
| 受信品質 | PC から `curl -o x.ts 'http://<nasne>:8301/tuner/<ch>?sid=0x<sid>&sec=60'`(nasne 上なら `nasne-recpt1 --sid 0x<sid> <ch> 60 /tmp/x.ts`)のあと、`python3 scripts/tools/ts_analyze.py x.ts` | PAT/PMT、PID ごとの **CC エラー・TEI・スクランブル**の要約を貼る。**TS ファイルそのものは貼らない**(録画番組なので) |
| 起動しない | 前面 LED の状態(色・点滅・どの段階で止まったか)、別の PC で `python3 scripts/newkernel/netlog.py`(UDP 6666 の早期コンソール) | UART は無い。LED の段階表示は docs で確認 |
| ビルド・導入 | 実行したコマンドと出力(`nasne_setup.py ...`)、ビルド PC の OS、`git rev-parse --short HEAD`、ツールの `md5sum /usr/local/sbin/nasne-recpt1` | どの版のツールで起きたかを特定するため(ツールに `--version` は無い) |

- 事象が起きた**時刻と、その時にしていた操作**(どのクライアント、どのチャンネル、同時に何本、何分目)をメモしておく。ログは後から切り取れるが、条件は後から思い出せない。
- 再現させるなら、**条件を 1 つずつ変えて**、「あり/なし」を並べて取る(例: 待機あり/なし、同時 1 本/2 本)。

### 10.2 貼る前の確認(個体情報の除去)

ログには MAC アドレス・IP アドレス・ホスト名が混ざることがある。貼る前に確認して、あれば伏せる:

```bash
grep -nE '([0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}|[0-9]{1,3}(\.[0-9]{1,3}){3}|[Ss]erial|S/N' report.txt
```

除くもの: MAC、IP アドレス(`192.168.x.x` のように一般化してよい)、HDD のシリアル、本体の個体 ID、B-CAS の番号、局名、パスワード・トークン。**`nasne-report` の出力を編集して、個体情報を足さない。**

### 10.3 Issue の出し方

- このリポジトリの **Issue テンプレート「検証レポート」**(`.github/ISSUE_TEMPLATE/verification_report.yml`)を使う。必須項目: 本体のモデル、HDD(メーカー・型番・容量。**シリアルは書かない**)、何を試したか、結果(動いた/一部/動かなかった)。任意: 公式ファームの版、ビルド PC の環境、詳しい状況、`nasne-report` の出力。
- **1 つの Issue に 1 つの事象**。同じ事象の再試験・追加情報は、新しい Issue にせず、**同じ Issue にコメント**する。別の事象は別の Issue にする。
- タイトルは「[検証] 何をしたら何が起きたか」を 1 行で(例: `[検証] 地デジ視聴中に BS を開くと、地デジが止まる`)。

### 10.4 情報のまとめ方(Issue 本文の型)

```markdown
### 結論(1〜2 行)
何をしたら何が起きた。(例: CS 録画中に地デジの視聴を切ると、CS の出力が約 20 秒後に止まる)

### 環境
- 本体・ファーム・HDD(型番・容量)
- カーネル(2.6.29 / 6.12)、ツールの版(コミットか md5)
- 使っているソフト(Mirakurun / EPGStation / tvheadend / VLC など)の版

### 再現手順と条件
1. … 2. … (チャンネル、同時の本数、経過時間、クライアントの切断のしかた)

### 期待した動作 / 実際の動作

### 頻度
N 回中 M 回(条件を変えると変わるか)

### ログ(該当部分だけ)
<details><summary>nasne-recpt1.log(事象の前後)</summary>

```
…
```
</details>
(長いものは、テキストファイルとして添付する)

### 試したこと・切り分け
あり/なしの比較、直ったもの、直らなかったもの。

### nasne-report
(個体情報が入っていないことを確認してから貼る)
```

- **事実と推測を分ける**。「ログにこう出た」は事実、「たぶんこれが原因」は推測と書く。
- 数値は単位と条件をつける(「drop=0、60 秒 × 115MB」のように)。
- 動いた報告も歓迎。**「動いた」場合も、モデル・ファーム・HDD・試した範囲を書く**(対応状況の表に載せるため)。

### 10.5 Issue を受ける側(メンテナ・AI)

- 情報が足りないときは、**取ってほしいログを、コマンドつきで具体的に**頼む(§10.1 の表のコマンドをそのまま示す)。何が分かれば原因を絞れるのか(例: 待機あり/なしの比較)も書く。
- 受け取ったら、**事実・推測・未確認を分けて要約**し、手元で再現できたか(できていないか)を正直に返す。再現できないことを「直った」と書かない。
- 報告された環境(モデル・ファーム・HDD)は、対応状況の表(docs/20)に反映する。

## 11. 自分の環境でこうしたいとき(情報の探し方)

このリポジトリの情報は、**5 つの層**(【固定】ハード・プロトコル/【OFW】公式ファーム/【CFW共通】自作ファームの共通部分/【旧】Linux 2.6.29 + Debian 7(従来版)/【新】Linux 6.12 + Debian 12(配布版))に分かれている(定義と全文書の対応表は [docs/24](docs/24_layers.md))。「自分の環境で、こうしたい。どうすればいい?」と聞かれたら、次の順で調べて答える。

### 11.1 手順

1. **環境を聞き取る**(足りなければ質問する): 本体のモデル(CECH-ZNR2J / ZNR1J / CUHJ-15004 など)、公式ファームの版、HDD・SSD(容量・メーカー)、**いまの状態**(公式のまま / すでに Debian が動いている / どのカーネルか)、やりたいこと、**書き戻しの手段**(CH341A や Raspberry Pi Pico など。SPI を直接書く手順では必須。配布版は救援モードがある)。
2. **層を決める**(下の表)。新しく始める人には、【新】の配布版(開発版。公式の更新経路で `debian.dlm` を送る)を案内する。すでに【旧】(従来版)で動いている人には、変える理由がなければそのままでよいと伝える。
3. **逆引き**([docs/24 の 3](docs/24_layers.md))で文書を選び、**冒頭の層の印**と、**節の見出しの下の層の印**を見て、自分の層に当てはまる節だけ読む。振り分けの詳細は [docs/00](docs/00_where_to_start.md)。
4. **確認状況**を [docs/20](docs/20_compatibility_and_reports.md) で探す(行の先頭に層の印がある)。載っていなければ「未確認」。別の本体が要るもの(作者側では検証不可)は [docs/10 の F](docs/10_status_and_limits.md)。
5. 答えるときは、**どの層の情報かを明示**し、**確認済み / 他の人の報告 / 未確認**を分けて書く。**旧と新の手順を混ぜない**(下の「同じ操作でも層で違うもの」)。SPI を書き換える操作は、**バックアップ(全域)と書き戻しの手段を先に確認**してから案内する(§2 の安全規則)。

### 11.2 環境・目的から層を決める

| 環境・目的 | 使う層(下ほど上に載る) |
|---|---|
| 公式ファームのまま使う・HDD を直す・SPI を保存する | 【固定】+【OFW】 |
| Debian 12 を動かしたい(配布版。おすすめ) | 【固定】+【OFW】(導入に公式の更新の仕組みを使う)+【新】+【CFW共通】 |
| Debian 7 を PC でビルドして動かしたい(従来版) | 【固定】+【OFW】(同上)+【旧】+【CFW共通】 |
| 6.12 カーネルを自分でビルドして SPI に書きたい(開発者向け) | 【固定】+【新】+【CFW共通】 |
| テレビを見る・録る、状態を監視する、電源・起床を制御する | 【固定】+【CFW共通】(旧・新どちらのカーネルでも同じ。ビルドの手順だけ層で違う) |
| 解析・仕組みを知りたい、別のモデルに対応させたい | 【固定】(+必要に応じて【OFW】) |

### 11.3 同じ操作でも、層で手順が違うもの

| 操作 | 【旧】(2.6.29 + Debian 7) | 【新】(6.12 + Debian 12) |
|---|---|---|
| 導入 | 公式 HDD の `00550066.dlm` を差し替える。nasne 自身が p3 に Debian を作り、SPI の KNL を書く([docs/13](docs/13_full_setup_from_official_hdd.md)) | **配布版**: `debian.dlm` を公式のアップデート経路で送る。nasne 自身が SPI のチェーンローダーと救援カーネルを書き、p3 に Debian 12 を書き込む([USER_GUIDE](docs/release/USER_GUIDE.md)、[docs/28](docs/28_debian12_distribution.md))。**開発者向け**: SPI の KNL スロットへ `mtdtool` か SPI ライタで直接書く([docs/22](docs/22_new_kernel_612.md)) |
| カーネルのビルド | SIE の GPL ソース + Docker(GCC 4.3.2)(`scripts/kernel_build/`) | 6.12 のソース + ホストの `mipsel-linux-gnu-gcc`(`newkernel/build.sh`) |
| 起動失敗時の戻り方 | 起動カウンタで Sony の miniroot へ自動フォールバック(`nasne_init`) | 配布版: カーネルが読めなければ救援カーネル(BKNL)へ。IP Reset ボタンで救援モード。`apt` のカーネルは `vmlinux.bin.prev` と `nasne-kernel-rollback`。SPI に直接書いた場合: A/B は KNL の CRC 不一致のときだけで、**起動するが固まるカーネルには効かず、SPI ライタでの書き戻しが要る** |
| SPI を元に戻す | `--mode restore`(公式の起動経路で動く `.dlm`。[docs/16](docs/16_spi_backup_dlm.md)) | 配布版を公式へ戻すには、変換の前に取った SPI のバックアップが要る([USER_GUIDE](docs/release/USER_GUIDE.md))。`mtdtool flash` か SPI ライタ([docs/22](docs/22_new_kernel_612.md)) |
| 実機の `ssh` | OpenSSH 6.0。`-o PubkeyAcceptedAlgorithms=+ssh-rsa -o HostKeyAlgorithms=+ssh-rsa` が要る | 通常の ssh(Debian 12 の sshd) |
| 位置づけ | 従来版(すでに動いている人向け。Debian 7 は EOL) | **配布版は開発版(プレリリース)**。`apt` で更新できる |

### 11.4 新しい情報を書くとき(層を混ぜない)

- 新しい調査結果・手順は、**まず層を決めて**、その層の文書(または節)に書く。2 つ以上の層にまたがるときは、層ごとに節を分けるか、**見出しの下に層の印**(`> 層: 【旧】` の形式)を付ける。見出しの文言は変えない(リンクのアンカーが壊れるため)。
- 文書を作る・大きく変えるときは、**冒頭に `> **層**: …`**(1 行)を置き、[docs/24](docs/24_layers.md) の対応表も更新する。
- 表(できること・確認状況など)は、**行の先頭に層の印**を付ける。
- 旧カーネルと新カーネルは**互いに独立**。一方の記述を、確認せずに他方へ流用しない。

## 12. 作業開始時のチェックリスト

1. この文書、[docs/00](docs/00_where_to_start.md)、[docs/10](docs/10_status_and_limits.md)、[docs/20](docs/20_compatibility_and_reports.md)、[docs/28](docs/28_debian12_distribution.md)(配布版)、[docs/22](docs/22_new_kernel_612.md)(カーネル)を読む。`start-note.md` があれば先に読む(読み取り専用。編集しない。`.gitignore` に入れる)。
2. `git status` と `git log --oneline -10` で現況を確認する。
3. 実機を触る前に、`local.env` の `NASNE_IP` へ ssh が通るか、いまの構成(従来版か 6.12 か)を確認する(`uname -r`、`cat /etc/debian_version`)。
4. 変更したら: 試験 → docs(該当する手順書、確認状況は docs/20)→ リンク検査(`scripts/verify/check_links.py`・`scripts/verify/check_path_refs.py`)→ コミット。
5. 分からないこと、この文書と食い違う状況は、勝手に直さず、人間に確認する。


## 13. 記録と設計の方針(2026-11-10、オーナー決定)

### 13.1 詳細はきっちり全部書く

- このプロジェクト全体の設計方針として、**設計・調査・解析の詳細はきっちり全部書く**。今後誰が(人間・AI エージェントを問わず)何を実装しようとしても、**その記録だけで作業できる水準**にする。
- 要約で済ませず、根拠・数値・手順・未確定事項まで残す。実装した内容だけでなく、**実装の理由**(なぜそうしたか、なぜしなかったか)も書く。
- 観測事実と解釈・推測は分けて書く(§9 の「推測を事実として書かない」を記録全般に広げたもの)。未確定のものは未確定と明記し、推測で埋めない。

### 13.2 記録先の使い分け

- **作業記録**: 調査・解析の結果、検証ログ、方針決定の経緯と理由、未確定事項は、開発側の作業記録として逐一保存する。確定前の仮説や途中の失敗も残す。**この公開リポジトリには、作業記録そのものは含まれない**(確定した成果は、下記のとおり `docs/` に反映される)。
- **公開用 docs**: このリポジトリの `docs/` の番号付き文書には、確定した成果を書く。従来どおり、5 つの層(§11)への分離と、公開時の情報整理(環境固有の情報の一般化、秘密の値の除外。§5.3)を行う。作業記録をそのまま機械的にコピーしない。

### 13.3 リポジトリ運用の順序(開発側 → 公開側)

- **開発・検証・詳細な記録は、開発側のリポジトリ(非公開)が正本**で、そちらで先行する。この GitHub リポジトリは、それに合わせる同期先である。
- 取り込み・commit・push の順序は必ず **開発側 → GitHub**。GitHub 側だけを先に進めない。Issue への返信などの文章も、先に開発側へ記録してから投稿する。

### 13.4 既存ルールとの関係

- 本節は、§2(安全規則)、§5.3(ドキュメントの書き分け)、§11(情報の 5 つの層)を置き換えるものではない。記録の粒度(13.1)、記録先(13.2)、運用の順序(13.3)について補うもの。
- Sony 由来バイナリは配布しない(§1、§8)。秘密の値(パスワード、トークン、認証情報)は、コード・文書・コミット・ログのどこにも書かない(冒頭の注意)。
