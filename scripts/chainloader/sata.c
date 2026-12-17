/* SATA(AHCI)ポーリング読み出し。設計 docs/32 §2 (d)、実装の土台は
 * newkernel/overlay/drivers/ata/ahci_xcode.c(SoC 初期化と間接窓)。
 *
 * - AHCI レジスタは物理 0x1fffd000 の間接窓越し(サイズ long、HOST0)
 * - 窓アクセスの前後は INTERLOCK7 ミューテックス(ID=1)を取る
 * - DMA 先は作業領域のバウンスバッファに固定し、CPU コピーで宛先へ
 *   (物理 0x10000000〜0x1003ffff は DMA で化けるため。docs/32 §1)
 * - 1コマンド最大 255 セクタ(ベンダードライバの制限に合わせる)
 */
#include "soc.h"

#define K1(x)		(((u32)(x) & 0x1fffffffu) | 0xa0000000u)

/* 作業領域レイアウト(物理アドレス固定) */
#define WS_CLB		0x1e2f0000u	/* コマンドリスト(1KB) */
#define WS_FB		0x1e2f0400u	/* 受信 FIS(256B) */
#define WS_CT		0x1e2f1000u	/* コマンドテーブル(16KB) */
#define WS_BOUNCE	0x1e300000u	/* DMA バウンス(256KB) */

/* SoC 側(ahci_xcode.c と同じ値) */
#define SOC_CG1_CLK_STOP0	0x0928
#define  SATACLK_STOP		0x20000000u
#define SOC_CG1_BLK_CLK_STOP0	0x0930
#define  SATA_MCLK_STOP		0x00000400u
#define SOC_INTERLOCK7		0x045c
#define  INTERLOCK_DRV_ID	0x1
#define SOC_SATA_SFT_RESETS	0xd010
#define SOC_SATA_CONTROL	0xd014
#define  SATA0_LOCAL_CLK_GATE	0x00000004u
#define  SATA1_LOCAL_CLK_GATE	0x00040000u
#define SOC_SATA0_PHY_TXRX	0xd03c
#define SOC_SATA1_PHY_TXRX	0xd040
#define SOC_SATA_PHY_MPLL	0xd044
#define  MPLL_SS_EN		0x00000008u
#define SOC_SATA_PHY_ANALOG	0xd048
#define SOC_SATA_PHY_COMMON_STATUS	0xd034	/* E9 副次観測 (§18.3) */
#define HOST_OOB		0xbc

/* 間接窓(物理 0x1fffd000) */
#define WIN_BASE	0xbfffd000u
#define WIN_CTRL	0x00
#define WIN_STATUS	0x04
#define  WIN_BUSY	0x01
#define  WIN_ERR	0x02
#define WIN_WDAT	0x08
#define WIN_RDAT	0x0c
#define  WIN_WRITE	0x80000000u
#define  WIN_SIZE_LONG	0x00200000u
#define  WIN_HOST0	0x00010000u

/* AHCI */
#define AHCI_CAP	0x00
#define  CAP_SSS	0x08000000u
#define AHCI_GHC	0x04
#define  GHC_AE		0x80000000u
#define  GHC_HR		0x00000001u
#define  GHC_IE		0x00000002u	/* 割り込み許可 (E28 で立ててみる) */
#define HOST_PORTS_IMPL	0x0c	/* PI: 実装ポートビットマップ (E7 で書き戻し) */
#define AHCI_IS		0x08	/* IS: グローバル割り込みステータス (E27 で読み+クリア) */
#define P0		0x100	/* ポート0レジスタ基点 */
#define PxCLB		0x00
#define PxCLBU		0x04
#define PxFB		0x08
#define PxFBU		0x0c
#define PxIS		0x10
#define PxIE		0x14
#define PxCMD		0x18
#define  CMD_ST		0x0001u
#define  CMD_SUD	0x0002u
#define  CMD_FRE	0x0010u
#define  CMD_FR		0x4000u
#define  CMD_CR		0x8000u
#define  CMD_ICC_MASK	0xf0000000u
#define  CMD_ICC_ACTIVE	0x10000000u
#define PxTFD		0x20
#define  TFD_BSY	0x80u
#define  TFD_DRQ	0x08u
#define  TFD_ERR	0x01u
#define PxSSTS		0x28
#define PxSCTL		0x2c
#define PxSERR		0x30
#define PxCI		0x38

