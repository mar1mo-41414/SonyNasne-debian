# Third-Party Notices

配布物(`debian.dlm`、`vmlinux.bin`、`bknl.bin`、`root12.img.gz` と apt パッケージ)に含まれる第三者のソフトウェアと、そのライセンスです。
`root12.img.gz` のパッケージ一覧は、Release に添付の `PACKAGES.txt`(配布イメージの `dpkg-query -W`)です。

## 1. Linux カーネル 6.12.112(`vmlinux.bin`、`bknl.bin`)

- ライセンス: GNU General Public License v2.0 only(`COPYING`)
- 出典: <https://www.kernel.org/>(`linux-6.12.112.tar.xz`)
- このプロジェクトによる変更: nasne の SoC(ViXS XCode 4210 "Viper")向けのプラットフォーム追加(`newkernel/overlay/`)、パッチ(`newkernel/patches/`)、設定(`nasne_defconfig`)
- ソース: 上記のパッチ・設定・ビルド手順を、配布物と同じタグで公開します(`GPL_SOURCE_OFFER.md`)

## 2. xcode4drv(メディアエンジンのドライバ、`xcode4drv.ko`)

- ライセンス: GNU General Public License v2(Sony Interactive Entertainment が GPL 遵守のため公開しているソースによる)
- 出典: Sony Interactive Entertainment 公開の `AVDriver7GSP47`(`https://doc.dl.playstation.net/doc/nasne-oss/` のファイル。ページは現在リダイレクトされますが、ファイル本体は取得できます)
- このプロジェクトによる変更: Linux 6.12 への移植パッチ(Release の `.ko` は `newkernel/xc4patches/release/xcode4drv-6.12-nasnebian-<版>.patch`(apt の `nasne-xcode4drv` 1.1 / 1.2 に対応)。通常の `xcode4drv-6.12.patch` はコミュニティの修正を含む別の系統)、`fw_secondary` パッチ(hmasa7 さんの提供。Co-authored-by で明記)
- 注記: SDK ヘッダなど一部のファイルに ViXS 社の権利表記があります。ドライバに含まれるファームウェアの配列(`firmware.c`、約 31 MB)自体には権利表記がなく、真の権利者は ViXS 社である可能性があります。
- ソース: 取得先・パッチ・ビルド手順を公開します

## 3. U-Boot 系のブート情報

配布物には U-Boot のバイナリは含まれません(SPI フラッシュの BOOT 領域は変更しません)。

## 4. BusyBox(インストーラー rootfs)

- ライセンス: GNU General Public License v2.0
- 出典: Debian の `busybox-static` パッケージ(mipsel、Debian 12)
- ソース: Debian のソースパッケージ(`apt source busybox` / <https://snapshot.debian.org/>)

## 5. Dropbear(救援モードの ssh サーバ)

- ライセンス: MIT 系(Matt Johnston ほか。`LICENSE` を参照)
- 出典: <https://matt.ucc.asn.au/dropbear/dropbear.html>(`dropbear-2025.88`)
- このプロジェクトによる変更: 救援用の予備パスワード(MAC アドレス由来)の追加(`newkernel/rescue/dropbear-rescue-pw.patch`)
- 静的リンクに musl libc(MIT)を使用しています

## 6. Debian GNU/Linux 12 (bookworm) のパッケージ(`root12.img.gz`)

`root12.img.gz` は、Debian の公式パッケージ(mipsel)を `debootstrap` で展開したものです。各パッケージのライセンスは、イメージ内の `/usr/share/doc/<パッケージ名>/copyright` にあります。
GPL などのソースは、Debian のソースパッケージとして Debian アーカイブ(<https://deb.debian.org/debian/> の `bookworm`、または <https://snapshot.debian.org/>)から入手できます。

## 7. このプロジェクトのソフトウェア

- ブートローダ(`xcloader`)、miniroot(`nminit`)、インストーラー、`rescue_sh`、nasne-system / nasne-xcode4drv / nasne-tools / nasne-recpt1 の各パッケージ: MIT License(リポジトリの `LICENSE`)
- 鍵の導出(Blowfish の nasne 変種)、DEFLATE 展開(`puff` の方式を自前で書き直したもの)、SHA-256、CRC-32 は自前の実装です。

## 8. 任意同梱(同梱する場合のみ)

- **coax / coaxd**(USB チューナー群のホスト。<https://github.com/mar1mo-41414/coax> の改変フォーク、元は Till0196/coax):
  `cmd/coax` と `cmd/fwextract` は Apache-2.0 OR GPL-2.0-or-later。**`cmd/coaxd` は GPL-2.0-only の成果物を含むため、ビルドしたバイナリ全体が GPL-2.0-only です**(px4_drv など、各ファイルの SPDX と `NOTICE` を参照)。同梱する場合は `LICENSE-APACHE`・`COPYING`・`NOTICE` を一緒に配布してください。

## 配布物に含まれない(同梱しない)もの

- 公式ファームウェア(`.dlm`、SPI ダンプ、公式 rootfs)
- Sony・ViXS のバイナリ(ブートローダ、公式カーネル・ドライバ)
- 個体情報(シリアル、MAC、B-CAS 情報)
