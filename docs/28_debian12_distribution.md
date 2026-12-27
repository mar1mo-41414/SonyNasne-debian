# 28. Debian 12 配布版(`debian.dlm`)の仕組みと運用

> **層**: 【新】(Linux 6.12 + Debian 12)。導入には【OFW】の更新の仕組み(公式のアップデート経路)を使います。

[Releases](../../../releases) の `debian.dlm` を、公式ファーム(v2.60)で動いている nasne へ **公式のアップデート経路で送るだけ**で、Linux 6.12 + Debian 12(mipsel)に変換する配布版です。**開発版(プレリリース)**で、自己責任です。**手順は [docs/release/USER_GUIDE.md](release/USER_GUIDE.md)**(録画が消えること、SPI のバックアップが要ることなど、最初に読む警告を含みます)。この文書は、その**仕組みと、変換後の運用**を説明します。

## 1. 何が配られるか

| ファイル | 内容 |
|---|---|
| `debian.dlm` | 公式のアップデート用パッケージ(KRST)。push ツールが、送信時に配信先などを刻印して送る。公式と同じく **KNL ‖ RFS ‖ DLM の 3 セグメント**で、中身は、チェーンローダー(KNL)、自前の miniroot(RFS)、インストーラー(DLM) |
| `vmlinux.bin` | Linux 6.12 のカーネル(非圧縮)。変換後の本番で使う。nasne が取りに来る(push ツールが TFTP で配る) |
| `bknl.bin` | 救援モード用のカーネル(Dropbear の ssh つき) |
| `root12.img.gz` | Debian 12 のルートファイルシステムのイメージ(ext4) |
| `SHA256SUMS`・`PACKAGES.txt` | チェックサムと、イメージに含まれるパッケージの一覧 |

push ツールは `scripts/push/nasne_push.py` です([docs/25](25_official_update_push.md))。ビルド手順は `scripts/release/build_dist.sh`、対応ソースの入手方法は [release/GPL_SOURCE_OFFER.md](release/GPL_SOURCE_OFFER.md) です。

## 2. 変換で何が起きるか

1. push ツールが、公式のアップデートとして `debian.dlm` を送る。公式の更新処理が、これを適用する。公式のアップデートが SPI で書き換えるのは **KNL スロット A だけ**([docs/02](02_boot_chain.md))なので、ここに**チェーンローダー**が入る。miniroot(RFS)とインストーラー(DLM)は、公式のアップデートと同じく HDD の `sys1` に置かれる。
2. 再起動すると、チェーンローダーが、取得ブート(DHCP と TFTP)で、PC の push ツールから `vmlinux.bin` を取って起動する。自前の miniroot の上で**インストーラー**が動く(`scripts/installer/rootfs/installer.sh`)。
3. インストーラーは、次を順に行う。各ファイルは、SHA-256 を検証し、一致すれば取り直さない(途中で止まっても、再実行で続きから進む)。
   - `vmlinux.bin` を、HDD の `sys1`(sda1、ext3)の `/boot/` へ置く(以後は HDD から読む)。
   - 救援用の ssh 公開鍵を、`sys1` の `/nasne-rescue/authorized_keys` へ置く。
   - **BKNL(SPI のカーネル B スロット)へ、救援カーネル `bknl.bin` を書く**(公式カーネルを置き換える。書き込み後に読み戻して検証する)。A スロット(チェーンローダー)は触らない。
   - `root12.img.gz` を、**p3(sda3)へ直接書き込む**。**公式の録画データはここで消える。**消すのは、p3 が公式の XFS(または空)で、かつ送信時に `--erase-recordings` で消去を承認したときだけ。p3 が読める ext 系のときは上書きしない(起動時の一時的な失敗で、録画や Debian を消さないための安全策)。
   - p3 に、apt の設定(リポジトリの URL と公開鍵)と、root の ssh 公開鍵を置き、最後に完了の印(`/etc/nasne-rootfs-ready`)を置く。
   - 変換の完了を `sys1` に記録して、再起動する。

v3.0.4 以降のインストーラーは、DHCP が通ったあと、自分の出力とカーネルのログを、push した PC(`BASE_URL` のホスト)へ**動的 netconsole(UDP 6666)**で送る。ssh が無い段階でも、止まった理由を PC で読める(`scripts/newkernel/netlog.py` で受ける)。送り先の MAC は、PC が同じ LAN にいれば ARP で引いた PC のもの(ユニキャスト)、引けなければブロードキャスト。ネットワークが上がる前に出した行は、有効にした直後に `(replay)` を付けて再送する。送れなくても(PC のファイアウォールなど)、インストールには影響しない。動くのは変換のときだけで、Debian が起動したあとには影響しない。

実機での所要時間は、送信から ssh できるまで約 10〜14 分でした(2 台の実測)。

## 3. 変換後の起動のしくみ

```
boot ROM → U-Boot 1.1.3 → 4段目ブート → KNL スロット A: チェーンローダー
        → HDD の sys1(sda1、ext3)の /boot/vmlinux.bin を読む(設定は /boot/nasne-boot.conf)
        → Linux 6.12(内蔵 initramfs)→ p3(sda3、ext4)の Debian 12 を `/` にして systemd で起動
```

