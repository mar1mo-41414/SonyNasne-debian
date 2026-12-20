# 22. 新しいカーネル(Linux 6.12 LTS)+ Debian 12(自分でビルドして SPI に直接書く手順と、カーネルの記録)

> **層**: 【新】 Linux 6.12 + Debian 12。節 6 の SoC の癖は、【固定】に近い情報です。

> **Debian 12 を使うだけなら、この文書の手順は要りません。** 公式ファームの nasne に `debian.dlm` を送る**配布版**があります([docs/28](28_debian12_distribution.md)、[USER_GUIDE](release/USER_GUIDE.md))。配布版では、カーネルは HDD の `sys1` から読むので、下の「KNL スロットの容量」の上限は、カーネル本体には効きません。この文書は、**カーネルを自分でビルドして SPI の KNL スロットへ直接書きたい開発者向けの手順**と、新カーネルの記録(動くもの・SoC の癖・既知の問題)です。

nasne の自作カーネルを、Linux 2.6.29 から **6.12 LTS** に置き換え、Debian 12(bookworm、sysvinit)を動かす手順と、分かったことをまとめます。
調査の経緯と、新カーネルが必要になる理由は [docs/19](19_new_kernel_survey.md)、旧カーネル(2.6.29)の直起動は [docs/05](05_kernel_and_direct_boot.md) です。

> ⚠️ **この文書の手順は、SPI(ブートローダの置き場)を直接書き換えます。失敗すると、CH341A や Raspberry Pi Pico などの外付けの書き込み器で書き戻すまで起動しなくなります。**
> **自分で復旧できる技術と手段(外付けの書き込み器、SPI の書き戻しの知識)がある方だけ、自己責任で試してください。試した結果(動いた・動かなかった、どこで止まったか)を、[Issue](../../../issues/new/choose) で教えてもらえると助かります**(ログの出し方は [AGENTS.md](../AGENTS.md) §10)。
> 4段目ブートの A/B フォールバックは、カーネルが「壊れている(CRC 不一致)」ときだけ働き、**起動はするが固まる**カーネルには効きません。
> 試す場合は、**SPI のバックアップ(全域)と、書き戻しの手段**を、先に用意してください([docs/04](04_hdd_recovery_guide.md)、[docs/16](16_spi_backup_dlm.md))。配布版([docs/28](28_debian12_distribution.md))なら、救援モード(背面の IP Reset ボタン)と `apt` のカーネル巻き戻しがあるので、外付けの書き込み器は要りません。

## 1. 動くもの・動かないもの(作者の実機での確認)

