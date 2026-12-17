# SonyNasne-debian

SIE(旧SCE)製ネットワークレコーダー **nasne CECH-ZNR2J**(初期型・2012年発売)の
ファームウェア構造を解析し、**Debian GNU/Linux 7 "wheezy"(mipsel)を直接起動する**ためのツールと解析結果です。

- SoC: ViXS XCode 4210("Viper"、MIPS 74Kc)/ 復調IC: 東芝 TC90532系 / SPIフラッシュ: S25FL128P(16MB)
- Debian が 7 "wheezy" なのは、カーネルが 2.6.29 のため(上限は 12 "bookworm"。13 は mipsel が無い。カーネルを新しくすれば 12 まで上げる余地あり)。[docs/14](docs/14_newer_debian_kernel_and_distribution.md)
- 純正のユーザランド(Sony製のプロセス群)を**一切通さず**、Debianの `sysvinit` を PID 1 として起動できます。
- 公式ファーム(v1.00 / v2.60)も、SIEが公開しているGPLソースから自分でビルドしたカーネルで動きます。

> ⚠️ **自己責任のプロジェクトです。** 基板上のSPIフラッシュの書き換えを伴う作業があり、失敗すると起動しなくなります
> (その場合はCH341A等のSPIライタで書き戻します)。対象は自分で所有する実機のみ。
> このリポジトリには Sony の**ファームウェアやSPIフラッシュの内容は含まれません**。公式ファームはSonyの公開サーバから各自で入手してください。

## 公式ファームのまま、Debian 12 へ変換する(`debian.dlm`・開発版)

公式ファーム(v2.60)で動いている nasne に、**公式のアップデートの経路で `debian.dlm` を送る**だけで、Linux 6.12 + Debian 12 に変換します(SPI フラッシュの書き換えと、HDD の再構成を、nasne 自身が行います)。配布物は [Releases](../../releases) にあります。手順は **[docs/release/USER_GUIDE.md](docs/release/USER_GUIDE.md)** です。

> ### ⚠️ 変換すると、HDD の公式データ(録画・設定)は**消えます。元には戻せません。**
> p3(録画用の区画)は Debian のルートファイルシステムに作り直されます。**録画は、変換の前に公式の方法で救出してください。**
> 付属の push ツールは、消去を承認する `--erase-recordings` を付けないと動きません。
> 公式へ戻す場合は、**変換の前に取った SPI のバックアップ**が要ります([docs/16](docs/16_spi_backup_dlm.md))。
> 開発版です。**自己責任**でお使いください。うまくいかないときは、本体背面の **IP Reset ボタンを押したまま電源を入れる**と救援モード(ssh)で起動します。

配布物のビルド手順は `scripts/release/build_dist.sh`、対応ソースの入手方法は [docs/release/GPL_SOURCE_OFFER.md](docs/release/GPL_SOURCE_OFFER.md)、同梱物のライセンスは [docs/release/THIRD_PARTY_NOTICES.md](docs/release/THIRD_PARTY_NOTICES.md) です。

## どの手順書を読めばいい?

**[docs/00_where_to_start.md](docs/00_where_to_start.md)**: 「何をしたいか」「どのバージョン(カーネル・Debian・本体のモデル)か」「何を入れたいか」「どこまで触るか」から、読む手順書を選べる振り分けリストです。

## まず試すなら(おすすめコース)

「公式ファームで動いている nasne を Debian 化して、テレビの受信まで使いたい」という、いちばん多いコースの全体像です。

1. **SPI のバックアップを取る**(保険。以後のどの作業でも先にこれ): [docs/16](docs/16_spi_backup_dlm.md)
2. **PC で `.dlm` を作る**(カーネル・Debian ツリー・`.dlm` を `nasne_setup.py` の 1 コマンドで): [docs/13](docs/13_full_setup_from_official_hdd.md)
3. **HDD に入れて、nasne に挿して電源を入れる**(約 5 分で Debian が起動): [docs/13](docs/13_full_setup_from_official_hdd.md)
4. **ssh で入って確認する**(ログインできれば導入は完了): [docs/13](docs/13_full_setup_from_official_hdd.md)
5. **テレビを見る・録る設定をする**: [docs/11](docs/11_tv_streaming.md)(受信・配信)、[contrib/epgstation](contrib/epgstation/README.md)(Mirakurun + EPGStation で予約録画)