static volatile u32 *winreg(u32 off)
{
	return (volatile u32 *)(WIN_BASE + off);
}
/* 窓/ミューテックスの無界待ちへのタイムアウト計装。
 * 旧実装は win_wait()/mutex_lock() とも上限なしのスピンで、窓が応答
 * しなければ LED も進まず無言で止まった。超過したら sata_dead を立てて
 * 段階14 のバーストを1回だけ出し、以後このファイルの窓アクセスは
 * 即座に失敗側へ倒す(上位の有界ループが毎回フル待ちを繰り返して
 * 実質無限化するのを防ぐ)。上限値の根拠: 窓トランザクションも
 * インターロック獲得も正常時はマイクロ〜ミリ秒オーダーで終わる。
 * 100万回はその数千倍の余裕で、かつ一度きりのコストとして許容できる。 */
static int sata_dead;

static void sata_timeout(void)
{
	if (!sata_dead) {
		sata_dead = 1;
		xcl_stage_burst(14);	/* 段階14: SATA タイムアウト */
	}
}

static int win_wait(void)
{
	int i;
	for (i = 0; i < 1000000; i++) {
		if (!(*winreg(WIN_STATUS) & WIN_BUSY))
			return 0;
	}
	sata_timeout();
	return -1;
}
static int mutex_lock(void)
{
	int i;
	for (i = 0; i < 1000000; i++) {
		xc_wr(INTERLOCK_DRV_ID << 4, SOC_INTERLOCK7);
		if (((xc_rd(SOC_INTERLOCK7) >> 4) & 0xf) == INTERLOCK_DRV_ID)
			return 0;
	}
	sata_timeout();
	return -1;
}
static void mutex_unlock(void)
{
	if (((xc_rd(SOC_INTERLOCK7) >> 4) & 0xf) == INTERLOCK_DRV_ID) {
		xc_wr(INTERLOCK_DRV_ID << 4, SOC_INTERLOCK7);
		(void)xc_rd(SOC_INTERLOCK7);
	}
}
static u32 ahci_rd(u32 addr)
{
	u32 v = 0;
	if (sata_dead)
		return 0;
	if (mutex_lock() != 0)
		return 0;
	if (win_wait() == 0) {
		*winreg(WIN_CTRL) = (addr & 0xffff) | WIN_SIZE_LONG | WIN_HOST0;
		if (win_wait() == 0 && !(*winreg(WIN_STATUS) & WIN_ERR))
			v = *winreg(WIN_RDAT);
	}
	mutex_unlock();
	return v;
}
static void ahci_wr(u32 addr, u32 val)
{
	if (sata_dead)
		return;
	if (mutex_lock() != 0)
		return;
	win_wait();
	*winreg(WIN_WDAT) = val;
	*winreg(WIN_CTRL) = (addr & 0xffff) | WIN_WRITE | WIN_SIZE_LONG | WIN_HOST0;
	win_wait();
	mutex_unlock();
}

/* xc_sata_hw_init(50MHz)相当 */
static void sata_hw_init(void)
{
	u32 t;
	t = xc_rd(SOC_CG1_CLK_STOP0) & ~SATACLK_STOP;
	xc_wr(t, SOC_CG1_CLK_STOP0);
	t = xc_rd(SOC_CG1_BLK_CLK_STOP0) & ~SATA_MCLK_STOP;
	xc_wr(t, SOC_CG1_BLK_CLK_STOP0);
	xc_wr(xc_rd(XC_CG_RESET_REG) & ~XC_SATA_RESET_MASK, XC_CG_RESET_REG);
	t = xc_rd(SOC_SATA_CONTROL) & ~(SATA0_LOCAL_CLK_GATE | SATA1_LOCAL_CLK_GATE);
	xc_wr(t, SOC_SATA_CONTROL);
	xc_wr(0, SOC_SATA_SFT_RESETS);
	t = xc_rd(SOC_SATA_PHY_MPLL) & ~0x7f6;
	t |= 0x460;	/* 50MHz 用 */
	t &= ~MPLL_SS_EN;
	xc_wr(t, SOC_SATA_PHY_MPLL);
	t = xc_rd(SOC_SATA_PHY_MPLL) & ~0x2000;
	xc_wr(t, SOC_SATA_PHY_MPLL);
	t = xc_rd(SOC_SATA_PHY_MPLL) | 0x1000;
	xc_wr(t, SOC_SATA_PHY_MPLL);
	t = xc_rd(SOC_SATA_PHY_MPLL) & ~0x1000;
	xc_wr(t, SOC_SATA_PHY_MPLL);
	t = xc_rd(SOC_SATA_PHY_ANALOG);
	t &= ~0x1fffff;
	t |= 0x911;
	xc_wr(t, SOC_SATA_PHY_ANALOG);
	xc_wr(0x23354030, SOC_SATA0_PHY_TXRX);
	xc_wr(0x23354030, SOC_SATA1_PHY_TXRX);
	xc_wr(0xff, SOC_SATA_SFT_RESETS);
}

