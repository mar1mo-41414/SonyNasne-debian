# 00. どの手順書を読むか(振り分けリスト)

このリポジトリの手順書を、**「どのバージョンで・何をしたくて・何を入れたくて・どこまで触るか」**から選ぶための一覧です。手順そのものは書いていません。各行のリンク先を読んでください。
個々の確認状況(モデル・ファーム・HDD・機能)は [docs/20](20_compatibility_and_reports.md)、困ったときは [docs/21](21_troubleshooting.md) です。

> ⚠️ SPI フラッシュ(基板)を書き換える手順は、失敗すると起動しなくなります。**事前に SPI のバックアップを取ってから**進めてください。Debian 12 配布版には救援モード(背面の IP Reset ボタンを押したまま電源を入れる)があります。従来版や、自分でビルドしたカーネルを SPI に直接書く場合は、**書き戻せる手段(CH341A や Raspberry Pi Pico などの SPI ライタ)も用意**してください。

## 0. 30秒の振り分け

| いまの状況・やりたいこと | まず読む |
|---|---|
| **公式ファームのまま、今まで通り録画やテレビ視聴がしたい!**(Debian にはしない) | [§1-I](#i-公式ファームのまま使う録画テレビ視聴) |
| HDD が壊れた/交換したい。**Debian は要らない**(純正のまま戻したい) | [§1-A](#a-hdd-の復旧純正のまま) |
| **HDD を大きいものに換装したい。公式の録画は持ち越したい** | [docs/30](30_hdd_swap_carry_recordings.md)([§1-A](#a-hdd-の復旧純正のまま)) |
| 純正のまま、SPI の中身を**保存だけ**しておきたい(保険) | [§1-B](#b-spi-のバックアップ読むだけ) |
| nasne で **Debian を動かしたい**(まず試す) | [§1-C](#c-debian-12-配布版linux-612--debian-12開発版) |
| **とにかく最短で Debian + テレビまで行きたい**(おすすめコース) | [docs/release/USER_GUIDE.md](release/USER_GUIDE.md)(全体像は [README](../README.md) の「まず試すなら」) |
| 従来版(Linux 2.6.29 + Debian 7)で、**PC でビルドして**導入したい / 自分で 6.12 カーネルをビルドしたい | [§1-D](#d-自分でビルドする従来版-linux-2629--debian-7--612-カーネルの手動ビルド) |
| **テレビを見たい/録画したい**(Mirakurun・EPGStation・tvheadend・VLC など) | [§1-E](#e-テレビを見る録る) |
| 状態を監視したい/Samba のファイルサーバーにしたい/自動起床したい | [§1-F](#f-運用の周辺状態ファイル共有起床) |
| 元に戻したい(Debian 12 配布版から**公式ファームへ**・純正カーネル・SPI の復元・HDD)/ カーネルを `apt` で更新したい | [§1-G](#g-元に戻す困ったとき) |
| 自分の環境で動いたか報告したい | [docs/20](20_compatibility_and_reports.md)(`nasne-report`。個体情報は出ない) |
| 仕組み・解析の中身を知りたい | [§1-H](#h-仕組み解析の中身を知りたい) |

> **情報の層**: このリポジトリの情報は、**【固定】(ハード・プロトコル)/【OFW】(公式ファーム)/【CFW共通】(自作ファームの共通部分)/【旧】(Linux 2.6.29 + Debian 7)/【新】(Linux 6.12 + Debian 12。配布版)**の 5 つの層に分かれます。各文書の冒頭と、混在している節の見出しの下に、層の印を付けています。**自分の環境に当てはまる層だけ読めば足ります**。定義と全文書の対応表は **[docs/24](24_layers.md)** です。

## 1. 目的別の手順書

### A. HDD の復旧(純正のまま)

> 層: 【OFW】
| したいこと | 手順書 | 前提・注意 |
|---|---|---|
| **HDD を換装して、公式の録画を持ち越す**(旧 HDD は読み取りだけ。容量が大きい HDD へ) | [docs/30](30_hdd_swap_carry_recordings.md) | PC で新 HDD を準備する(`nasne_hdd_rebuild.py swap`)。**SPI の取り外し・外付けの書き込み器は不要**(本体が起動時に NV の登録 HDD 表を自分で書き換える)。録画の再生まで実機で確認済み。**外付け USB に録画しているときの外付けの換装も可**(同じ docs/30 の §8)。別の本体の HDD の持ち込みは未検証 |
| HDD 全損機を、新しい HDD で純正のまま復旧する | [docs/04](04_hdd_recovery_guide.md) | HDD の区画作成とファイルのコピーだけ。SPI の吸い出しも v1.00 も不要(公式 v2.60 で足りる)。他のファーム版数は同ドキュメントの末尾 |
| HDD を入れ替えたら純正が固まる/起動しない | [docs/16](16_spi_backup_dlm.md) の「本体の NV を空にする」(`--mode nvreset`) | 本体の NV と HDD の食い違いの復旧。**NV を空にすると、既存の録画が使用量から外れます**(録画ファイルは残ったまま)。録画を持ち越したい換装は、上の `swap`([docs/30](30_hdd_swap_carry_recordings.md)) |
| p3(録画領域)の初期構造・`.hai` を知りたい | [docs/15](15_p3_structure_and_hai.md) | 復旧の理屈 |

### B. SPI のバックアップ(読むだけ)

> 層: 【OFW】
| したいこと | 手順書 | 前提・注意 |
|---|---|---|
| nasne 自身に SPI を読ませて HDD に保存する(書き込みなし) | [docs/16](16_spi_backup_dlm.md) | 公式 HDD の `00550066.dlm` を 1 ファイル差し替えるだけ。CH341A は不要。**以降のどの SPI 書き換えの前にも推奨** |
| CH341A 等で外から全域をダンプする | [docs/05](05_kernel_and_direct_boot.md)(`flashrom` での読み出し・書き込み) | 基板にクリップを付ける必要あり。最も確実 |
| 純正のまま、公式アップデート機能で自作 `.dlm` を適用する(HDD を開けない) | [docs/25](25_official_update_push.md) | 公式の適用処理に書かせる。版ゲート(現行より新しい版が必須)と sys1 の空き容量が前提 |

### C. Debian 12 配布版(Linux 6.12 + Debian 12・開発版)

> 層: 【新】(導入には【OFW】の更新の仕組みを使う)

| したいこと | 手順書 | 前提・注意 |
|---|---|---|
| 公式ファーム(v2.60)の nasne を、`debian.dlm` を**送るだけ**で Debian 12 にする(**おすすめ**) | [docs/release/USER_GUIDE.md](release/USER_GUIDE.md) | **変換すると HDD の録画は消える**。事前に録画の救出と、SPI のバックアップ([§1-B](#b-spi-のバックアップ読むだけ))。PC は Python 3 だけ(ビルド不要)。外付けの書き込み器は不要 |
| 仕組み・変換後の運用(チェーンローダー、救援モード、カーネルの `apt` 更新)を知りたい | [docs/28](28_debian12_distribution.md) | 読み物 |
| 変換後に、テレビの受信を使えるようにする | [USER_GUIDE](release/USER_GUIDE.md) の「変換したあとにやること」 | `apt-get install nasne-recpt1`。同時受信は設定が要る |
| `apt` でソフトを入れる / 外部の方が作ったアプリを使う | [docs/27](27_apt_repository.md) | `main`(このプロジェクトのパッケージ)と `community`(外部の方の作) |
| 配布物を自分でビルドする | `scripts/release/build_dist.sh`、[release/GPL_SOURCE_OFFER.md](release/GPL_SOURCE_OFFER.md) | 読み物に近い。ビルド環境が要る |

### D. 自分でビルドする(従来版: Linux 2.6.29 + Debian 7 / 6.12 カーネルの手動ビルド)

> 層: 【旧】(導入には【OFW】の更新の仕組みを使う)と、【新】の開発者向けの手順
| したいこと | 手順書 | 前提・注意 |
|---|---|---|
| 公式で動いている HDD から、`00550066.dlm` 1 ファイルの差し替えで **Debian 7 の直起動**にする | [docs/13](13_full_setup_from_official_hdd.md)(`nasne_setup.py` で 1 コマンド) | ビルドする PC が必要(Linux/WSL2/VM)。SPI の KNL を書き換える。**事前に SPI のバックアップ**([§1-B](#b-spi-のバックアップ読むだけ))。Debian 7 は EOL |
| 手でカーネル(2.6.29)をビルドして書き込む | [docs/05](05_kernel_and_direct_boot.md) | 仕組みを知りたい人向け。docs/13 の個別手順と重なる |
| 公式の録画データ(p3)を残したまま入れる / 初期化して入れる | [docs/13](13_full_setup_from_official_hdd.md)(`--p3-mode image`/`format`) | `image`(既定)は録画データを消さない。`format` は消える(配布版は、常に p3 を作り直す) |
| 公式アプリを 1 回だけ起動して戻る | [docs/13](13_full_setup_from_official_hdd.md)「公式アプリを 1 回だけ起動する」 | NV と HDD が揃っていることが条件(従来版のみ) |
| **6.12 カーネルを自分でビルドして、SPI の KNL スロットへ直接書く**(開発者向け) | [docs/22](22_new_kernel_612.md) | **配布版には不要**。SPI を書くので、**外付けの書き込み器と書き戻しの知識**がある人向け。カーネルが KNL スロットの上限(gzip 後 2,621,376 バイト)に収まる必要がある |
| カーネルに何が入っているか/足せるか | [docs/23](23_kernel_feature_inventory.md) | 配布版では、カーネル本体は HDD から読むので、KNL スロットの上限は効かない([docs/28](28_debian12_distribution.md)) |
| USB メモリ(ext4/vfat)・ホットプラグ・スワップ | [docs/22](22_new_kernel_612.md) §7、`scripts/newkernel/setup_swap12.sh` | 6.12 のみ |
| 新カーネルを作るための調査・設計の経緯 | [docs/19](19_new_kernel_survey.md) | 読み物 |

### E. テレビを見る・録る

> 層: 【CFW共通】
| したいこと | 手順書 | 前提・注意 |
|---|---|---|
| 地デジの受信と配信(`nasne-recpt1`)の使い方 | [docs/11](11_tv_streaming.md) | Debian が動いていることが前提([§1-C](#c-debian-12-配布版linux-612--debian-12開発版)かD)。HTTP/コマンド/プレイリスト |
| VLC などで見る | [docs/11](11_tv_streaming.md)(`/playlist.m3u8`) | ワンセグはプレイリスト対象外(sid 指定で取得可) |
| Mirakurun + EPGStation で予約録画 | [contrib/epgstation](../contrib/epgstation/README.md) | Docker。Mirakurun の `/app-config` と `/app-data` は**両方**永続化([docs/11](11_tv_streaming.md)) |
| tvheadend で予約録画 | [contrib/tvheadend](../contrib/tvheadend/README.md) | IPTV(M3U)で登録 |
| BS/CS を使う | [docs/11](11_tv_streaming.md)(`--scan-all`/`/scan?all`、`nasne_mirakurun_conf.py --sat`) | 受信できる環境の報告あり([docs/20](20_compatibility_and_reports.md))。既定は**チューナー 1 系統**。地デジ+BS/CS の同時受信は `--dual-tuner` で可能(報告者の環境で成立を確認済み。既知の問題あり。[docs/11](11_tv_streaming.md)) |
| KonomiTV など別のアプリで見る | [docs/11](11_tv_streaming.md)・[docs/20](20_compatibility_and_reports.md) | 実視聴の報告あり |
| B-CAS・TS のしくみ | [docs/12](12_ts_and_bcas_decrypt.md)・[docs/07](07_driver_ioctl_bcas.md) | 読み物 |
| 受信がおかしい(busy・503・映像が乱れる) | [docs/21](21_troubleshooting.md)・[docs/11](11_tv_streaming.md)「トラブルシュート」 | TS の中身の検査は `scripts/tools/ts_analyze.py`([docs/09](09_tools.md))で、PAT/PMT・PID ごとの CC エラー・スクランブル・TEI を見る |

> 🚫 DTCP-IP で保護された**既存の録画の取り出し・復号は扱いません**([README](../README.md))。

### F. 運用の周辺(状態・ファイル共有・起床)

> 層: 【CFW共通】
| したいこと | 手順書 | 前提・注意 |
|---|---|---|
| HDD の温度・SMART・MCU・チューナーの状態を見る(Prometheus・JSON も) | [docs/18](18_status_page.md) | Debian 直起動なら既定で入る |
| Home Assistant に出す | [contrib/homeassistant](../contrib/homeassistant/README.md) | オプション |
| `/data` を SMB で共有する | [contrib/samba](../contrib/samba/README.md) | オプション |
| 予約に合わせて自動起床・録画後に自動で電源オフ | [contrib/epgstation](../contrib/epgstation/README.md)(`nasne-waked`) | EPGStation が前提。LAN からの電源オンは不可(起床タイマで代替) |
| LED・電源ボタン・ウォッチドッグ | [docs/06](06_mcu_watchdog.md) | Debian 直起動ではウォッチドッグの停止が必須(約 333 秒でリセットされる) |
| ツール(`mtdtool`・`i2cx` など)の使い方 | [docs/09](09_tools.md) | |
| 公式 Web API(LED 制御など)を使う | [docs/17](17_official_web_api.md) | 純正稼働時 |

### G. 元に戻す・困ったとき

> 層: 層による(各手順書の冒頭を参照)
| 状況 | 手順書 |
|---|---|
| SPI の KNL を以前のバックアップへ戻す(公式カーネルへ戻す/試したカーネルを戻す) | [docs/16](16_spi_backup_dlm.md)「バックアップへ戻す」(`--mode restore`) |
| Debian 直起動の機体で SPI の KNL を書き直す | [docs/21](21_troubleshooting.md) §5 |
| **Debian 12 配布版から、公式ファーム(v2.60)へ戻す**(HDD も外付けの機器も要らない。SPI のバックアップが無くても、変換直後の状態なら戻せる) | [USER_GUIDE](release/USER_GUIDE.md)「公式へ戻す」、仕組みは [docs/29](29_return_to_official.md) |
| (従来版)純正アプリに戻す/一時的に純正を起動する | [docs/13](13_full_setup_from_official_hdd.md)(`nasne-boot-switch`・「公式ファームに戻す」) |
| 起動しない・LED が点かない・約 5.5 分ごとに再起動する | [docs/21](21_troubleshooting.md)(LED とネットワークの応答から引く表) |
| 配布版で、カーネルを更新したら起動しない | 救援モード(背面の IP Reset を押したまま電源)で ssh し、`vmlinux.bin.prev` を戻す。または `nasne-kernel-rollback`([docs/28](28_debian12_distribution.md)、[USER_GUIDE](release/USER_GUIDE.md)) |
| 全く起動しなくなった(SPI が壊れた) | SPI ライタ(CH341A、Raspberry Pi Pico など)で書き戻す([docs/05](05_kernel_and_direct_boot.md) の `flashrom`。バックアップがあること) |

### H. 仕組み・解析の中身を知りたい

> 層: 【固定】(一部【OFW】)
基板・ブートチェーン・ファーム形式: [docs/01](01_hardware.md)・[02](02_boot_chain.md)・[03](03_firmware_format.md)。チューナー: [08](08_tuner_i2c.md)・[07](07_driver_ioctl_bcas.md)・[12](12_ts_and_bcas_decrypt.md)・[boxster_cmd_table](boxster_cmd_table.md)。できる/できない: [10](10_status_and_limits.md)。

### I. 公式ファームのまま使う(録画・テレビ視聴)

> 層: 【OFW】(このリポジトリの Debian 化は要りません)
| したいこと | 手順書・アプリ | 前提・注意 |
|---|---|---|
| **公式ファームの nasne のまま、今まで通り録画予約・録画の再生・テレビ(ライブ)視聴をしたい** | **[torne mobile HomeBrew(HBe)](https://github.com/mar1mo-41414/TorneMobileHomeBrew)**(配布は [Releases](https://github.com/mar1mo-41414/TorneMobileHomeBrew/releases)) | Sony の公式アプリのサポートが終わったあとも、公式ファームの nasne を操作し続けるための、**非公式・個人開発**のクライアントアプリです(iOS / Android / Android TV / Mac / Windows / Linux)。録画予約の一覧・作成・変更・削除(録画先の内蔵 / 外付けの選択を含む)、録画一覧と再生、番組表、ライブ視聴ができます。nasne は公式ファーム(検証は v2.60)のままで足り、**このリポジトリのツールは要りません**。録画の再生・ライブ視聴には DTCP-IP の資格情報が要ります(アプリには同梱されません。詳しくは HBe の README) |
| 公式ファームの nasne の HDD が壊れた/大きい HDD に換えたい | [§1-A](#a-hdd-の復旧純正のまま) | 録画を持ち越すなら [docs/30](30_hdd_swap_carry_recordings.md) |

> ⚠️ Debian 12 配布版へ変換すると、公式の録画機能(HBe や公式アプリが使うもの)は使えなくなり、HDD の録画も消えます([USER_GUIDE](release/USER_GUIDE.md))。公式のまま使いたいときは、変換しないでください。変換したあとに公式へ戻す手順は [§1-G](#g-元に戻す困ったとき) です。

## 2. バージョンの選び方

### 2-1. 載せるもの(カーネルと Debian)

| | **Debian 12 配布版(開発版)** | **従来版** |
|---|---|---|
| カーネル | Linux 6.12 LTS | Linux 2.6.29(SIE の GPL ソースから) |
| Debian | 12 "bookworm"(mipsel、systemd) | 7 "wheezy"(mipsel、sysvinit) |
| 入れ方 | `debian.dlm` を公式のアップデート経路で送る([USER_GUIDE](release/USER_GUIDE.md))。PC でのビルド不要 | `nasne_setup.py`([docs/13](13_full_setup_from_official_hdd.md))。HDD のファイル差し替えが主。ビルドする PC が必要 |
| 実績 | 複数の利用者の報告あり([docs/20](20_compatibility_and_reports.md))。**開発版(プレリリース)** | 複数の機体・HDD で確認([docs/20](20_compatibility_and_reports.md)) |
| できること | 地デジ/BS/CS の配信、状態ページ、LED、起床、USB(ext4/vfat・ホットプラグ)、スワップ、`apt` で新しい Debian のパッケージ・カーネルの更新 | 地デジ/BS/CS の配信、状態ページ、LED、起床、Samba など |
| SPI の外付け書き込み器 | 不要(救援モードあり) | 導入には不要。カーネルを壊したときの復旧に必要になりうる |
| セキュリティ更新 | Debian 12 の mipsel は更新対象外([docs/19](19_new_kernel_survey.md)) | Debian 7 は EOL(`archive.debian.org`) |
| 向いている人 | 新しく始める人。`apt` で更新したい人 | すでに従来版で動いていて、変える理由がない人 |

Debian 13 以降は mipsel が公式から外れたので使えません([docs/14](14_newer_debian_kernel_and_distribution.md))。

### 2-2. 本体モデルと純正ファーム

| 持っているもの | 状況 | 見るところ |
|---|---|---|
| CECH-ZNR2J(初期型)・公式 v2.60 | 作者の主な検証機。すべての手順で確認 | — |
| CUHJ-15004(1TB)・v2.57/v2.60 | 手順どおりに動いた報告あり(Debian 直起動・地デジ・BS/CS) | [docs/20](20_compatibility_and_reports.md) |
| CECH-ZNR1J(250GB の SSD に交換)・v2.60 | 地デジの配信・BS の受信の報告あり | [docs/20](20_compatibility_and_reports.md) |
| その他のモデル | 基板が同じか不明 | 先に [§1-B](#b-spi-のバックアップ読むだけ) でバックアップを取って様子を見る |
| 公式ファームの版数 | v1.00/v2.57/v2.60 の範囲で確認。HDD の `00550066.dlm`(そのHDD自身のもの)から作るのが基本 | [docs/20](20_compatibility_and_reports.md)・[docs/04](04_hdd_recovery_guide.md)「他のファームバージョン」 |
| HDD | 東芝・HGST・Seagate での報告あり。SSD(250GB)の報告も | [docs/20](20_compatibility_and_reports.md) の「HDD」の表 |

## 3. 何を入れたいか → 必要な手順

| 入れたいもの | 必要な前提 | 手順書 |
|---|---|---|
| 何も入れない(公式のまま、録画・視聴を続ける) | HBe(スマホ・PC のアプリ) | [§1-I](#i-公式ファームのまま使う録画テレビ視聴) |
| 純正のまま(HDD の復旧だけ) | なし | [docs/04](04_hdd_recovery_guide.md) |
| Debian(ssh・cron・apt) | SPI のバックアップ。配布版は PC に Python 3 だけ。従来版はビルドする PC | [USER_GUIDE](release/USER_GUIDE.md)(配布版)、[docs/13](13_full_setup_from_official_hdd.md)(従来版) |
| + 地デジ/BS/CS の配信(`nasne-recpt1`) | Debian 直起動。ウォッチドッグの停止(自動) | [docs/11](11_tv_streaming.md) |
| + Mirakurun/EPGStation/tvheadend/KonomiTV | 別のサーバー(Docker 等) | [contrib/](../contrib/epgstation/README.md)・[docs/11](11_tv_streaming.md) |
| + 状態ページ | 既定で入る | [docs/18](18_status_page.md) |
| + 自動起床・自動オフ | EPGStation | [contrib/epgstation](../contrib/epgstation/README.md) |
| + Samba | — | [contrib/samba](../contrib/samba/README.md) |
| + Home Assistant | — | [contrib/homeassistant](../contrib/homeassistant/README.md) |
| + 外部の方が作ったアプリ(apt の `community`) | 配布版(6.12 + Debian 12) | [docs/27](27_apt_repository.md) |
| 新しい Debian 12・USB・スワップ | 配布版(6.12 + Debian 12) | [USER_GUIDE](release/USER_GUIDE.md)、[docs/22](22_new_kernel_612.md) |

## 4. どこまで触るか(リスクと戻し方)

| レベル | 何を変える | 戻し方 | 手順書 |
|---|---|---|---|
| 0. 読むだけ | 何も変えない(SPI を読んで HDD に保存) | 不要 | [docs/16](16_spi_backup_dlm.md) |
| 1. HDD だけ | HDD の中身(純正のまま復旧) | HDD を替えるだけ | [docs/04](04_hdd_recovery_guide.md) |
| 2. HDD の `00550066.dlm` 差し替え | HDD の sys1 の 1 ファイル(SPI は触らない版もある) | 元のファイルに戻す(退避される) | [docs/13](13_full_setup_from_official_hdd.md) |
| 3. SPI の KNL を書き換え(従来版の Debian 7) | SPI の KNL スロット A だけ | `--mode restore`/`mtdtool`、最悪は SPI ライタ。**KNL が壊れた(CRC 不一致)ときは出荷時の B 側で起動** | [docs/13](13_full_setup_from_official_hdd.md)・[docs/16](16_spi_backup_dlm.md) |
| 4. Debian 12 配布版へ変換 | SPI の KNL スロット A(チェーンローダー)と B(救援カーネル)、HDD の p3(**録画は消える**) | 救援モード(背面の IP Reset を押したまま電源)、`nasne-kernel-rollback`。公式へ戻すには SPI のバックアップが要る | [USER_GUIDE](release/USER_GUIDE.md)・[docs/28](28_debian12_distribution.md) |
| 5. 6.12 カーネルを SPI に直接書く(開発者向け) | SPI の KNL スロット A | 上の 3 と同じ。ただし**「起動はするが固まる」カーネルには B 側へのフォールバックが効かない** | [docs/22](22_new_kernel_612.md) |
| 6. ブートローダの差し替え | U-Boot/4 段目 | SPI ライタのみ | **やらない方針**(チェーンローダーで足りる) |

## 5. 迷ったら

1. [docs/20](20_compatibility_and_reports.md) で、自分のモデル・ファーム・HDD の行を見る。
2. 純正の HDD を**触る前に**、[docs/16](16_spi_backup_dlm.md) で SPI をバックアップする。
3. 配布版([USER_GUIDE](release/USER_GUIDE.md))で Debian 12 を動かす。PC でビルドして導入したい、すでに従来版で動いている場合は [docs/13](13_full_setup_from_official_hdd.md)。
4. 動かなかった/動いた結果は、`nasne-report` を添えて Issue の「検証レポート」へ。
