# 01. ハードウェア

> **層**: 【固定】 基板・SoC・主要部品。カーネルが何でも、公式でも自作でも同じです。

対象: nasne **CECH-ZNR2J**(初期型、基板シルク `ST15010-D70 REV8`)。

## 主要部品

| 部品 | 型番 | 役割 |
|---|---|---|
| メインSoC | **ViXS XCode 4210**("Viper") | MIPS 74Kc コア(512MHz)+ メディア処理(MPEG-2/H.264)+ SATA / USB / Ethernet。Linuxはこのチップ上で動く |
| 復調IC | **東芝 TC90532系**(基板刻印 `TOSHIBA / TC90532XBG / JAPAN 1152HUL / 773251`。SoC の右下、RF シールドの左、SATA 端子の右斜め上。目視で確認済み) | 地上波(ISDB-T)/ BS・CS(ISDB-S)の復調。**レジスタ配置は Linux の `tc90522` ドライバ(PT3 などの受信カードが使う東芝TC90522)と同じ**で、T=I2C 7bit `0x10`、S=`0x11`、ISDB-S のスロット(TSID)選択は reg `0x8F`/`0x90`([docs/08](08_tuner_i2c.md)) |
| RFチューナーIC(地デジ) | **MaxLinear MxL301**(基板の刻印 `MXL301`、MaxLinear のロゴ) | ISDB-T の RF チューナー(PT3 などでも、東芝の復調ICとの組み合わせで使われる部品)。32ピンQFN。2026-10 の分解の目視 |
| RFチューナーIC(衛星) | **ST STV6110A**(刻印 `STV6110A / HPA8V VJ / KOR 215`、ST のロゴ。`VJ` と `YJ` の見分けが難しく、目視で `VJ`(`Y` なら下に伸びる棒がある)と判断した) | 衛星(ISDB-S)の RF チューナーとみられる。32ピンQFN。BS/CS の動作は作者の環境では未検証 |
| アンテナ給電(BS/CS の LNB 電源)の回路とみられる部分 | RF 入力の右の区画に、16ピンの小さな QFN(刻印 `L4AA` / `P217`。目視で、写真はピントが合わず読めなかった)・ヒューズ(基板リファレンス F1)・470µF/25V の電解コンデンサ・銅箔のパッド | **推測**(刻印が読めない)。docs/08 の「BS 給電」(制御は復調ICの reg `0x14`、2026-12-22 確定。この回路との対応は未確認) |
| DRAM | Samsung K4B1G1646G-BCH9 ×4 | DDR3 1Gbit ×4 = **512MB**(513MHz) |
| ブートフラッシュ | **Spansion S25FL128P**(SPI NOR、16MB、基板リファレンス U44) | U-Boot・カーネル・miniroot・設定を格納 |
| Ethernet PHY | Realtek RTL8211EG | ギガビットEthernet |
| MCU | **Holtek HT68F30**(24 ピン SSOP、基板リファレンス U29。基板の**裏面**、B-CAS カードスロットのすぐ右隣。マーキング `HOLTEK HT68F30`) | 電源・ウォッチドッグ・LED 表示・起床タイマ(I2C)。データシートの端子表で I2C は SDA=PA6(19 番ピン)・SCL=PA7(18 番ピン)が既定の配置で、基板の 1 番ピンの印から数えて該当するピンを特定し、導通の確認でも裏付けた。[docs/06](06_mcu_watchdog.md) |
| B-CASスロット | フルサイズのB-CASカード | 放送のデスクランブル用カード |

> 初代nasneの分解記事(日経テクノロジー)にも、復調ICとして TC90532XBG、SoCとしてViXS製とある。

## デバッグ用ポート

基板にはUART / JTAG用に見えるランド(5ピン×2、2×5ピン×1)があるが、**いずれも信号が配線されていない**
(導通トレースの結果、GND・電源以外どこにも繋がっていない)。Silicon Labs C2ポートも実装なし。
このため **シリアルコンソール・JTAGは使えない**。デバッグはネットワーク経由とHDD/SPIのオフライン検証だけで行う。

## CPU とメモリ

- `system type: Viper`、`MIPS 74Kc`(MIPS32r2、mips16 + DSP ASE)、BogoMIPS 約256。
- 物理メモリ(512MB = `0x00000000`〜`0x1fffffff`)の使われ方:

| 物理アドレス | 用途 |
|---|---|
| `0x00000000`〜`0x0fffffff`(256MB) | メディアエンジン(映像処理)のメモリ。Linuxの管理外 |
| `0x10000000`〜`0x1f7fffff`(248MB) | **Linuxが使うRAM**(`CONFIG_XCODE_MEMBASE`、`memory: 0f800000 @ 10000000`) |
| `0x1f800000`〜`0x1fffffff`(約8MB) | ブートローダとの共有領域。**システム情報ページ `0x1ffef000`**(個体情報、MAC、ファーム版数など) |
| `0x1fff0000`〜(64KB) | **SoCのレジスタ窓**(KSEG1 `0xBFFF0000`)。Board_ID(`0xBFFF00FC`)、GPIO、I2C、WDT など |

- SoCレジスタの主なもの: `0xFC04`+`0x10`×N = GPIO ポートN(`0xFC64` = ポート10 = LED)、I2Cブロック0/1、SATA(`xcode-ahci`)、USB(`sduh-ehci/ohci`)。
- U-Bootは既定環境の `Board_ID=0x1202` をSoCレジスタ `0xBFFF00FC` に書き、カーネルがこれを読む。
  `0x1202` はSDK基板(C2ポートあり)ではないため、dmesgに `BID 00001202 is not a valid XC42xx SDK board` と出る(正常)。
- ドライバソース上の基板名: `BID_VIPER_1202 = XC42xx_H5TQ1G63DFR_H9C_2x2x16_513MHz`。

## SPIフラッシュ

Linuxからは MTD として見える: `mtd0`(`0x000000`〜`0xcfffff`、ブート領域〜RFS)、`mtd1`(`0xd00000`〜`0xfeffff`、JFFS2)。
末尾64KBは非公開。中身の地図は [docs/02](02_boot_chain.md)。

## ディスク

HDDはMBRで3区画。ブートローダやカーネルはHDDには無い(すべてSPIフラッシュ側)。

| 区画 | ラベル | FS | 中身 |
|---|---|---|---|
| p1(256MB) | sys1 | ext3 | ファーム更新パッケージ領域(`.dlm`ファイル群)。[docs/03](03_firmware_format.md) |
| p2(1GB) | sys2 | ext3 | 純正ルートファイルシステム。**毎起動、p1の`.dlm`から丸ごと再構築される** |
| p3(残り) | user | XFS | 録画データ(本体は `.dat` でDTCP-IP保護。`.hai` はHDD登録情報)、設定、共有フォルダ。**Debian構成ではここをext3にしてDebianを置く** |

実機内部でのデバイス名は `/dev/sda1`〜`sda3`(別のPCに繋ぐと名前は変わる)。