static int wait_tfd_ready(u32 timeout_ms)
{
	u32 waited = 0;
	/* §22 案2: 旧実装は 1 回の待ち xcl_udelay(100) を 1ms と数えて
	 * おり、公称 10 秒が実効約 1.5 秒しかなかった (§21 副次所見)。
	 * 待ちを 1ms に揃えて計数を実時間に合わせる。 */
	while (waited < timeout_ms) {
		u32 tfd = ahci_rd(P0 + PxTFD);
		if (!(tfd & (TFD_BSY | TFD_DRQ)))
			return 0;
		xcl_udelay(1000);
		waited += 1;
	}
	return -1;
}

static int sata_ready;

/* AHCI 有効化 (ahci_enable_ahci 相当): AE を立て、読み戻しで確認する */
static int enable_ahci(void)
{
	int i;
	ahci_wr(AHCI_GHC, ahci_rd(AHCI_GHC) | GHC_AE);
	for (i = 0; i < 10; i++) {
		if (ahci_rd(AHCI_GHC) & GHC_AE)
			return 0;
		xcl_udelay(10000);
	}
	return -1;
}

/* エンジン停止 (ahci_stop_engine 相当): ST を落とし CR=0 を
 * 1ms 間隔/500ms 上限で待つ */
static int stop_engine(void)
{
	int i;
	ahci_wr(P0 + PxCMD, ahci_rd(P0 + PxCMD) & ~CMD_ST);
	for (i = 0; i < 500; i++) {
		if (!(ahci_rd(P0 + PxCMD) & CMD_CR))
			return 0;
		xcl_udelay(1000);
	}
	return -1;
}

/* FIS 受信停止 (ahci_stop_fis_rx 相当): FRE を落とし FR=0 を
 * 10ms 間隔/1000ms 上限で待つ */
static int stop_fis_rx(void)
{
	int i;
	ahci_wr(P0 + PxCMD, ahci_rd(P0 + PxCMD) & ~CMD_FRE);
	for (i = 0; i < 100; i++) {
		if (!(ahci_rd(P0 + PxCMD) & CMD_FR))
			return 0;
		xcl_udelay(10000);
	}
	return -1;
}

/* 失敗時の診断 (§22 案3 の実値表示に、落ちた段のタグを付けたもの。
 * §23.9 #13 の指定で本修正列に組み込んだ) */
static int sata_fail(const char *stage)
{
	xcl_printf("xcloader: sata diag(%s): SSTS=%08x SCTL=%08x SERR=%08x TFD=%08x CMD=%08x GHC=%08x\n",
		   stage,
		   ahci_rd(P0 + PxSSTS), ahci_rd(P0 + PxSCTL),
		   ahci_rd(P0 + PxSERR), ahci_rd(P0 + PxTFD),
		   ahci_rd(P0 + PxCMD), ahci_rd(AHCI_GHC));
	/* E7 副次観測 (§13.5): 失敗確定時点の HOST_OOB を読み、
	 * bit31 (WE) が落ちているかを見る */
	xcl_printf("xcloader: sata: E7 HOST_OOB at fail(%s)=%08x\n",
		   stage, ahci_rd(HOST_OOB));
	return -1;
}

