# 31. sshd 入りの公式 2.60 (版 0261) の作り方

公式 2.60 の rootfs に sshd (公開鍵認証のみの dropbear) だけを足した `.dlm` を作る。作業は PC だけで完結する (実機に触るのは最後の送信から)。
作った物には Sony のファームが入るので、git に入れない・配らない。

## 必要なもの

- このリポジトリ (以下のコマンドは直下で実行する)
- Python 3 と `cryptography`
- 公式 2.60 の KRST パッケージ: Sony の公開サーバから取得する (再配布しないこと)
  `http://ps-peripheral.dl.playstation.net/ps-peripheral/nasne/0260/KRST3101_0260_SECURE.dlm`
- 接続に使う公開鍵 (`ssh-ed25519` か `ssh-rsa`)

## 1. パッケージを作る

```bash
python3 scripts/stage1/build_sshd260_package.py --official KRST3101_0260_SECURE.dlm --pubkey ~/.ssh/id_ed25519.pub --out build_stage1/sshd260
```

| 出力 | 中身と用途 |
|---|---|
| `sshd261_krst.dlm` | 公式の KNL・RFS + 改造した DLM。版 0261。**公式アップデート経路で送るのはこちら** |
| `sshd260.dlm` | DLM だけ。版表示 0260。導入後に sys1 の `00550066.dlm` を置き直すためのもの |

`sshd260.dlm` のような DLM 単体は、公式経路に送っても拒否される (reason=8)。

公式との違いは次だけ:

- `usr/sbin/dropbear` と `root/.ssh/authorized_keys` を追加
- `/root` の所有者を 0:0 にする (公式のままだと鍵認証が拒否される)
- rcS の `startdtvtuner` の直前に sshd の起動を足す

## 2. 送る

前提: 本体の版が 0260 以下であること (0261 以上には公式経路で入らない)。録画・再生中でないこと。

```bash
python3 scripts/push/nasne_push.py inspect build_stage1/sshd260/sshd261_krst.dlm
```

種類が KRST (KNL + RFS + DLM) であることを確かめてから、`push` で送る (オプションは `python3 scripts/push/nasne_push.py push -h`、仕組みは [25_official_update_push.md](25_official_update_push.md))。

## 3. 接続する

```bash
ssh -i ~/.ssh/id_ed25519 root@<nasne の IP>
```

鍵認証のみ。ホスト鍵は初回起動時に作られ、sys1 の `sshd/` に残る。

## Windows で作る

Python と Git だけでよい (WSL もビルドも要らない)。Windows の実機で、Linux で作った物と同じファイルができることを確認した。
公式パッケージを置いたフォルダ (このリポジトリの直下) で、PowerShell から:

```powershell
python -m pip install cryptography
```

```powershell
python scripts/stage1/build_sshd260_package.py --official KRST3101_0260_SECURE.dlm --pubkey "$env:USERPROFILE\.ssh\id_ed25519.pub" --out build_stage1/sshd260
```

公開鍵が無ければ、先に `ssh-keygen -t ed25519` で作る。

## 同梱の dropbear

sshd には、ビルド済みの `scripts/prebuilt/dropbearmulti-mipsel` (dropbear 2025.88、静的リンク、パスワード認証なし) を使う。
SHA-256 は `f8c4fbe0d8a778f0f2ad0c1079c78bb6b8c737dd7f68c7c5eb66d2af73473992`。ライセンスは同じ場所の `.LICENSE.txt`。
自分のバイナリを使うときは `--dropbear` で指定する。作り直すときの手順 (Linux。`gcc-mipsel-linux-gnu` と `libc6-dev-mipsel-cross` が要る):

```bash
curl -sSLO https://matt.ucc.asn.au/dropbear/releases/dropbear-2025.88.tar.bz2 && echo "783f50ea27b17c16da89578fafdb6decfa44bb8f6590e5698a4e4d3672dc53d4  dropbear-2025.88.tar.bz2" | sha256sum -c && tar xf dropbear-2025.88.tar.bz2
```

```bash
cd dropbear-2025.88 && printf '#define DROPBEAR_SVR_PASSWORD_AUTH 0\n#define DROPBEAR_SVR_PUBKEY_AUTH 1\n' > localoptions.h && CC=mipsel-linux-gnu-gcc ./configure --host=mipsel-linux-gnu --disable-zlib --disable-utmp --disable-utmpx --disable-wtmp --disable-wtmpx --disable-pututline --disable-pututxline --disable-syslog && make -j4 MULTI=1 PROGRAMS="dropbear dbclient dropbearkey scp" LDFLAGS=-static && mipsel-linux-gnu-strip -o ../dropbearmulti dropbearmulti
```

## 注意

- 版が 0261 になるので、以後は公式経路で 0261 以下を適用できない。
- `sshd260.dlm` への置き直しをしたところ、sshd の無い 2.60 が起動したことがある。別のバンクに同じ版の公式 2.60 があると、そちらが選ばれると推定している (未確認)。版表示が 0261 で困らなければ置き直さない。
- sshd を入れた状態での録画・再生は、導入直後には確認していない。
