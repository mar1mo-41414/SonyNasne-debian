# 27. apt リポジトリと、community コンポーネント(外部の方が作ったアプリの置き場)

このプロジェクトは、Debian 12 に変換した nasne 向けの apt リポジトリを公開しています。
更新の配布と、依存関係の解決のためです。

- URL: `https://apt.markun.f5.si`
- スイート(codename): `nasne-bookworm`
- アーキテクチャ: `mipsel`(と `source`)
- 署名: プロジェクトの鍵(`nasnebian-keyring` パッケージ、または `https://apt.markun.f5.si/nasnebian-archive-keyring.gpg`)

Debian 12 変換後の nasne には、`main` が最初から設定されています(`/etc/apt/sources.list.d/nasnebian.list`)。

> **更新したあとの注意**: `apt upgrade` はプログラムのファイルを入れ替えるだけで、**すでに動いているサービスは、更新前の版のまま**です。録画していないときに、サービスを再起動してください(たとえば `nasne-recpt1` なら `sudo systemctl restart nasne-recpt1-server`)。再起動し忘れたまま、新しい版の動きを試して合わなかった報告があります(Issue #42)。カーネルは、再起動で切り替わります。

## コンポーネント

| コンポーネント | 中身 | 保証 |
|---|---|---|
| `main` | このプロジェクト自身が作り、実機で確認しているパッケージ(`nasne-system`、`nasne-xcode4drv`、`nasne-recpt1`、`nasne-tools`、`nasne-kernel`、`nasne-mirakc`、`nasnebian-keyring`) | プロジェクトが作り、確認したもの |
| `community` | **Linux 6.12 + Debian 12 の nasne の上で動かす、外部の方が作ったアプリ**のパッケージ | **配布の仲介のみ。動作の保証・サポートはありません** |

`community` は、最初は空です(外部のアプリが登録されたら、ここに載ります)。**自動では有効になりません。**
使いたいときだけ、自分で足してください。

```
deb [signed-by=/usr/share/keyrings/nasnebian-archive-keyring.gpg] https://apt.markun.f5.si nasne-bookworm main community
```

`/etc/apt/sources.list.d/nasnebian.list` の `main` のうしろに ` community` を足して、`apt update` を実行します。

> **注意**: リポジトリの署名は、「このリポジトリから配られた」ことを示すだけで、`community` のパッケージの**内容の安全性を保証するものではありません**。
> 常駐するサービスは、nasne のメモリ・CPU(単一コア)・HDD を使います。入れる前に、パッケージの README と、作者のリポジトリを確認してください。

## ソースパッケージ(GPL のソースの入手)

GPL のプログラムを含むパッケージ(今は `nasne-mirakc`)は、ソースパッケージも同じリポジトリで配っています。`/etc/apt/sources.list.d/nasnebian.list` に次の 1 行を足して `apt update` し、`apt-get source nasne-mirakc` で取れます。

```
deb-src [signed-by=/usr/share/keyrings/nasnebian-archive-keyring.gpg] https://apt.markun.f5.si nasne-bookworm main
```

ファイルを直接取るときは、`https://apt.markun.f5.si/pool/main/n/nasne-mirakc/` の `.dsc` と、それが指す `.orig.tar.xz`・`.debian.tar.xz` です。

## community に載せたい方へ(登録の条件)

6.12 + Debian 12 の nasne の上で動くアプリを作った方の登録を歓迎します。次の条件を満たしてください。

1. **ソースが公開されていて、ライセンスが明記されている**こと(再配布できるもの)。ソースパッケージ(`.dsc`)も一緒に登録します。
2. **Linux 6.12 + Debian 12(mipsel)の実機で動作を確認した**報告があること(モデル・手順・確認した範囲。個体を特定する情報は不要です)。
3. `Depends` に、使う `main` のパッケージを版つきで書く(例: `nasne-recpt1 (>= 1.1)`、`nasne-xcode4drv (>= 1.2)`)。
4. **他のパッケージのファイルを上書きしない**こと。パッケージ名は、`main` と重ならないものにする。
5. **含めてはいけないもの**: 純正ファームウェア、Sony の SDK のヘッダーや実行バイナリ、放送の映像、個体情報(MAC・IP・HDD のシリアル・B-CAS の番号など)。
   SDK 由来のものを再配布する場合は、配布条件を示してください(個別に相談します)。
6. **DTCP-IP で保護された録画の取り出し・復号に関わらない**こと([README の「やらないこと」](../README.md))。
7. 外部に公開するサービス(Web UI や共有)は、**既定では閉じている**か、認証があること。
8. 問題(安全性・ライセンス・他のパッケージへの悪影響)が見つかった場合は、予告なく `community` から外すことがあります。

### 申請のしかた

[Issue の「community への登録申請」](https://github.com/mar1mo-41414/SonyNasne-debian/issues/new?template=community_package.yml)から、パッケージ名・リポジトリの URL・ライセンス・確認した環境を書いてください。
内容を確認して、問題がなければ登録します。`.deb` の用意は、申請者の側(または、こちらで作る場合は、`debian/` を含むソースの場所を教えてください)。

## 管理者向けの手順(参考)

登録は、リポジトリを管理する側が `reprepro` で行います(登録した瞬間に公開されます)。

```
reprepro -C community includedeb nasne-bookworm <パッケージ>.deb
reprepro -C community includedsc nasne-bookworm <パッケージ>.dsc
```

同名・同版で中身が違う `.deb` は拒否されます。作り直すときは版を上げてください。