/* E2 (2026-11-16 再開フェーズ4、docs/claude/
 * 2026-11-16-sata-defect-resumption.md §4 E2): CG リセット
 * パルスを単独のヘルパに切り出したもの。パルスの意味論
 * (立てる→落とすの2書き込み) と前後の読み戻し表示 (E3 (i))
 * は E1 と同一 */
static void sata_cg_pulse(void)
{
	u32 cg_before = xc_rd(XC_CG_RESET_REG);

	xc_wr(cg_before | XC_SATA_RESET_MASK, XC_CG_RESET_REG);
	xc_wr(xc_rd(XC_CG_RESET_REG) & ~XC_SATA_RESET_MASK,
	      XC_CG_RESET_REG);
	xcl_printf("xcloader: sata: cg pulse before=%08x after=%08x\n",
		   cg_before, xc_rd(XC_CG_RESET_REG));
}

/* E31(2026-12-07): レジスタの書き込み順序に関する明示的なバリアを挟む
 * ためのヘルパ。xc_rd/xc_wr・ahci_rd/ahci_wr は volatile 参照でコンパイラの
 * 並べ替えは防いでいるが、MIPS74Kc 自体の書き込みバッファ・パイプラインの
 * 完了保証は無い。Linux の writel() は内部で同等のバリアを前提にした
 * アクセサ関数経由だが、ローダーは単純な volatile ストアのみだった */
static inline void xcl_wbarrier(void)
{
	__asm__ __volatile__("sync" ::: "memory");
}