途中で止まったら [docs/21](docs/21_troubleshooting.md)、自分の機体・HDD で確認できているかは [docs/20](docs/20_compatibility_and_reports.md) です。他の目的(新しいカーネルを試す、HDD の復旧だけ、元に戻す等)は上の振り分けリスト([docs/00](docs/00_where_to_start.md))から選んでください。

## HDDが壊れて、復旧したいだけの方へ

**[docs/04_hdd_recovery_guide.md](docs/04_hdd_recovery_guide.md)** を読んでください。HDDの区画作成とファイルのコピーだけで、
交換用HDDにnasneを復旧できる手順です(SPIの吸い出しは不要。**v1.00のファームも不要**で、公式v2.60だけで復旧できます)。

## できること / できないこと

各行の先頭の印は、**どの層の話か**を表します: **【固定】**=ハード・プロトコル(カーネルや公式/自作を問わない)、**【OFW】**=公式ファーム、**【CFW共通】**=自作ファームの共通部分、**【旧】**=Linux 2.6.29 + Debian 7、**【新】**=Linux 6.12 + Debian 12。自分の環境に当てはまる行だけ読めば足ります([docs/24](docs/24_layers.md))。

| | 内容 |
|---|---|
| ✅ できる | 【旧】 Sony経路を通らない **Debian直起動**(ssh、cron、apt など通常のDebianとして常時稼働) |
| ✅ できる | 【固定】 自前ビルドのカーネルへの差し替え(ブートローダは無改変。SPIのKNL領域だけ書き換え)。**KNLが壊れて(CRC不一致)も、出荷時カーネルのB側で起動する**ことを実機で確認([docs/02](docs/02_boot_chain.md)) |
| ✅ できる | 【OFW】 **公式ファームを丸ごと動かす**(自前カーネル上で v1.00 / v2.60 が起動し、WebUIまで表示) |
| ✅ できる | 【OFW】 HDDと本体の「紐付け」(`00110022.dlm`)と、p3の初期構造(HDD登録情報 `.hai` など)をツールで生成。**v1.00なしでHDD全損機を復旧**([docs/15](docs/15_p3_structure_and_hai.md)) |
| ✅ できる | 【旧】 **公式のHDDの `00550066.dlm` を1ファイル差し替えるだけで、nasne自身がp3にDebianを作り、SPIのカーネルを書き換えて、Debian直起動になる**(実機1台で確認。[docs/13](docs/13_full_setup_from_official_hdd.md)) |
| ✅ できる | 【OFW】 **SPIフラッシュを「読むだけ」でバックアップ**(書き込まず、公式HDDの `00550066.dlm` を差し替えるだけで、nasne自身が読んでHDDに置く。[docs/16](docs/16_spi_backup_dlm.md)) |
| ✅ できる | 【OFW】 **本体のNV(SPIの設定領域)を空にして、HDD入れ替え後の「公式が固まる」を復旧**(`--mode nvreset`、`nasne-nvreset`。[docs/16](docs/16_spi_backup_dlm.md)) |
| ✅ できる | 【OFW】 **SPIのカーネル領域をバックアップへ戻す**(`--mode restore`。公式カーネルへ戻す、試したカーネルを元に戻す。[docs/16](docs/16_spi_backup_dlm.md)) |
| ✅ できる | 【固定】 約5.5分ごとの自動リセット(基板上MCUのウォッチドッグ)の停止 |
| ✅ できる | 【固定】 復調IC・RFチューナーICのI2C通信、地デジの選局(ロック・C/N取得) |
| ✅ できる | 【CFW共通】 **地デジの受信**: B-CASで復号した**元画質(MPEG-2 HD)のTS**を `recpt1` 互換コマンド / HTTP で取り出す(番組表用のSIも含む)。[docs/11](docs/11_tv_streaming.md) |
| ✅ できる | 【CFW共通】 **VLCでプレイリスト再生**(`http://<nasne>:8301/playlist.m3u8`。局名つき)。ワンセグは扱わない |
| ✅ できる | 【CFW共通】 **Mirakurunのチューナーとして使える**(チャンネルスキャン、番組表、ストリーム)。mpv/ffmpegでも再生確認済み |
| ✅ できる | 【CFW共通】 **状態ページ**(既定で動く。HDDの温度・SMART、メモリ・ディスク、MCU、チューナー。`http://<nasne>:8302/`、JSON、Prometheus。[docs/18](docs/18_status_page.md))。Home Assistant 連携はオプション([contrib/homeassistant](contrib/homeassistant/README.md)) |
| ✅ できる | 【CFW共通】 **EPGStationで予約録画**(Mirakurun経由。番組表・予約・録画を確認。約4日の連続運用で12本録画。[contrib/epgstation](contrib/epgstation/README.md)) |
| ✅ できる | 【CFW共通】 **予約に合わせて自動で起床し、録画が終わったら自動で電源オフ**(`nasne-waked`。EPGStationの予約の5分前に起きる。電源オフは任意。[contrib/epgstation](contrib/epgstation/README.md)) |
| ✅ できる | 【CFW共通】 **tvheadendで予約録画**(IPTVネットワークにM3Uを登録。20サービス検出・録画を確認。Jellyfinはチャンネル取り込みまで、Kodiは未確認。[contrib/tvheadend](contrib/tvheadend/README.md)) |
| ✅ できる | 【CFW共通】 **Sambaのファイルサーバー**(オプション。`/data` をSMBで共有。SMB2でログイン・読み書きを確認。[contrib/samba](contrib/samba/README.md)) |
| △ 試験中(非推奨) | 【新】 **新しいカーネル(Linux 6.12 LTS)+ Debian 12**(SPI からの単独起動、SATA・Ethernet・MTD・MCU、**地デジの受信と B-CAS 復号(xcode4drv を 6.12 に移植)**、LED・電源ボタン・電源断と起床タイマ・状態ページ、**USB ホスト(USB メモリの ext4/vfat・ホットプラグ・USB マウス)**、スワップ、SysRq まで動く。**一応使えますが、非推奨です**(普段使いは旧カーネル版へ)。**SPI を書き換えるので、失敗したときに自分で復旧できる方(CH341A などの外付けの書き込み器と、書き戻しの知識がある方)向け**です。自己責任で試して、**結果を [Issue](../../issues/new/choose) で教えてください**(動いた場合も歓迎)。BS/CS は 6.12 では未確認。[docs/22](docs/22_new_kernel_612.md)、カーネルの機能一覧は [docs/23](docs/23_kernel_feature_inventory.md)) |
| 🟡 他の人の報告 | 【CFW共通】 **BS/CS110 の受信**(`nasne-recpt1` が `BS1`〜`BS23`・`CS2`〜`CS24` を指定できる。他の人の実機で受信できた報告をもとに取り込んだもので、作者の環境では未検証。`/scan?all` で BS/CS も一覧化でき、`nasne_mirakurun_conf.py --sat --scan` で Mirakurun の設定を作れる(PR #5)。Mirakurun で使うときのチャンネル名の決まりは [docs/11](docs/11_tv_streaming.md)・[contrib/epgstation](contrib/epgstation/README.md)) |
| ⚠️ できる(条件つき) | 【CFW共通】 **地デジと BS/CS の同時視聴・同時録画**(`--dual-tuner` で地デジ1番組+BS/CS 1番組。報告者の実電波環境で成立を確認。同じ系統の2番組は同時にできない。既知の問題: ザッピングの連続切断で待機プロセスが増殖する問題(系統ごとの担当プロセス方式へ移行中)と、後着セッションの映像・音声の開始が遅れる問題。[docs/11](docs/11_tv_streaming.md)、[Issue #12](https://github.com/mar1mo-41414/SonyNasne-debian/issues/12)) |
| ✅ できる | 【CFW共通】 **前面LED**(PWR=緑、異常を報告している間だけ赤。REC=チューナー使用中、LAN=ネットワーク確立で点灯のまま。[docs/06](docs/06_mcu_watchdog.md)) |
| ✅ できる | 【CFW共通】 **電源オフ・起床タイマ・電源ボタン長押しでの停止**(`poweroff` がMCUへ電源断コマンドを送る。長押しで電源オフ。LANからの電源ONは不可で、起床タイマで代替。[docs/06](docs/06_mcu_watchdog.md)) |
| ❌ できない | 【固定】 UART/JTAGによるデバッグ(基板に未実装) |
| 🚫 やらない | 【OFW】 DTCP-IPで保護された既存の録画の取り出し・復号(上の「やらないこと」) |
| ❌ やっていない | 【固定】【旧】 ブートローダ(U-Boot / 4段目)の差し替え、Sony miniroot(SPIのRFS)を使わない完全Debian化 |

> ### 🚫 やらないこと
> **DTCP-IPで保護された既存の録画データの取り出し・復号は、やりません。** このプロジェクトの対象外で、今後も扱いません(解析も、そのためのツールの提供もしません)。
> 純正で録画したものは、純正の仕組みで見てください。このリポジトリが扱うのは、nasne を Debian のサーバーとして使うための解析とツールだけです。

## 試した結果を教えてください

作者の nasne は **CECH-ZNR2J の1台だけ**です。別のモデル・HDD・環境での結果(動いた場合も)を、Issue の「検証レポート」で教えてもらえると助かります。
何が確認できているかは [docs/20](docs/20_compatibility_and_reports.md)。個体情報を出さずに報告できる `nasne-report` もあります。

## セキュリティ(ネットワークに出るもの)

nasne(Debian直起動)がLANに出すものと、その認証です。**どれもLAN内で使う前提で、インターネットには出さないでください**(ルーターのポート開放をしない)。

| ポート | 何か | 認証 |
|---|---|---|
| 22 | ssh(OpenSSH 6.0。root。鍵認証のみ。rootのパスワードは未設定) | 公開鍵(**RSA**。作るときに指定した鍵) |
| 8301 | チューナーのHTTP配信(`nasne-recpt1`。B-CASで復号済みのTSが取れる) | **なし**(LAN内の誰でも受信できる) |
| 8302 | 状態ページ(読み取り専用。[docs/18](docs/18_status_page.md)) | **なし**(`NASNE_STATUS_BIND=127.0.0.1` で閉じる、`NASNE_STATUS_ENABLE=0` で止める) |
| 23 | telnet | **既定では開かない**。デバッグ用に `--telnet early\|fail` を付けて作った `.dlm` と、`nasne-boot-switch rescue-once` の間だけ開く(**認証なしでrootシェル**) |

古いカーネル(2.6.29)とOpenSSH 6.0のため、**セキュリティ更新は受けられません**。信頼できないネットワークには繋がないでください。

## 主な解析結果

| 項目 | 要点 | 詳細 |
|---|---|---|
| ハードウェア | XCode 4210 + DDR3 512MB(Linuxに渡るのは248MB)+ TC90532系復調IC | [docs/01](docs/01_hardware.md) |
| ブートチェーン | SoC内蔵ROM → U-Boot 1.1.3 → 4段目ブート → Linux 2.6.29。**署名検証なし(CRC32のみ)** | [docs/02](docs/02_boot_chain.md) |
| ファーム形式 | `.dlm` = 独自Blowfish変種(鍵はファーム内に平文)。HDD紐付けは本体個体IDの照合だけ | [docs/03](docs/03_firmware_format.md) |
| Debian直起動 | 自前カーネル+内蔵initramfs → p3のDebianへ `switch_root` | [docs/05](docs/05_kernel_and_direct_boot.md) |
| ウォッチドッグ | MCUへ I2C で `[0x20, 0x01]` を書くと停止 | [docs/06](docs/06_mcu_watchdog.md) |
| ドライバのioctl | `/dev/vixs/xcodedrv` のプロトコル、B-CASの経路 | [docs/07](docs/07_driver_ioctl_bcas.md) |
| チューナー | I2Cバス1の復調IC×2と、その奥(パススルー)のRFチューナーIC×3。地デジの選局手順 | [docs/08](docs/08_tuner_i2c.md) |
| TV受信・配信 | B-CAS復号済みの元画質TSを取り出す `nasne-recpt1`(CLI/HTTP) | [docs/11](docs/11_tv_streaming.md) |
| 復号の仕組み | TSパススルー、B-CAS、`OPEN_SECUREDTS` のioctl手順 | [docs/12](docs/12_ts_and_bcas_decrypt.md) |

できること・できないこと・未解明の項目の詳細は **[docs/10_status_and_limits.md](docs/10_status_and_limits.md)**。

## ドキュメント

| 文書 | 内容 |
|---|---|
| [00_where_to_start](docs/00_where_to_start.md) | **どの手順書を読むか**(目的・バージョン・入れたいもの・触る範囲ごとの振り分けリスト) |
| [01_hardware](docs/01_hardware.md) | 基板・主要IC・メモリ配分 |
| [02_boot_chain](docs/02_boot_chain.md) | SPIフラッシュの地図、ブートチェーン、純正の起動フロー |
| [03_firmware_format](docs/03_firmware_format.md) | `.dlm` の暗号とヘッダ、HDD紐付け(`00110022.dlm`) |
| [04_hdd_recovery_guide](docs/04_hdd_recovery_guide.md) | **HDD全損機の復旧手順** |
| [15_p3_structure_and_hai](docs/15_p3_structure_and_hai.md) | p3の初期構造と `.hai`(v1.00なしで復旧できる理由) |
| [16_spi_backup_dlm](docs/16_spi_backup_dlm.md) | SPIフラッシュを読むだけでバックアップする `.dlm`、バックアップへ戻す `.dlm` |
| [17_official_web_api](docs/17_official_web_api.md) | 公式Web APIの呼び方(認証トークン、LED制御、初期化API) |
| [25_official_update_push](docs/25_official_update_push.md) | 公式アップデート経路でカスタム .dlm を適用する(push方式。前提・版ゲート・容量・エラーコード表) |
| [26_media_engine_firmware](docs/26_media_engine_firmware.md) | メディアエンジンのファーム(ARC)の解析と、secondary プールの上限(22 個)を広げる対策 `fw_secondary`(Issue #14) |
| [18_status_page](docs/18_status_page.md) | 状態ページ(HDD温度・SMART・メモリ・ディスク・MCU・チューナー。HTTP、JSON、Prometheus) |
| [19_new_kernel_survey](docs/19_new_kernel_survey.md) | 新しいカーネル(6.x)を作るために必要な情報の調査(ベンダーソースの実測、移植の対象、`xcode4drv`、デバッグの進め方) |
| [20_compatibility_and_reports](docs/20_compatibility_and_reports.md) | **対応状況のマトリクス**(モデル・ファーム・HDD・機能)と、検証結果の報告のしかた(個体情報を出さない `nasne-report`) |
| [22_new_kernel_612](docs/22_new_kernel_612.md) | **新しいカーネル(Linux 6.12 LTS)+ Debian 12**: ビルドと導入の手順、xcode4drv の移植、SoC の癖、USB、動くもの・動かないもの |
| [23_kernel_feature_inventory](docs/23_kernel_feature_inventory.md) | 6.12 カーネルの機能一覧、省いたもの、追加できそうなもの(KNL スロットの容量との兼ね合い) |
| [24_layers](docs/24_layers.md) | **情報の層(固定 / 公式 / 自作共通 / 旧カーネル / 新カーネル)と、全文書の対応表、自分の環境で調べるための逆引き** |
| [21_troubleshooting](docs/21_troubleshooting.md) | **トラブルシューティング**: LEDの状態とネットワークの応答から、原因と対処を引く表(HDDの復旧、公式の起動、Debian直起動、フォールバック) |
| [05_kernel_and_direct_boot](docs/05_kernel_and_direct_boot.md) | カーネルのビルド、SPIへの書き込み、Debian直起動の作り方 |
| [06_mcu_watchdog](docs/06_mcu_watchdog.md) | ウォッチドッグの正体と止め方、MCU・LEDのメモ |
| [07_driver_ioctl_bcas](docs/07_driver_ioctl_bcas.md) | `xcode4drv` のioctl、B-CAS |
| [08_tuner_i2c](docs/08_tuner_i2c.md) | 復調IC・RFチューナーICとのI2C通信 |
| [09_tools](docs/09_tools.md) | **スクリプト・ツールの使い方** |
| [11_tv_streaming](docs/11_tv_streaming.md) | **地デジの受信・配信**(`nasne-recpt1`) |
| [12_ts_and_bcas_decrypt](docs/12_ts_and_bcas_decrypt.md) | TS取得とB-CAS復号のioctlレベルの手順 |
| [10_status_and_limits](docs/10_status_and_limits.md) | できること・できないこと・未解明 |
| [13_full_setup_from_official_hdd](docs/13_full_setup_from_official_hdd.md) | **公式HDDの `00550066.dlm` を1ファイル差し替えるだけで、Debian直起動まで**(SPI書き換えもnasne自身で実行) |
| [14_newer_debian_kernel_and_distribution](docs/14_newer_debian_kernel_and_distribution.md) | Debian・カーネルを新しくできるか / 成果物を配布してよいか |
| [boxster_cmd_table](docs/boxster_cmd_table.md) | ドライバのioctlコマンド番号表 |

## 必要なもの

- Linux のPC(Python 3.8+、Docker、`debootstrap`、`qemu-user-static`、`flashrom`、`sfdisk`、`mkfs.ext3` など。6.12 カーネルのビルドには、`gcc-mipsel-linux-gnu`・`make`・`gcc`・`flex`・`bison`・`bc`・`curl`・`unzip`・`patch`(クリーンな Debian 13 で確認。[docs/22](docs/22_new_kernel_612.md))。作業ごとに[docs/09](docs/09_tools.md)に記載)
- SPIフラッシュ書き込みには CH341A 等のSPIライタとSOICクリップ(カーネル差し替えに必要。HDD復旧だけなら不要)
- 実験用の2.5インチHDD(**Debian開発用と、純正のまま残すHDDは別にしておくこと**を強く推奨)

## リポジトリ構成

```
.
├─ README.md
├─ docs/                      … 解析結果とやり方(上の表)
├─ newkernel/                 … Linux 6.12 用: オーバーレイ(プラットフォーム・ドライバ)、パッチ、ビルド、xcode4drv の移植
└─ scripts/
   ├─ dlm_crypto.py           … .dlm のBlowfish変種(暗号・復号)
   ├─ build_dlm.py            … .dlm の構築(ヘッダ/CRC)
   ├─ dlm_mng.py              … 00110022.dlm(マネージャ)の解析・生成
   ├─ ofw_tool.py             … 公式ファームパッケージの分解
   ├─ nasne_hdd_rebuild.py    … HDD復旧用ツール(mkdisk / phase1 / read-id / final / p3init / verify)
   ├─ nasne_hai.py            … HDD登録情報 `.hai` の復号・生成
   ├─ nasne_db.py             … 録画DB(`00000015/*.dat`)の復号・暗号化
   ├─ nasne_setup.py          … 公式ファームから Debian 直起動の `.dlm` までを1コマンドで作る(`check` / `build`)
   ├─ nasne_api.py            … 公式Web API(64210)のクライアント(認証トークン対応)
   ├─ spi_ecc.py              … SPIのECC領域の確認・再構築
   ├─ build_knl.py            … SPIのKNLセグメントの解析・再構築
   ├─ spi_segments.py / spi_boot_decrypt.py … SPIフラッシュのセグメント列挙・ブートチェーン復号
   ├─ build_debian_rootfs.sh  … Debian wheezy (mipsel) のrootfs作成
   ├─ fetch_gpl_sources.sh    … SIE公開のGPLソースの取得
   ├─ kernel_build/           … 自前カーネルのビルド(Docker)と内蔵initramfs
   ├─ stage1/                 … 公式HDDの00550066.dlm差し替えだけでDebian直起動へ移行するツール一式
   ├─ push/                   … 公式アップデート経路で .dlm を適用する (nasne_push.py とテスト)
   ├─ watchdog/               … MCUウォッチドッグ停止(mcui2c、initサービス)
   ├─ newkernel/              … 新カーネル(6.12)用の rootfs 作成・導入・サービス(Debian 12)
   ├─ tools/                  … 実機用のツール(`nasne-recpt1`(TS取得・HTTP配信)、I2C、ioctl、/dev/mem、MTD書き込み、B-CAS)
   ├─ nasne_fe.py             … チューナーのI2C操作(PCからssh経由)
   └─ ghidra/                 … Ghidra headless用の補助スクリプト
```

## 支援について

SonyNasne-debian は個人の趣味で開発しているフリーソフトです。
もし「応援したい」と思っていただけたら、PayPay で寄付を受け付けています。

- PayPay ID: markunr_m

特典などは特に出せませんし、寄付の有無で機能や対応に差がつくこともありません。
開発の励みになりますので、気が向いたらどうぞ。

## ライセンス・注意

- 解析結果とスクリプトは、相互運用性(自分の機器でLinuxを動かすこと)のための個人研究として、[MIT License](LICENSE) で公開しています。自由に clone・改変・再配布してください。
- Sonyのファームウェア本体、SPIフラッシュの内容、B-CASカードや個体の識別情報は含めていません。
- nasne、PlayStation、B-CAS 等は各社の商標です。本プロジェクトはSIE、バッファロー、各社とは無関係です。
