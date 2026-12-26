# 04. HDDが全損したnasneを、HDDのファイル操作だけで復旧する手順

> **層**: 【OFW】 公式ファームのための HDD 復旧です。Debian の導入は [docs/13](13_full_setup_from_official_hdd.md)(【旧】)。

> 対象: nasne(CECH-ZNR2J、ファーム v2.60)の内蔵HDDが壊れて、新しいHDDに交換したい人。
> **必要な作業はHDDの区画作成とファイルのコピーだけ**です。基板のフラッシュ(SPI)の吸い出し・書き込みなど、はんだや専用機器が要る作業は一切ありません。
> **v1.00 のファームは不要です**(入手が難しいため、v2.60 だけで復旧できるようにしました)。
> 仕組みの詳細は [03_firmware_format.md](03_firmware_format.md) と [15_p3_structure_and_hai.md](15_p3_structure_and_hai.md)。
> 自己責任でお願いします(新しいHDDの中身は全部消えます。録画データも復元できません)。

## 結論(実機で確認した内容)

- HDDと本体の紐付け(`00110022.dlm`)は、本体に一度書かせて読み取り、このリポジトリのツールで完全版を作れる。
- v2.60 は、p3(録画領域)に「初期構造」(HDD登録情報 `.hai`、録画DBの雛形、空のディレクトリ群)が無いと、起動の途中で固まる。
  従来は v1.00 に作らせていたが、**この構造は `p3init` で作れる**(`.hai` は形式を解読して生成、録画DBの雛形は固定のデータ)。詳細は [docs/15](15_p3_structure_and_hai.md)。
- 空のHDDから、v1.00 を一度も使わずに v2.60 が起動することを、実機で確認した(下の表)。

## 推奨: 1 回の起動で済む手順(`onepass`)

**HDD に区画を作って、自己修復版の `00550066.dlm` を 1 つ置くだけ**で、nasne が 1 回の起動で、個体 ID の書き出し・p3(録画領域)の初期化・HDD 登録まで自分でやります。
本体の個体 ID を PC に持ち帰る手順(下の「手順」のステップ1〜2)も、p3 の初期構造を作る作業も要りません。

仕組み: 公式の `00550066.dlm` のヘッダ `+8` を 0 にして、`startdtvtuner`(公式アプリの起動前)に小さな起動フックを差し込んだものを置きます。
nasne の init が不完全な `00110022.dlm` を自動生成し、フックがアプリの起動前に完全版へ直します(個体 ID は自動生成された値をそのまま使います)。
p3 が未初期化(先頭 64KB が全部ゼロ)のときだけ、フックが公式と同じ `mkfs.xfs` で XFS を作り、p3 の初期構造と HDD 登録情報(`.hai`)を置きます。
**すでに何かが書かれている p3(XFS・ext など)には触れません。** 公式 rootfs の差分は、`startdtvtuner` の差し替えと、フック用の小さなツール `mngfix`(約 10KB)・p3 初期構造の追加だけで、
`onepass` が差分を検査してから書きます。

追加で要るもの: `mipsel-linux-gnu-gcc`(`sudo apt install gcc-mipsel-linux-gnu`)。`mngfix` はスクリプトがソース(`scripts/tools/mngfix.c`)からビルドします(ビルド済みバイナリは配布しません)。

```bash
lsblk -o NAME,SIZE,MODEL,SERIAL        # 新しいHDDの名前とシリアルを確認(以後 /dev/sdX)
sudo python3 scripts/nasne_hdd_rebuild.py mkdisk /dev/sdX --serial <lsblkのシリアル> --p3 raw     # 全消去。sys1・sys2を作り、p3は区画だけ(未初期化)
sudo mkdir -p /mnt/nasne_sys1 && sudo mount /dev/sdX1 /mnt/nasne_sys1
sudo python3 scripts/nasne_hdd_rebuild.py onepass KRST3101_0260_SECURE.dlm /mnt/nasne_sys1
sync && sudo umount /mnt/nasne_sys1
```