static int sata_init_attempt(void)
{
	int i;
	u32 saved_cap;
	/* E30(2026-12-07): カーネルの実際の順序は、plat_mem_setup() で SATA の
	 * リセットパルス(xcode_pulse_reset、§=本ファイルの sata_cg_pulse と
	 * 同じ assert→deassert)を起動の最初期(xc_sata_hw_init が影も形も
	 * 無い時点)に一度だけ行い、その後カーネル全体の起動(メモリ管理・
	 * ドライバサブシステムの初期化・デバイスプローブの順序決定など)を
	 * 経て、ようやく xc_ahci_probe() → xc_sata_hw_init(50) に辿り着く。
	 * つまり実機では「パルス」と「hw_init」の間に、実時間で数十〜数百ms
	 * 規模の間隔がある。ローダーは従来、E2 以来 hw_init→パルス→hw_init
	 * を数マイクロ秒以内に連続して行っていた(pre-パルスの1回目の
	 * hw_init は E1 の名残で、本質的には不要)。E24(hw_init 直後に1秒
	 * 待つ)では変化が無かったが、それは「パルス後」ではなく「hw_init後」
	 * に待っていたので、今回の仮説とは異なる場所だった。
	 * 今回は、カーネルの構造(パルス→間隔→hw_init 1回)に合わせて並び
	 * 替え、パルス直後に実時間 300ms の待ちを入れる */
	sata_cg_pulse();
	xcl_wbarrier();
	xcl_udelay(300000);
	/* E32(2026-12-07): docs/claude/2026-12-06-stage4-inflate-investigation.md
	 * の訂正節。公式カーネルは SATA パルス(plat_mem_setup、最初期)と
	 * hw_init(xc_ahci_probe、device_initcall)の間に、Ethernet の
	 * plat_eth_init() が CG_RESET_REG(SATA_RESET_MASK と同一の物理
	 * レジスタ)へ ETH0/1_RESET_MASK の R-M-W を実際に挟んでいる
	 * (dmesg でも SynopGMAC の初期化ログが xcode-ahci-host0 の直前に
	 * 出ている)。ローダーは xcl_net_init() で起動最初期に一度だけ
	 * ETH0/1 をパルスしており、「SATAパルス直後・hw_init直前」という
	 * 実機と同じ相対位置では一度も再現していなかった。これを追加する
	 * (xcl_net_eth_reset_pulse() は netconsole が使えなくならないよう
	 * ec_init() の再実行まで含む。net.c 参照)。 */
	xcl_net_eth_reset_pulse();
	xcl_wbarrier();
	xcl_printf("xcloader: sata: E32 eth reset pulse done, net ready=%d\n",
		   xcl_net_ready());
#if XCL_DBGMON_ENABLE
	/* デバッグモニタ(2026-12-07追加): UART/JTAG/C2が全て未実装の
	 * この基板でハードウェアデバッガの代わりに使う、SATAセットアップ
	 * 直前の一時停止点。netconsole越しのUDPコマンドで go するまで
	 * ここで待つ(詳細 dbgmon.c)。E31のリトライで最大3回呼ばれる */
	xcl_dbgmon_run("sata_hw_init直前");
#endif
	sata_hw_init();
	xcl_wbarrier();
	/* HR前のHOST_OOB書き込みは残す: dbgmonでの実機検証(本投資ログ
	 * 「GHC.HR単独発行によるハング」節)で、HOST_OOBが素の値のまま
	 * GHC.HRを発行すると実機がハングし、MCUウォッチドッグでの自動
	 * 電源再投入(約333〜430秒)が必要になることを確認済み。これを
	 * 外すと攻撃面ではなく事故要因になるため、保険として残す。
	 * ベンダー(ahci_vixs.c)は実際には GHC.HR の後(vixs_ahci_set_oob)
	 * に書いているので、E33ではその位置にも同じ書き込みを追加する
	 * (下記)。saved_cap は restore_initial_config 相当で HR 後に
	 * 書き戻すため、HR前にここで保存しておく */
	ahci_wr(HOST_OOB, 0x82060b13);
	ahci_wr(HOST_OOB, 0x82060b13);
	xcl_wbarrier();
	saved_cap = ahci_rd(AHCI_CAP);
	if (enable_ahci() != 0)
		return sata_fail("ae1");
	/* GHC.HR (ahci_reset_controller): 自己クリアを 10ms 間隔/
	 * 1000ms 上限で待つ。HR で GHC・CAP 系・PI・全ポートレジスタと
	 * ホスト内部状態が初期値へ戻る */
	ahci_wr(AHCI_GHC, ahci_rd(AHCI_GHC) | GHC_HR);
	xcl_wbarrier();
	for (i = 0; i < 100; i++) {
		if (!(ahci_rd(AHCI_GHC) & GHC_HR))
			break;
		xcl_udelay(10000);
	}
	if (ahci_rd(AHCI_GHC) & GHC_HR)
		return sata_fail("hr");
	/* E33(2026-12-07、docs/35_sata_coldboot_status.md §6.1): ここから
	 * ahci_vixs.c の実際の呼び出し順序を、待ちを挟まず忠実に再現する。
	 *   vixs_ahci_reset_controller(host) [HR は上で既に発行・完了済み]:
	 *     AE 再有効化 → restore_initial_config (CAP・PI を書き戻す)
	 *   vixs_ahci_set_oob(mmio, 50): HOST_OOB に 0x82060b13 を2回
	 *   vixs_ahci_init_controller(host):
	 *     各ポート vixs_ahci_port_init():
	 *       deinit_port (stop_engine + stop_fis_rx)
	 *       PORT_SCR_ERR 読み+書き戻し(クリア)
	 *       PORT_IRQ_STAT 読み、立っていれば書き戻し(クリア)
	 *       HOST_IRQ_STAT(グローバルIS) に 1<<port_no を書く
	 *     HOST_CTL |= HOST_IRQ_EN (GHC.IE)
	 * E22ラウンド2(docs/claude/2026-11-16-sata-defect-resumption.md
	 * §39.3・§40.2)で、カーネルの真コールド確立はGHC.HR完了から
	 * ポート初期化完了までの短い窓(数百μs)で起きていたと分かって
	 * おり、E7/E26/E27/E28/E29は個別の単一変数実験としては試したが、
	 * ベンダーと同じ相対位置・同じ順序・待ち無しの連続実行では
	 * 一度も試していなかった。*/
	if (!(ahci_rd(AHCI_GHC) & GHC_AE))
		ahci_wr(AHCI_GHC, ahci_rd(AHCI_GHC) | GHC_AE);
	ahci_wr(AHCI_CAP, saved_cap);
	ahci_wr(HOST_PORTS_IMPL, 0x00000001);
	(void)ahci_rd(HOST_PORTS_IMPL);	/* flush */
	xcl_printf("xcloader: sata: E33 restore_cfg CAP=%08x PI=%08x\n",
		   ahci_rd(AHCI_CAP), ahci_rd(HOST_PORTS_IMPL));
	ahci_wr(HOST_OOB, 0x82060b13);
	ahci_wr(HOST_OOB, 0x82060b13);
	xcl_wbarrier();
	xcl_printf("xcloader: sata: E33 set_oob HOST_OOB=%08x SSTS=%08x\n",
		   ahci_rd(HOST_OOB), ahci_rd(P0 + PxSSTS));
	if (stop_engine() != 0 || stop_fis_rx() != 0)
		return sata_fail("deinit");
	ahci_wr(P0 + PxSERR, ahci_rd(P0 + PxSERR));
	{
		u32 is_p = ahci_rd(P0 + PxIS);
		if (is_p)
			ahci_wr(P0 + PxIS, is_p);
	}
	ahci_wr(AHCI_IS, 0x00000001);
	ahci_wr(AHCI_GHC, ahci_rd(AHCI_GHC) | GHC_IE);
	xcl_printf("xcloader: sata: E33 init_controller done SSTS=%08x GHC=%08x\n",
		   ahci_rd(P0 + PxSSTS), ahci_rd(AHCI_GHC));
	xcl_printf("xcloader: sata: host reset ok\n");
	ahci_wr(P0 + PxCLB, WS_CLB);
	ahci_wr(P0 + PxCLBU, 0);
	ahci_wr(P0 + PxFB, WS_FB);
	ahci_wr(P0 + PxFBU, 0);
	ahci_wr(P0 + PxSERR, 0xffffffff);
	ahci_wr(P0 + PxIS, 0xffffffff);
	/* power_up (ahci_power_up): ICC マスクを落とし、CAP.SSS が
	 * あれば SPIN_UP を先に立てて ICC=ACTIVE を書く。コールドでは
	 * ICC の初期値が 0 のため必須 (§23 の差分 D2) */
	{
		u32 cap = ahci_rd(AHCI_CAP);
		u32 cmd = ahci_rd(P0 + PxCMD) & ~CMD_ICC_MASK;
		if (cap & CAP_SSS)
			cmd |= CMD_SUD;
		ahci_wr(P0 + PxCMD, cmd | CMD_ICC_ACTIVE);
		xcl_printf("xcloader: sata: powerup CAP=%08x CMD=%08x\n",
			   cap, ahci_rd(P0 + PxCMD));
	}
	ahci_wr(P0 + PxCMD, ahci_rd(P0 + PxCMD) | CMD_FRE);
	/* hardreset 相当 (ahci_do_hardreset): エンジン停止 → パルス →
	 * resume → debounce の順 */
	if (stop_engine() != 0)
		return sata_fail("stopeng");
	ahci_wr(P0 + PxIS, 0xffffffff);
	ahci_wr(P0 + PxSERR, ahci_rd(P0 + PxSERR));	/* 読み+書き戻しでクリア */
	{
		u32 sctl = ahci_rd(P0 + PxSCTL);
		u32 last_det = 0xffffffffu, stable = 0, elapsed = 0;
		int linked = 0;
		ahci_wr(P0 + PxSCTL, (sctl & 0x0f0) | 0x301);
		xcl_wbarrier();
		xcl_udelay(10000);	/* パルス保持: 規格下限 1ms への余裕策 (§23.9 #10) */
		/* resume 相当 (sata_link_resume): 0x300 を書き、読み戻しの
		 * (値 & 0xf0f) == 0x300 を最大 5 回検証し、各回の後に
		 * 200ms 静置する */
		for (i = 0; i < 5; i++) {
			ahci_wr(P0 + PxSCTL, (sctl & 0x0f0) | 0x300);
			xcl_wbarrier();
			xcl_udelay(200000);
			if ((ahci_rd(P0 + PxSCTL) & 0xf0f) == 0x300)
				break;
		}
		if (i >= 5)
			return sata_fail("resume");
		/* debounce 相当 (sata_link_debounce): 5ms 間隔で SSTS を
		 * 読み、DET==3 が 100ms 連続したらリンク確立。それ以外
		 * の値で安定したまま 2000ms 経過したらデバイスなしで
		 * 打ち切る。全体の安全上限 10 秒 (無界待ちを作らない) */
		for (;;) {
			u32 ssts = ahci_rd(P0 + PxSSTS);
			u32 det = ssts & 0xf;
			if (det != last_det) {
				xcl_printf("xcloader: sata: DET=%u @%ums SSTS=%08x\n",
					   det, elapsed, ssts);
				last_det = det;
				stable = 0;
			} else {
				stable += 5;
			}
			if (det == 3 && stable >= 100) {
				linked = 1;
				break;
			}
			if ((det != 3 && stable >= 2000) || elapsed >= 10000)
				break;
			xcl_udelay(5000);
			elapsed += 5;
		}
		if (!linked)
			return sata_fail("debounce");
	}
	ahci_wr(P0 + PxSERR, ahci_rd(P0 + PxSERR));	/* resume 尾部 (同上) */
	xcl_printf("xcloader: sata: link up SSTS=%08x\n", ahci_rd(P0 + PxSSTS));
	/* TFD 待ちはカーネル (ata_wait_ready) と同じくエンジン停止の
	 * まま行う */
	if (wait_tfd_ready(10000) != 0)
		return sata_fail("tfd");
	/* エンジン開始 (ahci_start_engine) */
	ahci_wr(P0 + PxCMD, ahci_rd(P0 + PxCMD) | CMD_ST);
	/* E7 副次観測 (§13.5): 成功確定時点の HOST_OOB と PI */
	xcl_printf("xcloader: sata: E7 HOST_OOB at success=%08x PI=%08x\n",
		   ahci_rd(HOST_OOB), ahci_rd(HOST_PORTS_IMPL));
	sata_ready = 1;
	return 0;
}

