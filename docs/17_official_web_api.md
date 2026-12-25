# 17. 公式の Web API(ポート 64210)を、WebUI と同じ手順で呼ぶ

> **層**: 【OFW】 公式ファームの Web API。

公式ファームが動いている nasne は、ポート 64210 で Web API を提供しています(公式のWebUI、nasne ACCESS などが使う)。
公式WebUIの JavaScript(`/var/opt/dtvtuner/nv/00000022/lib/app.js`。公式 rootfs に入っていて、どの nasne でも配信されている)を読んで、呼び方が分かりました。
標準ライブラリだけの小さなクライアントを `scripts/nasne_api.py` に置いてあります。

## 認証

| 種類 | 認証 |
|---|---|
| **GET**(`/status/...`、`/config/...Get`、`/recorded/...`、LED制御 `/config/LEDControl` など) | なし |
| **POST**(`/config/...Set`、`/config/initialize`、`/config/internalHDDInitialize` など) | ヘッダ **`X-DTVToken`** が必要 |

- トークン = `base64( SHA1( PIN + パス + 本文の先頭256文字 ) )`。`Content-Type: application/x-www-form-urlencoded`。
- **PIN は、本体の MAC アドレスの下位3バイト**です。`/status/networkIfInfoGet` の `macAddr`(例 `aa:bb:cc:11:22:33`)からコロンを除いて7文字目以降を取ります
  (APIが返す表記のまま、小文字。例では `112233`)。WebUIは、リモート(別ポート)アクセスのときにこの値を PIN にします。
- トークンが違う、または無いと **HTTP 400**。存在しない API は 404。
- **クライアント登録**: 公式アプリ(nasne HOME)でメディアサーバーの「クライアント登録」を**「手動」**にしていると、**未登録の機器からは GET も含めてすべて HTTP 403**(本文なし)になります(`softwareVersionGet` なども)。`nasne_push.py` も最初の問い合わせで止まるはずです(報告者は、403 のあいだはツールを実行していません)。登録済みの機器の nasne HOME で「自動」に戻すと、すぐに通ったとの報告があります。(Issue #37 の報告)
- **HTTP の状態コード**(WebUI の `app.js` が出す文言から。403 は上の件): 520 = ネットワーク初期化中、521 = 初期化中、522 = 内蔵 HDD の初期化中、523 = アップデート中、524 = チャンネルスキャン中、535 = コピーまたはムーブ中。(Issue #39 の報告)

> ⚠ **`GET /config/completelyInitialize` は呼ばないでください(未試験)。** `webapi` の API 表に GET として載っていて、ハンドラは `boxMngApiFullInitialize`(本体の全初期化)を呼んでいるように見えます(静的解析のみ。呼ぶ前の条件確認があるかは未確認)。WebUI の `app.js` には、使っている箇所が見当たりません。試していませんが、名前のとおりなら GET だけで初期化が走ります。`/config/` の下を手当たり次第に GET で試すのは避けてください。(Issue #39 の報告)

```bash
python3 scripts/nasne_api.py <nasneのIP> get  /status/HDDListGet
python3 scripts/nasne_api.py <nasneのIP> post /config/boxNameSet name=nasne      # PINは自動で取得
```

## LED の制御(`/config/LEDControl`)

`GET /config/LEDControl?powerGreen=a&powerRed=b&record=c&network=d`。各値は **0 = 変更なし、1 = 点灯、2 = 消灯**。
WebUIの「nasneを探す」(複数台の中から本体を見つける機能)は `powerGreen=2, powerRed=1, record=1, network=1`(緑を消し、赤・REC・LAN を点灯)を呼びます。
`nasne_api.py <IP> led` が同じ呼び出しです。(LEDの見た目の確認は、カメラの位置合わせが安定せず、まだ確定できていません。)

## 主な API(WebUI から抽出)

`config/` に、`boxNameSet`、`networkIfInfoSet`、`areaInfoSet`、`channelScanStart/ProgressGet/Cancel`、`currDateSet`、`HDDPowerSavingModeSet`、`NASEnableSet`、`NASNameSet`、
`parentalRatingInfoSet`、`PINVerify`、`DMPRegister/Release`、`remoteRegister/Release`、`updateFileDownload`、`finishSetup`、
**`HDDRegister` / `HDDRelease`**(外付けHDDの登録。本文 `id=1&forceFlag=0`)、**`initialize`**(設定の初期化。本文 `initialize=0`)、
**`internalHDDInitialize`**(内蔵HDDの初期化。本文 `internalHDDInitialize=0`)、`initializeProgressGet`(両方の進捗)など。
`status/` に `HDDListGet`、`HDDInfoGet`、`boxNameGet`、`softwareVersionGet`、`networkIfInfoGet`、`channelListGet`、`BCASInfoGet`、`isFinishSetup`、
`recorded/` に `recordedContentCountGet`、`recordedContentMaxCountGet`(録画の上限 3000)など。

### 追加で分かった API(Issue #39 の報告。公式 v2.60 の実機で 200 を確認したもの)

| API | 返るもの |
|---|---|
| `/status/boxStatusListGet` | 電源・選局・B-CAS・外付け HDD の状態、`tvTimerInfoStatus`(`nowId`・`nextId`)、チャンネル一覧の世代番号 |
| `/status/boxStatusListGet2` | 選局・B-CAS の状態、チャンネル一覧・録画一覧・局ロゴの世代番号 |
| `/status/hardwareVersionGet` | `hardwareVersion` と `productName`(型番) |
| `/status/recNgListGet` | 録画できなかった予約の一覧 |
| `/status/HDDPowerSavingModeGet`・`areaInfoGet`・`currDateGet`・`TOTStatusGet`・`NASInfoGet`・`mobileBitrateInfoGet` | それぞれの設定・状態 |

BS アンテナ給電は `/status/bsPowerSupplyGet` と `/config/bsPowerSupplySet`(docs/08)。

**受信状態**(Start からの一連の流れは未試験): `POST /status/channelPhysicalInfoGetStart` → `GET /status/channelPhysicalInfoGet` → `POST /status/channelPhysicalInfoGetStop` の順で、`antennaLevel`・`BER`・`strength` が返る作りです。引数は `broadcastingType` と、`freqChannelNo` または `tp`。Start を呼ばずに Get だけ呼ぶと 400。Start はチューナーを使うようなので、録画や視聴の無いときに試し、終わったら Stop を呼んでください。

`webapi` には `/test/…` の API 表もありますが、`sysInfoGetFtest()` が 1(工場検査用のモード)のときだけ、通常の表と入れ替わって有効になるようです(静的解析のみ)。

## 内蔵HDDの初期化 API の動作(実機で確認)

空に近い p3(`.hai` と録画DBの雛形だけ。[docs/15](15_p3_structure_and_hai.md))で `POST /config/internalHDDInitialize` を呼ぶと、
公式ファームが **`/disk0/00000015/` の下に 96 個のディレクトリ(`00`〜`95`、権限 `d-wxr----t`)と、各ディレクトリに DB ファイル 2つ(`000000110.dat` 8バイト、`000000111.dat` 51200バイト)を作ります**
(合計194ファイル)。`10000000.dat` / `10000001.dat` は作り直されず、そのまま使われます。
`000000111.dat` の中身は、ディレクトリごとにすべて異なり(先頭がマジック `a17e4d13`、長さ、4バイト、固定の8バイトのあとに暗号化された本体)、ヘッダの4バイトは単純な CRC32 ではありませんでした。暗号の解読は未了です。
(この呼び出しは、`.hai`・ルートの `10000000.dat` が無い p3 では、そもそも公式アプリが起動しないので使えません。)