(公式ファームの入手は、下の「準備するもの」と同じです。`mkfs.xfs` は、この手順では PC 側に要りません。)

HDD を nasne に挿して電源を入れます。PWR が緑に点灯して、アプリ(WebUI)から見えれば成功です(数分。初回は p3 の初期化も入ります)。
結果は、sys1 の `mngfix.log` に残ります。すでに p3 が初期化済みの HDD(録画を残したまま `00110022.dlm` だけ失った場合など)にも使えます。その場合 p3 には触れません。

検証状況: 空の HDD(区画だけ、全部ゼロ)から、1 回の起動で、アプリが起動して HDD が「登録済み」になるところまで確認済みです。再起動しても p3 の中身はそのままでした。
**別のモデル・物理セクタ 4096 のHDD・v2.60以外のファームでは未検証**です。同型の別の個体(2台目)と、容量の違うHDD(250GB・500GB)では、HDD 換装の `swap`([docs/30](30_hdd_swap_carry_recordings.md))が同じ自己修復版 `00550066.dlm` と `p3init` の構造を使って、2台の本体で通しています。

> 以下の「手順」(ステップ1・2に分けた従来の方式)は、`mipsel-linux-gnu-gcc` が使えない場合の代替として残してあります。

## 背景(読み飛ばしてよい)

nasneは起動時に、HDDの `00110022.dlm`(マネージャ)に書かれた「本体の個体ID」が自分のIDと一致するか確認し、一致しないとLEDが点滅したまま起動しません
(これが「HDDと本体の紐付け」の正体です)。IDは本体ごとに違い、外からは見えません。
そこで、**本体自身に一度IDを書かせてから取り出し、それを使って完全なHDDを作る**、という2段階で復旧します。

## 検証状況(正直に)

| 内容 | 状態 |
|---|---|
| **`onepass`(自己修復版の `00550066.dlm` だけ)で、区画だけの空のHDDから1回の起動**(マネージャ完全化・p3のXFS作成・初期構造・`.hai`・アプリ起動・HDD登録まで) | ✅ 実機で確認(1台。再起動後もp3は保持) |
| 空のHDDで、ヘッダ`+8=0`の v2.60 を置いて起動 → 本体のinitがマネージャ(`00110022.dlm`)・バンクdir・sys2を自動生成(個体IDが読み出せる) | ✅ 実機で確認(HDD2台) |
| 上のIDで `final`(v2.60)+ `p3init` で作ったHDDが、v1.00 なしで v2.60 として起動 | ✅ 実機で確認(HDD2台中1台で通しを確認。この最初の通しの時点では本体は1台) |
| `p3init` なし(p3が空のXFS)で `final` だけ | ❌ 起動の約35秒後に固まる |
| (参考)v1.00 の `00550066.dlm` を使う記事の方式でも復旧できる | ✅ 実機で確認(v1.00 のファイルが手元にある場合) |
| 別の本体での `p3init`(録画DBの雛形が本体のIDに依存しないか) | ✅ 同型の2台目の本体で、`swap`(`p3init` で作った初期構造+旧HDDの録画の移植)の通しをして、公式が起動し、録画の再生まで確認([docs/30](30_hdd_swap_carry_recordings.md))。雛形は、別のHDD2台で v1.00 が作ったものとバイト単位で一致。別のモデルは未検証 |
| v2.60より古いファームがSPIに入っている本体、v2.60以外のファーム | ⚠️ 一部だけ。**KNL・rootfs とも v1.51 の状態から、公式の更新で v2.60 まで通した**(実機1台。KNL だけ v1.51 世代に戻した状態でも公式アプリは起動)。ほかの版(v1.52〜v2.5x)の途中の状態は未検証 |

## 準備するもの