/* E31(2026-12-07): 他社SoC(APM X-Gene の ahci_xgene、TI AM5728、Marvell
 * Armada 3700 comphy)の実例調査で、「DET=1(デバイス検出はされるが
 * PHY通信未確立)で止まる」症状そのものは珍しくなく、共通する対策が
 * 「1回のHR→COMRESET→debounceで諦めず、全体を複数回リトライする」
 * (ahci_xgeneは最大3回)であると分かった。ローダーは従来、debounce
 * タイムアウト1回で即座にBKNLフォールバックへ諦めていた(全体の
 * リトライが無い)。sata_init_attempt() はパルス・hw_init・HR から
 * やり直す自己完結した1回分なので、ここでそれを最大3回まで
 * リトライする構造にする */
int xcl_sata_init(void)
{
	int attempt;

	if (sata_ready)
		return 0;
	for (attempt = 1; attempt <= 3; attempt++) {
		xcl_printf("xcloader: sata: E31 attempt %d/3\n", attempt);
		if (sata_init_attempt() == 0)
			return 0;
		if (sata_dead)
			break;	/* ミューテックスが死んでいる場合はリトライしても無駄 */
		xcl_udelay(300000);	/* 次の試行前に少し間を置く */
	}
	return -1;
}

/* READ DMA EXT を1コマンド分(最大255セクタ)実行し、バウンスへ読む */
static int sata_read_once(u32 lba_lo, u32 lba_hi, u32 count)
{
	volatile u32 *clb = (volatile u32 *)K1(WS_CLB);
	volatile u8 *ct = (volatile u8 *)K1(WS_CT);
	u32 i;
	/* コマンドリスト先頭エントリ */
	clb[0] = 5 | (1 << 16);		/* CFL=5(20B)、PRDTL=1 */
	clb[1] = 0;
	clb[2] = WS_CT;
	clb[3] = 0;
	/* コマンドテーブル: CFIS(0x00〜) + PRDT(0x80〜) */
	for (i = 0; i < 64; i++)
		ct[i] = 0;
	ct[0] = 0x27;			/* Register H2D FIS */
	ct[1] = 0x80;			/* C=1 */
	ct[2] = 0x25;			/* READ DMA EXT */
	ct[3] = 0;
	ct[4] = lba_lo & 0xff;
	ct[5] = (lba_lo >> 8) & 0xff;
	ct[6] = (lba_lo >> 16) & 0xff;
	ct[7] = 0x40;			/* device: LBA モード */
	ct[8] = (lba_lo >> 24) & 0xff;
	ct[9] = lba_hi & 0xff;
	ct[10] = (lba_hi >> 8) & 0xff;
	ct[11] = 0;
	ct[12] = count & 0xff;
	ct[13] = (count >> 8) & 0xff;
	{
		volatile u32 *prdt = (volatile u32 *)K1(WS_CT + 0x80);
		prdt[0] = WS_BOUNCE;
		prdt[1] = 0;
		prdt[2] = 0;
		prdt[3] = (count * 512 - 1);	/* DBC: バイト数-1、IOCなし */
	}
	__asm__ __volatile__("sync" ::: "memory");
	ahci_wr(P0 + PxIS, 0xffffffff);
	ahci_wr(P0 + PxCI, 1);
	/* 完了待ち: CI が落ちるか IS のエラー */
	for (i = 0; i < 10000; i++) {
		u32 is = ahci_rd(P0 + PxIS);
		if (is & 0x40000000u)	/* TFES */
			return -1;
		if (!(ahci_rd(P0 + PxCI) & 1))
			break;
		xcl_udelay(100);
	}
	if (ahci_rd(P0 + PxCI) & 1)
		return -1;	/* タイムアウト */
	if (ahci_rd(P0 + PxTFD) & TFD_ERR)
		return -1;
	return 0;
}