- **U-Boot と 4 段目ブート、SPI の RFS は、触りません。**SPI で書き換えるのは、KNL スロット A(チェーンローダー。公式の更新が書く)と、KNL スロット B(救援カーネル。インストーラーが書く)だけです。
- チェーンローダーは、SATA を自分で初期化して `sys1` の ext3 を読み、カーネルを物理 `0x10040000` へ置いてジャンプします。KNL スロットの上限(gzip 後 2,621,376 バイト)は、**カーネル本体には効きません**(HDD から読むため)。上限が残るのは、SPI に入る救援カーネルです。
- `/boot/vmlinux.bin` が読めないときは、チェーンローダーが **BKNL(救援カーネル)**へ切り替えます。
- カーネルの更新は、**SPI を書かずに** `sys1` のファイルを置き換えるだけです([§5](#5-カーネルの更新apt))。

## 4. 救援モード

本体**背面**の IP Reset ボタンを押したまま電源を入れると、BKNL の救援カーネルで起動します(前面にはボタンがありません)。

- 入れたかどうかは、前面の REC と LAN のランプが**交互に点滅**するかで分かります(ボタンを受け付けた合図です)。点滅しないまま通常の起動になったときは、受け付けられていません。チェーンローダーは、電源を入れてしばらくしてから約 0.2 秒の間、ボタンが押され続けているかを調べ、**途中で 1 回でも離れていると**通常の起動に進みます(接点のノイズで救援に化けないための判定です)。入れないときは、ボタンを奥まで押し込んだまま電源を入れ直してください(数回に 1 回しか入れなかった報告があります。Issue #42)。
- ssh は、変換時に `--ssh-key` で渡した公開鍵で入れます。公開鍵が使えない場合の予備として、本体の MAC アドレスから導出した予備パスワードもあります(電源を入れ直すと消えます。物理的に IP Reset を押して電源を入れることが前提の保護です)。
- HDD の中身の確認と修復ができます。たとえば、`sys1` の `/boot/vmlinux.bin` が壊れたときに、`vmlinux.bin.prev` を戻せます([§5](#5-カーネルの更新apt))。

## 5. カーネルの更新(apt)

`nasne-kernel` パッケージが、`sys1` の `/boot/vmlinux.bin` を更新します。

```bash
apt-get update && apt-get upgrade
reboot
```

- **書き込み → 検証 → 名前の付け替え**の順で行い、途中で電源が切れても、半端なファイルは残りません。
- 更新の前のカーネルは `vmlinux.bin.prev` に残ります。**新しいカーネルで困ったら** `nasne-kernel-rollback` を実行して再起動します。
- 新しいカーネルが**起動はするが固まる**とき(PWR が緑点滅のまま進まないなど)は、救援モードで ssh して、`vmlinux.bin.prev` を `vmlinux.bin` へコピーします。
- 変換した時期が古く、`nasne-kernel` が入っていないときは、`apt-get install nasne-kernel` を実行します。
- カーネルの更新には、チェーンローダーは関係しません。**チェーンローダー自身と救援カーネルは、apt では更新しません**(SPI を書くので、新しい `debian.dlm` で更新します)。

## 6. apt のリポジトリとパッケージ

方針と、`community` コンポーネントの登録条件は [docs/27](27_apt_repository.md) です。

| パッケージ | 内容 |
|---|---|
| `nasne-system` | MCU ウォッチドッグ、LED、電源ボタン、電源オフと起床、状態ページ、時刻同期 |
| `nasne-xcode4drv` | チューナー・B-CAS・メディアエンジンのドライバ(`.ko`。カーネルと対)。引数は `/etc/default/nasne-xcode4drv` |
| `nasne-recpt1` | 地デジ・BS/CS の受信と HTTP 配信([docs/11](11_tv_streaming.md)) |
| `nasne-tools` | `ledctl`・`i2cx`・`mtdtool` など |
| `nasne-kernel` | `sys1` の `/boot/vmlinux.bin`(上の §5) |
| `nasnebian-keyring` | apt の署名鍵 |

`nasne-xcode4drv` の `.ko` は、カーネルと**対でビルドされた**ものだけが動きます。カーネルだけを更新して、ドライバを古いままにすると、チューナーが使えなくなることがあるので、`apt upgrade` で**両方を一緒に**更新してください(`nasne-kernel` は、古い `nasne-xcode4drv`(1.2 より前)とは同居できない設定になっています)。

## 7. 旧カーネル版との関係

この配布版は、旧カーネル版(Linux 2.6.29 + Debian 7。[docs/13](13_full_setup_from_official_hdd.md))とは**別の経路**です。どちらも、公式の更新の仕組みで導入します。

| | Debian 12 配布版(この文書) | 旧カーネル版(docs/13) |
|---|---|---|
| カーネル・Debian | Linux 6.12 + Debian 12 | Linux 2.6.29 + Debian 7 |
| 必要なもの | 配布物と push ツール(PC に Python 3) | ビルドする Linux の PC(Docker・`debootstrap` など) |
| SPI の外付け書き込み器 | 不要(失敗しても救援モード) | 導入には不要。**カーネルを壊したときの復旧に必要になりうる** |
| カーネルの更新 | `apt`(SPI を書かない) | SPI の KNL スロットを書き換える |
| 公式への戻し | nasne の上から戻せる(控え(`33004400/`)が nasne に残っていれば。SPI は、バックアップがあればそれで、無ければ公式パッケージから組み直して戻す。[docs/29](29_return_to_official.md))。無ければ [docs/16](16_spi_backup_dlm.md) | docs/16 |

旧カーネル版からの変換は、いったん公式 v2.60 へ戻してから行います([USER_GUIDE](release/USER_GUIDE.md)の「公式へ戻す」)。