| 項目 | 状態 |
|---|---|
| SPI からの単独起動(cold boot。電源投入から) | ✅ 繰り返し確認 |
| Ethernet(1Gbps)・SATA・XFS/ext4・loop・sshd・apt | ✅ |
| SPI フラッシュ(MTD。`/dev/mtd0`・`mtd1`。読み・消去・書き込み) | ✅(`mtdtool` が旧カーネルと同じように動く) |
| MCU(ウォッチドッグ停止・PWR LED・電源断・再起動・起床タイマ) | ✅(カーネルのドライバ。`reboot` は MCU へ再起動を頼む) |
| **地デジの受信・B-CAS 復号**(`nasne-recpt1`。xcode4drv を 6.12 に移植) | ✅(HTTP 配信・状態ページも) |
| 前面 LED(PWR 緑・異常で赤、REC=チューナー使用中、LAN)、電源ボタン長押しでの停止、`poweroff` と起床タイマ | ✅ |
| BS/CS | 🟡 他の人の報告(6.12 の配布版で、BS の受信と地デジ+BS の同時録画を確認したとの報告。Issue #30)。作者の環境では未検証 |
| EPGStation の予約に合わせた起床(`nasne-waked`)→録画→自動オフ | ✅(予約の約4分前に起床、録画の180秒後に自動オフを、実機で確認) |
| USB ホスト(EHCI+OHCI。USB メモリの ext4/vfat、USB マウス、ホットプラグ) | ✅([§7](#7-usb-ホストehci)) |
| スワップ(`/data/swapfile`)・SysRq | ✅(RAM が約240MBなので、スワップを有効にしている。[§5](#5-knl-スロットの容量)) |

## 2. 試す手順(概要。開発者向け: カーネルを自分でビルドして SPI に直接書く)

前提: Linux のホストに、`gcc-mipsel-linux-gnu`(クロスコンパイラ)、`make`・`gcc`・`flex`・`bison`・`bc`(カーネルのビルド)、`debootstrap`・`qemu-user-static`(rootfs 用)、`python3`、`curl`、`patch`、`unzip`。公式ファームを使った HDD と、**SPI のバックアップ**。

1. **カーネル**(ビルドは数分〜20分):
   ```bash
   newkernel/initramfs/mk_root.sh $PWD/newkernel/initramfs/root_boot boot      # 起動用の小さな init(約4KB。busybox なし)
   INITRAMFS=$PWD/newkernel/initramfs/root_boot newkernel/build.sh              # kernel.org から 6.12 を取得してビルド(成果は newkernel/out/new/)
   ```
   `newkernel/out/new/vmlinux.knl.bin` が、KNL スロットに入れる中身です。ビルドの最後に、gzip 後の大きさと上限(2,621,376)が出ます。余裕は約60KB です(クリーンなビルドで gzip 後 約 2,560,000 バイト)。機能を足すときは、先にこの大きさを確かめてください([§5](#5-knl-スロットの容量)、[docs/23](23_kernel_feature_inventory.md))。
2. **チューナーのドライバ(xcode4drv.ko)**:
   ```bash
   newkernel/xc4drv/build.sh        # GPL ソース(AVDriver7GSP47.zip)を取得・展開し、パッチを当ててビルド → newkernel/out/xcode4drv.ko
   ```
   ファーム(Sony 由来の配列)を含むため、`.ko` は**配布しません**。自分でビルドしてください。
3. **Debian 12 の rootfs**(root が必要):
   ```bash
   sudo scripts/newkernel/build_rootfs12.sh rootfs12                       # debootstrap(mipsel)。SSH の公開鍵を入れる
   sudo scripts/newkernel/make_rootfs12_image.sh rootfs12 root.img 8192    # 8GB の ext4 イメージ(ジャーナルなし)
   ```
   `root.img` を、HDD の p3(XFS)の **`/.nasne-debian12/root.img`** に置きます([docs/15](15_p3_structure_and_hai.md))。起動用の init が、p3 を `/dev/sda3` からマウントして、この `root.img` を loop で `/` にします。
4. **KNL セグメントを作って、SPI のスロット A に書く**(旧カーネルの Debian が動いている nasne で):
   ```bash
   python3 scripts/build_knl.py build <自分のSPIバックアップ.bin> KNL_612.bin --slot KNL --kernel newkernel/out/new/vmlinux.knl.bin
   python3 scripts/build_knl.py verify KNL_612.bin          # 大きさと CRC の自己検証(0x280000 バイトに収まること)
   scp KNL_612.bin root@<nasne>:/tmp/ ; ssh root@<nasne> 'mtdtool flash /dev/mtd0 0x100000 /tmp/KNL_612.bin && mtdtool verify /dev/mtd0 0x100000 /tmp/KNL_612.bin'
   ```
   書き込むのは**スロット A だけ**です(スロット B の出荷時カーネルは、そのまま残る)。電源を入れ直すと、6.12 で起動します。
   配布版や、旧カーネル(2.6.29)が動いていない場合に、6.12 のまま SPI を書くための最小のツール `scripts/tools/nasne_spitool.c`(`/dev/mem` から SoC の SPI を直接叩く。書き込めるのは A スロットだけ)も付けています(ビルド: `mipsel-linux-gnu-gcc -static -O2 -o nasne_spitool nasne_spitool.c`)。
5. **チューナーと常駐サービス**(6.12 の Debian 12 に ssh で入って):
   ```bash
   NASNE_IP=<nasne の IP> scripts/newkernel/install_tv12.sh --now        # xcode4drv.ko・起動時の読み込み・nasne-recpt1 等
   NASNE_IP=<nasne の IP> scripts/newkernel/install_services12.sh --apt  # LED・状態ページ・電源ボタン・電源断と起床・時刻合わせ
   NASNE_IP=<nasne の IP> scripts/newkernel/install_modules12.sh         # カーネルのモジュール(USB・vfat など)
   NASNE_IP=<nasne の IP> scripts/newkernel/setup_swap12.sh 512          # スワップファイル(/data/swapfile。RAM が約240MBなので推奨)
   ```
6. **元に戻す**: スロット A に、元のカーネル(`knl_new.bin` 等。`nasne_setup.py` が作る)を、同じ `mtdtool flash` で書き戻す(6.12 のままでは、`mtdtool` が動く間なら可能)。起動しなくなったら、SPI ライタ(CH341A、Raspberry Pi Pico など)で SPI を書き戻す。

## 3. 作った物

- `newkernel/overlay/`: 6.12 のツリーへ重ねる、nasne(ViXS XCode 4210 "Viper")用のコード。プラットフォーム(`arch/mips/xcode/`)、DT(`nasne.dts`)、`nasne_defconfig`、ドライバ: SATA(`ahci_xcode.c`)、Ethernet(`xcode_gmac.c`)、I2C(`i2c-xcode.c`)、MCU(`nasne_mcu.c`)、SPI(`spi-xcode.c`)。`newkernel/patches/` は、Kconfig・Makefile への小さな差分。
- `newkernel/xc4patches/` と `newkernel/xc4drv/`: xcode4drv の 6.12 向けパッチと、ビルドの道具([§4](#4-xcode4drv-の移植))。
- `scripts/newkernel/`: rootfs の作成(`build_rootfs12.sh`・`make_rootfs12_image.sh`)、実機への導入(`install_tv12.sh`・`install_services12.sh`)、サービス(`debian12/`)。早期コンソール(UDP ブロードキャスト、ポート 6666)の受信側 `netlog.py`。
- 起動ログの見方: UART が無いので、**Ethernet 経由の早期コンソール**(カーネル自身が GMAC を直接叩いて UDP ブロードキャストで出す)を使う。`netlog.py` で受ける。ビルド時に `NASNE_EXTRA_BOOTARGS`(または `local.env`)で、カーネルの引数(固定 IP、netconsole など)を足せる。

## 4. xcode4drv の移植

- GPL ソース(`XC4_AVDriver_Src_20140709`。ドライバのバージョン 6.4.0.15。公式の `.ko` と同じ版で、ファームの配列も同一)に、**5 ファイル 371 行のパッチ**。`newkernel/xc4drv/build.sh` が、zip を展開して、パッチを当てて、公式 `drvbuild/Makefile` と同じ構成(`-DLINUX -DBOXSTER_DRIVER -DBCAS -DXC_SOC_BUILD -DCUST4_BUILD -DXC_FW_BUILD -DXCODE3`)でビルドする(約 20 秒)。
- 直した所: `asm/system.h`・`DECLARE_TASKLET`・`access_ok`・`do_mmap`/`do_munmap`(→`vm_mmap`/`vm_munmap`)・`get_user_pages`・`mmap_sem`・`VM_RESERVED`/`vm_flags`・タイマー(`data` が無くなった)・`pte_offset_map`・`pci_*` の DMA(→ platform_device を作って `dma_*`)など。互換定義は `newkernel/xc4drv/xc_compat.h`。
- **モジュール対応と KNL スロット**: モジュールを使うには `MODULES=y` が要るが、輸出シンボルの表で、gzip 後が約 88KB 増えて KNL スロットに収まらない。**`TRIM_UNUSED_KSYMS`** で、`xcode4drv.ko` が使う約 65 シンボルだけに絞る(`newkernel/xc4drv/ksyms_whitelist.txt`)。
- **I2C ブロック1(チューナー)が応答しない問題**: ファームが基板(チューナー部)の電源を入れる前に、I2C1 の SDA/SCL が Low のため、I2C1 のマスターが「バスビジー」(`I2C1_COMMAND` の bit29)に張り付き、復調 IC が全く ACK しない(戻り値 `0x0e`)。`PPC_SFT_RSTN` の bit0 を一度落として戻すと復帰する。**初期化の最後に、バスビジーならこのソフトリセットを1回行う**処理(`xc_i2c_unwedge`)をパッチに入れた。
- 旧カーネルとの SoC レジスタ全域の差分(`physio` で 4KB ずつ)を取る方法が、切り分けに有効だった。
- **6.12 移植に伴う競合・ハング・UAF 対策**:
  > **層**: 【新】
  - `spin_lock_irqsave` 保持中の `Unmap_Kernel_To_User()`(`vm_munmap`)呼び出しをロック解放後へ移動し、`pci_alloc_consistent` 互換を `GFP_ATOMIC` へ修正した。
  - `txctime.c` で `video_out_ctrl` のタイムアウト検査開始位置を `req_list.next` へ復元し、`WAITQUEUEEVENT` 解放前の `ph2m->pdrv_data` / `pioctl` クリアおよび `pending_strm_dev` 走査・解放時の競合を修正して、負荷時の `0x19191919` Oops(`__wake_up_common`)を解消した。
  - `dma.c` / `dmacamino.c` / `gpio.c` の `HW_MUTEX` 待機ループに 50ms 上限を追加し、`mips.c` に `xc_fw_patch_scc0_fifo`(`XC_SCC0` FIFO 掃き出しと再試行タイムアウト `2000ms -> 400ms`)を導入した。
  - **検証状況**: 検証済みは CECH-ZNR2J 1 台(`Linux 6.12.112`、`cold boot` および `netconsole` 監視下の連続受信・連続局切替)。BS/CS・2 系統同時は検証不可(手元に環境なし)、数時間〜数日の長時間連続稼働は後日検証。

## 5. KNL スロットの容量

KNL スロットは 0x100000〜0x37ffff(約2.5MB)で、4段目ブートが gzip で展開するため、**gzip 後で 2,621,376 バイト以下**にする必要があります。**この上限に効くのは、カーネルに組み込む機能(`=y`)と、モジュール用に残すエクスポートシンボルの表だけ**で、モジュール(`=m`。USB・vfat など)は rootfs の `/lib/modules` に置くので影響しません。

`nasne_defconfig` で外している物: `NET_SELFTESTS`・`ETHTOOL_NETLINK`・`PAGE_POISONING`・`MQ_IOSCHED_KYBER`・`BLK_DEV_BSG`・`DEBUG_FS`・`INET_DIAG`・`KEXEC`・`MARVELL_PHY`(PHY は Realtek で Generic PHY ドライバ)・`COMMON_CLK`・`SUSPEND`・`PTP_1588_CLOCK`・`HWMON`・`PPS`・`FW_LOADER` ほか。入れている物: `MAGIC_SYSRQ`・`SWAP`。**現在の余裕は約 60KB**(クリーンなビルドで gzip 後 約 2,560,000 バイト)。詳しい機能一覧と、足せる機能の費用は [docs/23](23_kernel_feature_inventory.md)。

## 6. SoC・基板の癖(新カーネルで必要だったこと)

- **物理 `0x10000000`〜`0x1003ffff`(256KB)は使わない**(`memblock_reserve`)。ここへ SATA の DMA で書くと、読んだデータが化ける(ベンダーのカーネルでは、イメージ先頭のゼロ埋めで、Linux が使っていなかった領域)。
- **Ethernet の cold 初期化**(`xcode_eth_cold_init`): 電源投入直後は、4段目ブートが Ethernet を触らないので、クロック・PHY のリセット(専用 GPIO3)・ブロックのリセット・`ETH_CTRL_REG` を、ベンダーの `turnon_eth_clk`/`plat_eth_init` と同じ手順で設定する。これが無いと、カーネルは動くがネットワークが沈黙する(旧カーネルの kexec では、先に動いていたカーネルが済ませていたので、気づけなかった)。
- ほかに、割り込みの `IntCtl.VS`、GMAC・AHCI レジスタの間接窓、SATA の SoC 割り込み、PFB(先読みバッファ)の無効化、DMA 後のキャッシュ・フラッシュなど。詳しくはソースのコメント。
- **SPI/MTD**: SPI コントローラは PPC ブロックにあり(ポーリングで足りる)、SPI ピンは NAND と共有で PPC 側もフラッシュを触るので、ハードウェア・ミューテックス(`MIPS_INTERLOCK2`、ID 11)を取り、パッドを SPI 側に向けてから使う。区画は旧カーネルと同じ(`user1`=0〜0xd00000、`user2`=NV)。
- **Ethernet の MMC(統計カウンタ)割り込み**: Synopsys GMAC の MMC は、カウンタが半分(0x80000000)に達すると割り込みを上げ続けます。送信バイトが累計約 2GB(2^31)に達した時点で、共有の IRQ 6 が止まらなくなって**本体全体が固まる**不具合があり、`xg_hw_start()` で MMC の割り込みマスク(`0x10c`・`0x110`・`0x200`)を全部立てて直しました(3.7GB の送信で確認)。**これより前の版では、大量の送信(録画の配信など)で、累計約 2GB で固まります。更新してください。**
- **再起動・電源断**: MCU へのコマンド(`[0x04,0x02]` 再起動、`[0x02,0x01]` 電源断、起床タイマ `[0x02,0x02,u32]`)。6.12 には再起動の処理が無く、`reboot` が止まるので、MCU ドライバに `SYS_OFF_MODE_RESTART` を足した。
- **2GiB を超える loop の裏ファイル**: 起動用の `init` が `root.img` を開くとき、**`O_LARGEFILE` が必要**(32bit では、これが無いと 2GiB 以降への書き込みが失敗する)。
- **MCU の操作はカーネル(sysfs)に一本化**: `/sys/bus/i2c/devices/0-0010/{status,raw,display_code}`。xcode4drv の I2C と、カーネルの I2C ドライバが、同じハードウェアを取り合わないため。既存のサービスが呼ぶ `mcui2c` は、sysfs を使う互換版(`scripts/newkernel/debian12/mcui2c`)に差し替える。

## 7. USB ホスト(EHCI)

背面の USB ポートを使えます(ベンダーの 2.6.29 の `ehci-xcode` 相当を、6.12 の EHCI ドライバへ載せ替え)。USB メモリ(MBR/FAT32)が高速(480Mbps)で認識され、`dd` の読み出し・書き込みが正しいことを確認しています。

- **レジスタは間接アクセス**: EHCI/OHCI のレジスタは直接マップされず、SoC の窓(オフセット 0x2000〜0x2014)経由。`newkernel/overlay/arch/mips/xcode/usb.c` の `xcode_sduh_readl/writel`、パッチ `0012-usb-ehci-xcode.patch` が `ehci.h` のレジスタ読み書きを差し替えます。
- **ドライバ** `newkernel/overlay/drivers/usb/host/ehci-xcode.c`(モジュール `ehci-xcode`): VBUS の GPIO、クロック、リセット、PHY のクロック(内部 PLL・48MHz)、割り込み(IP6 共有)の順に初期化します。
- カーネルの KNL スロットに余白が無いので、`USB`・`USB_EHCI_HCD`・`USB_EHCI_XCODE`・`USB_STORAGE` は**モジュール**です(`install_modules12.sh` で入れ、`modprobe`/自動読み込み)。
- **OHCI(コンパニオン)**: low/full-speed の機器(キーボード・マウス・USB 1.1 のハブ)は、EHCI がポートを OHCI へ渡して扱います。`newkernel/overlay/drivers/usb/host/ohci-xcode.c`(モジュール `ohci-xcode`)とパッチ `0013-usb-ohci-xcode.patch`。OHCI のレジスタも間接アクセス(別のアドレスレジスタ)で、電源・クロック・PHY の初期化は EHCI と共有します。USB マウス(full-speed)が OHCI 側で認識され、割り込み転送(マウスのレポート)が約 2400 回、エラーなしで通ることを確認しました(HID ドライバは入れていません)。
- **USB メモリのマウントと書き込み**: FAT はモジュール(`vfat`、`nls_*`)です(`modprobe vfat; mount -t vfat -o noatime /dev/sdb1 /mnt/usb`)。FAT のモジュールを足すとカーネルのエクスポートシンボル表が増えて KNL スロットに収まらなくなるので、使っていない PTP を切りました。32GB の USB メモリ(FAT32、high-speed)で、1GiB のファイルのコピーと、500 個の小ファイル・長い日本語のファイル名の書き込みを、再マウントしても一致することを確認しました。速度の目安は、書き込み約 12MB/s、読み出し約 21MB/s です。ext4 で作り直した USB メモリ(組み込み済みなのでモジュール不要)でも、1GiB・小ファイル 1000 個・長い日本語名・`fsync` 付きの追記・`O_DIRECT` の書き込みと、`umount` 後の `e2fsck` まで、問題ありませんでした。
- **ホットプラグ**: 延長ケーブルで USB メモリを26回抜き差ししても、毎回列挙・切断が検出され、列挙の失敗やハングはありませんでした。読み出し中・書き込み中に抜いても、I/O エラーで終わるだけでシステムは動き続け、再挿入すると ext4 のジャーナルが再生されて `e2fsck` がクリーンになりました。
- **未対応**: 過電流の検出(ベンダーのドライバにもなく、基板で過電流の信号がどのピンに来ているか不明)、`fsck.vfat`。

## 8. 既知の問題・制限

- 4段目ブートの A/B 切り替えに使う、SoC の「システム情報ページ」の `+6` は、**起動のたびに作り直され**、soft reset をまたいで残らない。**カーネル自身が「次は B で」と指示して戻る**ことはできない(CRC 不一致のときだけ B)。
- 6.12 から 6.12 への `kexec` は、kexec-tools の mips 版が配置できず、使えない(旧カーネルから 6.12 へは、開発用の `kexec` で起動できた)。
- RTC が無いので、起動直後の時計は、`fake-hwclock` が戻した「電源を切った時点」の時刻。ネットワークが上がった時点で NTP で合わせる(`ntpdig -S -4`。カーネルに IPv6 が無いので `-4`)。**`ntpdig -S` が同時に2つ走ると、どちらも同じずれを測って2回進める**(電源を切っていた分だけ時計が進む)ので、`flock` で1つずつ走らせる(`scripts/newkernel/debian12/if-up-nasne-time`)。時計が狂うと、`nasne-waked` の起こす時刻もずれる。
- Debian 12 の mipsel は、セキュリティ更新の対象外です(docs/19)。
- **Issue #34**: 地デジの連続受信中に、約 3.5 分おきに映像・音声が約 800 KB 壊れる(CC エラーは出ない)不具合があり、原因は `i2c-xcode.c` が ARC 側の B-CAS(SCC0)の送信完了フラグまで消していたことでした(報告者のパッチを取り込み済み)。**§9 の 4 時間の試験は、CC・TEI・同期だけを見る方法だったので、これを検出できていません。**修正の確認と、開始コードの間隔で破損を検出する検査は [docs/10](10_status_and_limits.md)、`scripts/verify/soak_ts_monitor.py` です。
- ウォッチドッグを止めるのはカーネルの MCU ドライバなので、そのドライバが起動しないと、約333秒でリセットが繰り返される。
- 電源ボタンは**背面**にあり、長押しは**約4秒(3秒以上5秒未満)**で反応する。
- D キャッシュにエイリアスがあるため(64KB・4-way)、**共有マップ(`MAP_SHARED` の匿名メモリやファイル)のページを `O_DIRECT` の DMA 先にすると、古い内容が見える**ことがあります(MIPS 一般の制限)。通常の `malloc`・`MAP_PRIVATE` のバッファは正常です。

## 9. 連続録画の安定性(地デジ1本、4時間。2026-10-27、作者の1台)

> **注(2026-12)**: この試験は、CC エラー・TEI・同期喪失・PCR を見る方法でした。のちに、**映像・音声が約 800 KB 壊れても CC エラーは出ない**不具合(Issue #34。§8)が分かり、この試験では検出できていなかったことになります。「映像・音声に欠落なし」は、PCR と CC の範囲での結果として読んでください。

6.12 + Debian 12 で、**地デジ1チャンネルを、間を空けずに 1 時間 → 1 時間 → 2 時間(計 4 時間)**録画して、TS の品質と nasne の状態を確認しました(**地デジ2本の同時受信は、地デジ用チューナーが 1 つなのでできません**。同時にできるのは「地デジ 1 + BS/CS 1」まで)。

**方法**(`scripts/recording_soak/`): PC から nasne の HTTP(`/tuner/<ch>?sid=0x…`)へ接続して録画。1 本目と 3 本目はクライアント側で切断、2 本目は `sec=3600` でサーバ側が終了(切断の経路とサーバ終了の経路の両方)。切り替えは、終了の直後に次を開く(50ms 間隔で再試行)。`tsq.py` は大きな TS 用のストリーム解析(CC・重複・TEI・スクランブル・同期喪失・PCR の連続性・ビットレート)、`run4h.py` は録画と負荷と監視、`rt_mon.sh` は nasne 上の監視です。番組表を取りに来るソフト(Mirakurun など)が同じチューナーを取り合うと、切り替えで最大 1 分の空きができるので、**テスト中は止めました**。

**かけた負荷**(日常で起き得る範囲): nasne 内で 200MB の書き込み(fsync)+読み出し+削除を 5 分ごと(46 回)、ssh の 50MB `scp` を 10 分ごと(23 回)、`/status?detail` を 5 秒ごと、状態ページ(8302)を 10 秒ごと、`smartctl` を 5 分ごと、load・メモリ・D 状態・eth0・dmesg の異常語を 1 分ごと。

**結果**:

| | 録画量 | 長さ(PCR / 実時間) | CC エラー | TEI | スクランブル | 同期喪失 | PCR 不連続 | 前の終了からの空き |
|---|---|---|---|---|---|---|---|---|
| 1 本目(1 時間、クライアント切断) | 7,023,969,708 B | 3597.3 / 3598.9 秒 | 2 | 0 | 0 | 0 | 0 | — |
| 2 本目(1 時間、`sec` で終了) | 7,446,431,652 B | 3598.5 / 3600.9 秒 | 1 | 0 | 0 | 0 | 0 | 1.68 秒 |
| 3 本目(2 時間、クライアント切断) | 13,425,181,896 B | 7197.0 / 7199.0 秒 | 1 | 0 | 0 | 0 | 0 | 1.64 秒 |

合計 27.9GB(平均 約 15.6Mbps)。PCR の最大間隔は全セグメントで 30.9ms で、**映像・音声に欠落はありません**。

- **CC エラー 4 件の内訳**: ①**3 本とも、録画の最初の 0.1〜0.2 秒に、EIT(PID 0x12)が 7〜10 パケット抜ける**(毎回出る起動時の現象。映像・音声には影響しない)。②1 本目の約 56 分後に、**データ放送(PID 0x160)で 1 件**。他の PID と PCR は正常で、以降の 3 時間は再発なし。nasne 側か放送側かは未判別です。
- **nasne の状態**: カーネルログの異常語(`Mips Failed`・Oops・BUG・hung・I/O error)は 0 件。load 平均 1.31(最大 1.95)、メモリ空き最小 161MB、D 状態は負荷(`dd`・`smartctl`)の最中だけ一時的。eth0 のエラー・ドロップは増えず、SMART も前後で変化なし。`/status` の応答は中央値 3.3ms(最大 50ms)、失敗・タイムアウトは 0。
- **このテストの限界**: ①**番組表の巡回(同じチューナーへの繰り返しの要求と 503 の応答)が録画中に加わる条件は未確認**(巡回するソフトを止めたため。ツールの不具合で、巡回を模した負荷も 4 時間とも動いていなかった)。②1 台・1 チャンネル・1 サービス。③クライアントは `curl` だけ(Mirakurun/EPGStation 経由ではない)。④BS/CS は未確認。

**まとめ**: 地デジ 1 本の 4 時間連続録画で、映像・音声・PCR に欠落なし、TEI・スクランブル・同期喪失は 0。EIT の起動時の欠落(毎回)と、データ放送の CC 1 件が残る。**数日規模の連続録画は、これから**です。同時受信(地デジ+BS/CS)そのものは報告者の環境で確認済みですが([docs/11](11_tv_streaming.md))、この 6.12 の試験に、番組表の巡回が録画中に加わる条件と、衛星を含む同時受信を組み合わせた確認は、作者の環境に衛星の信号が無いため、まだできていません。