- **Linux** が動くPC(Ubuntu等。USBのライブ起動でよい)。Windows/Macではext3・XFSの読み書きが難しいため、Linuxを使ってください。
- 交換用の2.5インチSATA HDD(500GB / 1TB。**中身は消えます**)と、USB-SATA変換アダプタ
- Python 3.8以上と `sfdisk` `partprobe` `wipefs` `mkfs.ext3` `mkfs.xfs`(`sudo apt install python3 fdisk parted e2fsprogs xfsprogs`)
- このリポジトリの `scripts/` フォルダ(`git clone`で取得)
- **公式ファーム v2.60**(Sonyの公開サーバから誰でも入手可能。再配布はしないでください):
  ```bash
  wget http://ps-peripheral.dl.playstation.net/ps-peripheral/nasne/0260/KRST3101_0260_SECURE.dlm
  ```

## 手順

以下、新しいHDDが `/dev/sdX` として見えているとします。**`sdX`は必ず `lsblk` で型番・容量・シリアルを見て確認してください。間違えるとPCのディスクが消えます。**

> **マウントを忘れないでください。** `sync && sudo umount ...` で `not mounted` と出たら、マウントできていません。このままだとファイルはHDDではなく
> PC(ライブUSB)のメモリ上に書かれ、HDDは空のままなので、nasneは電源LEDが点滅したまま起動しません(ツールもマウント漏れを検出して止まります)。

### 1. HDDを作り直す(全消去)

```bash
lsblk -o NAME,SIZE,MODEL,SERIAL                              # 新しいHDDの名前とシリアルを確認
sudo python3 scripts/nasne_hdd_rebuild.py mkdisk /dev/sdX --serial <lsblkで確認したシリアル>
```

`mkdisk` は、シリアルが合わないとき・マウント中の区画があるとき・システムのディスクのときは何もしない。やること:
区画(sys1=256MB・ブート、sys2=1GB、p3=残り)を作り、sys1・sys2を `mkfs.ext3 -F -L sys1/sys2`、p3を **記事と同じオプションのXFS**
(`mkfs.xfs -f -m crc=0 -d agcount=4 -i size=256,attr=2,projid32bit=0 -L user -n ftype=0 -s size=512`。`agcount` は1TBまで4、2TBまで8、それ以上は16)にする。

> 古いnasneのカーネル(2.6.29)に合わせたオプションです。デフォルトのまま作ったXFSは、nasneが正しく認識しないという報告が複数あります。

### 2. 本体に個体IDを書かせる

```bash
sudo mkdir -p /mnt/nasne_sys1 && sudo mount /dev/sdX1 /mnt/nasne_sys1
findmnt /mnt/nasne_sys1        # 何か表示されればマウントできている(何も出なければ失敗。次に進まない)
python3 scripts/nasne_hdd_rebuild.py phase1 KRST3101_0260_SECURE.dlm /mnt/nasne_sys1     # ヘッダ+8=0の版を置く
sync && sudo umount /mnt/nasne_sys1
```

HDDをnasneに挿して電源を入れ、**2〜3分待って電源を切り**、HDDをPCに戻す(initが個体IDを書くところまでで十分。**アプリが少し動いて、p3に `share` などが作られる**ことがあり、そのときは手順3の `p3init` が「空ではない」と断る。対処は下の「困ったとき」)。

```bash
sudo mount /dev/sdX1 /mnt/nasne_sys1
python3 scripts/nasne_hdd_rebuild.py read-id /mnt/nasne_sys1        # 個体ID(16桁)が出れば成功。控える
```

### 3. 完全版のHDDにする

```bash
python3 scripts/nasne_hdd_rebuild.py final KRST3101_0260_SECURE.dlm /mnt/nasne_sys1 --chipid <控えた16桁>
python3 scripts/nasne_hdd_rebuild.py verify /mnt/nasne_sys1         # 「結果: OK」を確認
sync && sudo umount /mnt/nasne_sys1

sudo mkdir -p /mnt/nasne_p3 && sudo mount /dev/sdX3 /mnt/nasne_p3
findmnt /mnt/nasne_p3
sudo python3 scripts/nasne_hdd_rebuild.py p3init /mnt/nasne_p3 --chipid <控えた16桁> --device /dev/sdX
sync && sudo umount /mnt/nasne_p3
```

