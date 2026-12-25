# 対応ソースの入手方法

このプロジェクトの配布物には、GNU General Public License(GPL)などで配布されているソフトウェアが含まれます。対応するソースコードは、次の方法で入手できます。

## このプロジェクトが公開するもの

配布物(Release)と**同じタグ**のリポジトリに、次のものを含めます。

| 配布物の中身 | 対応ソース・手順 |
|---|---|
| `vmlinux.bin` / `bknl.bin`(Linux 6.12.112。apt の `nasne-kernel` パッケージ内の `vmlinux.bin` も同じ) | 本家のソース(kernel.org の `linux-6.12.112.tar.xz`)+ このリポジトリの `newkernel/overlay/`、`newkernel/patches/`、`nasne_defconfig`、`newkernel/build.sh` |
| `xcode4drv.ko`(メディアエンジンのドライバ) | Sony Interactive Entertainment 公開の `AVDriver7GSP47.zip` + `newkernel/xc4patches/release/` のパッチ + `xc_compat` + `newkernel/xc4drv/build.sh`(版ごとに対応: Release v3.0 / v3.0.1 と apt の `nasne-xcode4drv` 1.1 は `xcode4drv-6.12-nasnebian-1.1.patch` + `xc_compat.h`、`XC_RELEASE=1.1`。apt の 1.2 / 1.2.1 は `xcode4drv-6.12-nasnebian-1.2.patch` + `xc_compat-1.2.h`、`XC_RELEASE=1.2`。apt の 1.3(現行)は `xcode4drv-6.12-nasnebian-1.3.patch` + `xc_compat-1.3.h`、`XC_RELEASE=1`)。取得は `scripts/fetch_gpl_sources.sh`(SHA-256 検証付き) |
| BusyBox(インストーラー) | Debian 12 の `busybox` ソースパッケージ |
| Dropbear(救援モード) | Dropbear 2025.88 + `newkernel/rescue/dropbear-rescue-pw.patch` |
| `root12.img.gz` の Debian パッケージ | Debian 12 (bookworm) のソースパッケージ。パッケージ一覧は Release の `PACKAGES.txt` |

ビルド手順は `scripts/release/build_dist.sh`(配布物一式のビルド)にまとめています。

## apt のパッケージ `nasne-mirakc`(配布物のイメージには入っていません)

| パッケージの中身 | 対応ソース・手順 |
|---|---|
| `mirakc-arib`(同梱の LibISDB が GPL-2.0-or-later なので、バイナリ全体が GPL) | apt のソースパッケージ(`apt-get source nasne-mirakc`。`deb-src` の足し方は `docs/27_apt_repository.md`。`nasne-mirakc_<版>.orig.tar.xz` に mirakc と mirakc-arib のソースが全部入っています)+ このリポジトリの `packaging/nasne-mirakc/`(`debian/` とビルド手順 `build.sh`) |
| `mirakc` | 同上(MIT OR Apache-2.0) |

ビルドは `packaging/nasne-mirakc/build.sh`(Docker があれば PC で動きます)。

## 書面での提供について

上記のうち、公開されているソースを入手できない場合は、Release のページか Issue でご連絡ください。配布物の対応ソースを提供します(提供の費用は実費のみです)。

## 出典の明記

- Sony Interactive Entertainment の公開ソース: `https://doc.dl.playstation.net/doc/nasne-oss/`(現在は `https://www.playstation.com/oss/` へリダイレクトされるが、ファイル本体は旧 URL で取得できる)。公開ページの記録: Wayback Machine。
- 対象版: `AVDriver7GSP47`(`xcode4drv`)。
- ソースの SHA-256 は `scripts/fetch_gpl_sources.sh` に記載。