/* 任意セクタ列を物理アドレスへ読む(セクタ=512B)。成功 0 */
int xcl_sata_read(u32 lba_lo, u32 lba_hi, u32 count, u32 dst_phys)
{
	u8 *dst = (u8 *)K1(dst_phys);
	u32 done = 0;
	if (!sata_ready && xcl_sata_init() != 0)
		return -1;
	while (done < count) {
		u32 chunk = count - done;
		u32 cur_lo = lba_lo + done;
		u32 cur_hi = lba_hi + (cur_lo < lba_lo ? 1 : 0);
		const u8 *b;
		u32 j;
		if (chunk > 255)
			chunk = 255;
		if (sata_read_once(cur_lo, cur_hi, chunk) != 0)
			return -1;
		b = (const u8 *)K1(WS_BOUNCE);
		for (j = 0; j < chunk * 512; j++)
			dst[done * 512 + j] = b[j];
		done += chunk;
	}
	return 0;
}

/* デバッグモニタ(dbgmon.c、2026-12-07追加)への薄い出口。ahci_rd/ahci_wr/
 * sata_cg_pulse/sata_hw_init は本ファイル内の static なので、オフセット
 * や挙動の知識を dbgmon.c 側に重複させないよう、ここで最小限のラッパ
 * だけを公開する */