- `final` は、`00550066.dlm`(公式のまま)、`00110022.dlm`(本体のIDを入れた完全版)、バンクdir `11002200`・`33004400`(KNL・RFS・rootfs・マネージャ)を作る。
- `p3init` は、空のp3に `.hai`(HDD登録情報。IDとHDDのシリアルから生成)、録画DBの雛形、空のディレクトリ群を作る。**p3が空のときだけ動く**(録画データを守るため)。

### 4. 起動する

HDDをnasneに挿して電源を入れる。約1分で公式アプリが起動し、PWRが緑になる(`http://<nasneのIP>:64210/status/softwareVersionGet` が `0260` を返す)。
ネットワークの設定などは公式の画面(nasne HOME、nasne ACCESS)から行う。

**PWR/REC が赤点灯、LAN が点灯したまま、ネットワークにも出ない(約40秒で止まる)場合**は、本体のNV(SPIの設定領域)に、前に使っていたHDDの状態が残っていて、新しいHDDと食い違っている可能性が高い
(別のHDDを使っていた本体で起きる。実機で確認)。**NVを空にする `.dlm` に差し替えて、もう一度起動する**と直る
(今のNVは、先にHDDの `/spi_backup/` へ保存されるので、あとで戻せる。作り方は [docs/16](16_spi_backup_dlm.md) の `--mode nvreset`):

```bash
# 0. mtdtool(nasne 用の実行ファイル)をビルドする。--mtdtool に渡すのは、C のソース(mtdtool.c)ではなく、ここでできるバイナリ
sh scripts/build_tools.sh build_tools_out        # → build_tools_out/mtdtool(mipsel-linux-gnu-gcc が要る。docs/09)
# 1. HDD の sys1 をマウントして、元の 00550066.dlm を控える(あとで戻す)
sudo mount /dev/sdX1 /mnt/nasne_sys1             # sdX は HDD(lsblk で確認)。sys1 は 1番目の区画
cp /mnt/nasne_sys1/00550066.dlm 00550066.dlm.orig
# 2. NVを空にする版を作って、sys1 の 00550066.dlm と置き換える
python3 scripts/stage1/make_stage1_dlm.py build --official 00550066.dlm.orig --out nvreset.dlm --mode nvreset --mtdtool build_tools_out/mtdtool
sudo cp nvreset.dlm /mnt/nasne_sys1/00550066.dlm; sync; sudo umount /mnt/nasne_sys1
# 3. HDDをnasneに挿して電源を入れる。NVを保存・消去して自動で再起動し、約3分で公式アプリが起動する(1回だけ実行される)
# 4. 起動を確認したら、HDDをPCに戻して、元の 00550066.dlm.orig を 00550066.dlm として戻す
sudo mount /dev/sdX1 /mnt/nasne_sys1; sudo cp 00550066.dlm.orig /mnt/nasne_sys1/00550066.dlm; sync; sudo umount /mnt/nasne_sys1
```

間違えやすい点:
- `build` でできるのは `nvreset.dlm`(作業用のファイル)。**sys1 の `00550066.dlm` に置き換えない限り、nasne には何も起きません**。
- 手順2のあとに `nasne_hdd_rebuild.py final` などを実行すると、sys1 の `00550066.dlm` が普通の公式版に書き直されて、NVリセット版が消えます。
- `--official` に渡すのは sys1 の `00550066.dlm`(公式の v2.60 など)。p3 の中にはありません。sys1 をマウントしてから指定します。

## (参考)v1.00 の `00550066.dlm` が手元にある場合

v1.00(21,287,161バイト、md5 `1c921378f2a7846a6492982c98c82fcd`)で p3 を初期化させる、ネットの記事の方式も使える。Sony由来のファイルで、Sonyは配布していない。

```bash
sudo python3 scripts/nasne_hdd_rebuild.py mkdisk /dev/sdX --serial <シリアル>
sudo mount /dev/sdX1 /mnt/nasne_sys1
sudo python3 scripts/nasne_hdd_rebuild.py v100 <v1.00の00550066.dlm> /mnt/nasne_sys1; sync; sudo umount /mnt/nasne_sys1
```