u32 xcl_sata_dbg_rd(u32 addr) { return ahci_rd(addr); }
void xcl_sata_dbg_wr(u32 addr, u32 val) { ahci_wr(addr, val); }
void xcl_sata_dbg_pulse(void) { sata_cg_pulse(); }
void xcl_sata_dbg_hwinit(void) { sata_hw_init(); }
/* ar/aw はSATAクロックが有効になっている(sata_hw_init済み)ことを
 * 前提にした間接窓アクセスで、それより前に呼ぶと win_wait() が
 * ハードウェア応答無しでタイムアウトし、sata_dead(窓を今後ずっと
 * 無効扱いにするラッチ)が立つ。dbgmon での調査中に誤って立てても
 * 本番の試行を汚染しないよう、go で抜けるときに毎回リセットする
 * (調査目的で意図的に立てた場合はこの関数を呼ばなければ残る) */
void xcl_sata_dbg_reset_dead(void) { sata_dead = 0; }
u32 xcl_sata_dbg_ssts(void) { return ahci_rd(P0 + PxSSTS); }
void xcl_sata_dbg_diag(void)
{
	xcl_printf("xcloader: dbgmon: diag SSTS=%08x SCTL=%08x SERR=%08x TFD=%08x CMD=%08x GHC=%08x\n",
		   ahci_rd(P0 + PxSSTS), ahci_rd(P0 + PxSCTL),
		   ahci_rd(P0 + PxSERR), ahci_rd(P0 + PxTFD),
		   ahci_rd(P0 + PxCMD), ahci_rd(AHCI_GHC));
}