nasneに挿して電源を入れ、**約2分後にREC・LANが高速点滅したら電源を抜いて入れ直す**(約40秒で v1.00 が起動し、p3が初期化される)。
そのあとHDDをPCに戻し、手順2の `read-id`、手順3の `final`(`p3init` は不要。p3は初期化済み)でv2.60に置き換える。

## 困ったとき

**LEDの状態と、公式・Debian 直起動を含む全体の症状表は [docs/21](21_troubleshooting.md) にまとめています**(ここでは、この手順に関するものだけ)。

| 症状 | 考えられる原因 |
|---|---|
| 手順2で、2〜3分たってもREC/LANが高速点滅にならない | initの検査に失敗している(`ChipID ERROR`/`DLM date ERROR`/`CRC ERROR`)。区画ラベル(`sys1`/`sys2`)・ext3か確認 |
| 手順4で、PWR/REC赤点灯・LANオレンジで止まる(約35秒後にネットワークも切れる) | p3の初期構造が無い。`p3init` を実行したか確認(空のp3にだけ作れる。すでに何か入っているなら `mkdisk` からやり直す) |
| 手順4で、PWR点滅のままネットワークに出ない | p3の区画が無い(`mkdisk` の既定で作る)、または `final` の `--chipid` が違う |
| 手順4で、PWR緑点滅+LAN/HDDが橙・赤で点滅し、ネットワークに出ない | init の失敗ループ。**sys1に `00550066.dlm` が無い**(マウント漏れでPC側に書いた)ことが多い。HDDをPCに戻して `ls /mnt/nasne_sys1` で `00550066.dlm` `00110022.dlm` `11002200` `33004400` があるか確認 |
| `p3init` が「p3 が空ではない」と言う(実機で再現) | 手順2でnasneを一度起動すると、p3に `share` などが作られることがある。**sys1を消さずに** `sudo python3 scripts/nasne_hdd_rebuild.py mkdisk /dev/sdX --serial <シリアル> --p3-only` でp3だけ作り直し、`p3init` をやり直す(`mkdisk` を丸ごとやり直すと sys1 も消えるので、手順3の `final` からやり直しになる) |
| `00110022.dlm` が作られない(`read-id` が失敗する) | initがそこまで進んでいない。区画のラベルとext3、`00550066.dlm` の配置を確認 |
| 手順4で、`p3init` まで済んでいるのに、約40秒後に固まる(PWR/REC赤点灯・LAN点灯)。本体のSPI(NV領域)を、別のHDDを使っていた頃の状態に戻した後などに起きた | 本体のNV(SPIのjffs2)に、前のHDDとの対応や録画まわりの状態が入っていて、**新しいHDDと食い違う**と、公式アプリが固まる(実機で再現。原本のNVでは固まり、**NVを空にすると復旧した**)。NVを触っていなければ、通常は起きない。**復旧: NVを空にする**(公式アプリが作り直す。設定=本体名などは初期値に戻る): Debianが動くなら `nasne-nvreset reset --yes`、公式のHDDだけなら、復元・NV用の `.dlm`([docs/16](16_spi_backup_dlm.md) の `--mode nvreset`)。いずれも、先に今のNVを保存する |
| 起動するが、HDDが「未登録」と出る | `.hai` のシリアルとHDDが一致していない(`p3init` の `--device` を取り違えた)。`mkdisk` からやり直す |

## 他のファームバージョンを使う場合

`KRST3101_xxxx_SECURE.dlm` は、どのバージョンでも「KNL ‖ RFS ‖ rootfs」の連結で、`nasne_hdd_rebuild.py`はヘッダから日付を取って整合させるので原理的には使えますが、
**本体のSPIに入っているファーム(通常は最後に動かしていたバージョン)より古い/新しいものは未検証**です。迷ったら、その本体が最後に使っていた最新の公式ファーム(v2.60)を使ってください。
