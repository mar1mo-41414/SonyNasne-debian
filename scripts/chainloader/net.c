/* ローダーの Ethernet(GMAC)ドライバと UDP コンソール。
 *
 * 骨格は S1/S2 の実績版(earlycon.c / setup.c の xcode_eth_cold_init 移植、
 * TX のみ)で、フェーズ1 で次を追加した:
 *  - TX/RX ともリングディスクリプタ化(xcode_gmac.c と同じ enhanced 配置、
 *    リングモード: BUS_MODE は DSL=0)
 *  - RX ポーリング受信(フレーム長は RDES0 の FL。FCS 4バイト込み)
 *  - 任意フレームのユニキャスト送信(netboot.c の ARP/DHCP/TFTP 用)
 * コンソール(UDP 6666 ブロードキャスト)は従来どおりこの送信路を使う。
 */
#include <stdarg.h>
#include "soc.h"
#include "../../newkernel/overlay/arch/mips/include/asm/mach-xcode/xcode-gmac.h"

#define EC_PORT_BASE	XG_ETH0_BASE
#define EC_UDP_PORT	6666
#define EC_PAYLOAD_MAX	1000
#define PA(x)		(((u32)(x)) & 0x1fffffffu)
#define K1(x)		(PA(x) | 0xa0000000u)

static u8 ec_mac[6] = { 0x02, 0x58, 0x43, 0x4f, 0x44, 0x45 };
static int ec_ready;
static u32 ec_ipid;
static char line[1024];
static u32 line_len;

/* ---- リング(TX 4 / RX 16。ドライバ実績に合わせ RX バッファは 1536) ---- */
#define TXN 4
#define RXN 16
#define RXSZ 1536
static struct xg_desc tx_ring[TXN] __attribute__((aligned(32)));
static struct xg_desc rx_ring[RXN] __attribute__((aligned(32)));
static u8 tx_bufs[TXN][1600] __attribute__((aligned(32)));
static u8 rx_bufs[RXN][RXSZ] __attribute__((aligned(32)));
static int tx_next, rx_next;

void xcl_udelay(u32 us)
{
	u32 t0 = MFC0(9, 0);
	while ((u32)(MFC0(9, 0) - t0) < us * 256)	/* CP0 count は約 256MHz */
		;
}
void xcl_mdelay(u32 ms) { while (ms--) xcl_udelay(1000); }

void xcl_led(u32 mask)
{
	u32 v = xc_rd(XC_GPIO_PORT10_OUT);
	xc_wr(xc_rd(XC_GPIO_PORT10_EN) | XC_LED_A | XC_LED_B, XC_GPIO_PORT10_EN);
	xc_wr((v & ~(XC_LED_A | XC_LED_B)) | (mask & (XC_LED_A | XC_LED_B)), XC_GPIO_PORT10_OUT);
	__asm__ __volatile__("sync" ::: "memory");
}

/* ---- 段階マーカー(LED 計装) ----
 * コンソールは ec_ready が立つまで全て無言で捨てられるため、停止段の
 * 切り分けは LED だけで行えるようにする。段階 1/2 は start.S の生書き。
 * ここでは段階 3 以降を扱う:
 *   xcl_stage(n)      境界表示(B 点灯のまま A を n 回点滅)を行い、
 *                     段階 n の定常パターンに移る
 *   xcl_stage_burst(n) 失敗事象(タイムアウト等)の表示だけを行い、
 *                     定常パターンは現在段階のものへ戻す
 *   xcl_stage_halt(n)  終端停止。B 点灯+A の n 回点滅+長消灯を繰り返す
 * 段階番号と定常パターンの対応表は
 * docs/claude/2026-11-13-debian-dlm-s0-marker-build.md が正。 */
static u32 stage_cur;

static u32 stage_led_pattern(u32 n)
{
	switch (n) {
	case 3: return XC_LED_A | XC_LED_B;	/* main 到達 */
	case 4: return XC_LED_A;		/* net 初期化の開始 */
	case 5: return XC_LED_B;		/* cold 初期化済み、ec_init 中 */
	case 6: return XC_LED_A | XC_LED_B;	/* リンク確立 */
	case 7: return XC_LED_B;		/* ネット経路: 設定/DHCP/ARP 中 */
	case 8: return XC_LED_A;		/* ネット経路: TFTP 取得中 */
	case 9: return XC_LED_B;		/* HDD 経路: SATA 初期化中 */
	case 10: return XC_LED_A;		/* HDD 経路: ext3 読み出し中 */
	case 11: return XC_LED_A | XC_LED_B;	/* カーネル配置済み、跳躍直前 */
	case 12: return XC_LED_B;		/* 全経路失敗、BKNL 試行中 */
	default: return 0;
	}
}

static void stage_blink(u32 n)
{
	u32 i;
	xcl_led(XC_LED_B);
	xcl_mdelay(300);
	for (i = 0; i < n; i++) {
		xcl_led(XC_LED_A | XC_LED_B);
		xcl_mdelay(150);
		xcl_led(XC_LED_B);
		xcl_mdelay(150);
	}
	xcl_mdelay(300);
}

void xcl_stage_ex(u32 n, u32 steady)
{
	stage_cur = n;
	stage_blink(n);
	xcl_led(steady);
}

void xcl_stage(u32 n)
{
	xcl_stage_ex(n, stage_led_pattern(n));
}

void xcl_stage_burst(u32 n)
{
	stage_blink(n);
	stage_blink(n);
	xcl_led(stage_led_pattern(stage_cur));
}

void xcl_stage_halt(u32 n)
{
	stage_cur = n;
	for (;;) {
		stage_blink(n);
		xcl_led(0);
		xcl_mdelay(900);
	}
}

/* ---- 観測専用トグル計装 (§16 で追加。観測専用であり恒常計装ではない。
 * 本番 dlm 向けビルドの前に取り除くこと) ----
 * xcl_mark(n): stage_blink と同じ型 (B 点灯基底 + A を n 回点滅) を1回だけ
 * 行い、現在段階の定常パターンへ復帰する到達マーカー。番号は段階境界表示
 * (3–13) と burst 15 に衝突しないよう割り当てる。対応表は記録 §16。 */
void xcl_mark(u32 n)
{
	stage_blink(n);
	xcl_led(stage_led_pattern(stage_cur));
}

/* 送信1回の成否表示 (観測専用、§16): 現在段階の定常で A だけを反転させる
 * トグルを kind 回繰り返す (A 点灯中の定常でも変化が読める)。
 *   kind=1: 送信成功 / kind=2: 待ち1 (記述子が空かない) で失敗 /
 *   kind=3: 待ち2 (DMA が送信を完了しない) で失敗
 * (保持は §16 の 200ms。§18 で診断用に 500ms へ長時間化し §19 で 200ms
 * へ復帰、§20 で 2ms へ短縮した。約1.1万ブロックの TFTP 転送では ACK の
 * 送信毎に 400ms かかると総計約75分になり観測窓 (480秒) に収まらない
 * ため。kind の目視分離は §16 の切り分けで目的を達しており、§20 では
 * 用いない。到達マーカー (xcl_mark) は不変) */
static void xcl_send_flash(u32 kind)
{
	u32 steady = stage_led_pattern(stage_cur);
	u32 i;
	for (i = 0; i < kind; i++) {
		xcl_led(steady ^ XC_LED_A);
		xcl_mdelay(2);
		xcl_led(steady);
		xcl_mdelay(2);
	}
}

static u32 ec_w(u32 off) { return xc_rd(EC_PORT_BASE + off); }

static int ec_wait_idle(void)
{
	int n = 100000;
	while ((ec_w(XG_WRAP_STATUS) & XG_STATUS_BUSY) && --n)
		;
	return n > 0;
}
u32 xcl_csr_rd(u32 addr)
{
	ec_wait_idle();
	xc_wr(addr, EC_PORT_BASE + XG_WRAP_CSR_CTRL);
	ec_wait_idle();
	return ec_w(XG_WRAP_RDAT);
}
void xcl_csr_wr(u32 addr, u32 val)
{
	ec_wait_idle();
	xc_wr(val, EC_PORT_BASE + XG_WRAP_WDAT);
	xc_wr(addr | XG_CSR_WRITE, EC_PORT_BASE + XG_WRAP_CSR_CTRL);
}
static int ec_mdio_rd(int reg)
{
	int n = 10000;
	xcl_csr_wr(XG_MAC_GMII_ADDR, (XG_PHY_ADDR << 11) | (reg << 6) | XG_GMII_CLK_100_150 | XG_GMII_BUSY);
	while ((xcl_csr_rd(XG_MAC_GMII_ADDR) & XG_GMII_BUSY) && --n)
		xcl_udelay(10);
	if (!n)
		return -1;
	return xcl_csr_rd(XG_MAC_GMII_DATA) & 0xffff;
}

static void pulse_reset(u32 mask)
{
	u32 v = xc_rd(XC_CG_RESET_REG);
	xc_wr(v | mask, XC_CG_RESET_REG);
	xc_wr(xc_rd(XC_CG_RESET_REG) & ~mask, XC_CG_RESET_REG);
}

/* Ethernet の cold 初期化(setup.c の xcode_eth_cold_init と同じ。ベンダーの turnon_eth_clk / plat_eth_init) */
static void eth_cold_init(void)
{
	u32 boardid = xc_rd(XC_CG_DUMMY_REG) & 0xffff, v;
	unsigned int tries = 0;

	xc_wr(XC_LOWPOWER_ETH_ID, XC_LOWPOWER_HW_MUTEX);
	while (((xc_rd(XC_LOWPOWER_HW_MUTEX) & 0x0f) != XC_LOWPOWER_ETH_ID) && tries++ < 1000) {
		xcl_mdelay(1);
		xc_wr(XC_LOWPOWER_ETH_ID, XC_LOWPOWER_HW_MUTEX);
	}
	xc_wr(xc_rd(XC_CG_CLK_STOP0) & ~XC_ETHR125CLK_STOP_M, XC_CG_CLK_STOP0);
	xc_wr(xc_rd(XC_CG_CLK_STOP0) | XC_ETHR0CLK_STOP_M, XC_CG_CLK_STOP0);
	xc_wr(xc_rd(XC_CG_BLK_CLK_STOP0) & ~XC_ETH0_MCLK_STOP_M, XC_CG_BLK_CLK_STOP0);
	xc_wr(xc_rd(XC_CG_BLK_CLK_STOP0) & ~XC_ETH0_SCLK_STOP_M, XC_CG_BLK_CLK_STOP0);
	xc_wr(xc_rd(XC_CG_CLK_STOP0) | XC_ETHR1CLK_STOP_M, XC_CG_CLK_STOP0);
	xc_wr(xc_rd(XC_CG_BLK_CLK_STOP0) & ~XC_ETH1_MCLK_STOP_M, XC_CG_BLK_CLK_STOP0);
	xc_wr(xc_rd(XC_CG_BLK_CLK_STOP0) & ~XC_ETH1_SCLK_STOP_M, XC_CG_BLK_CLK_STOP0);
	if ((xc_rd(XC_LOWPOWER_HW_MUTEX) & 0x0f) == XC_LOWPOWER_ETH_ID)
		xc_wr(XC_LOWPOWER_ETH_ID, XC_LOWPOWER_HW_MUTEX);

	if (!(xc_rd(XC_ETH_CTRL_REG) & XC_ETH_CTRL_RESETN)) {
		/* Ethernet がリセットされていない(cold)ので、PHY を専用 GPIO3 でリセットする */
		xc_wr(xc_rd(XC_GPIO_DEDICATED_OUTEN) | XC_GPIO_DEDICATED3, XC_GPIO_DEDICATED_OUTEN);
		xc_wr(xc_rd(XC_GPIO_DEDICATED_OUT) & ~XC_GPIO_DEDICATED3, XC_GPIO_DEDICATED_OUT);
		xcl_mdelay(100);
		xc_wr(xc_rd(XC_GPIO_DEDICATED_OUT) | XC_GPIO_DEDICATED3, XC_GPIO_DEDICATED_OUT);
	}
	xc_wr(xc_rd(XC_GPIO_B_CTRL) & ~XC_GPIO_MODE_SEL, XC_GPIO_B_CTRL);
	xc_wr(xc_rd(XC_GPIO_A_CTRL) & ~XC_GPIO_MODE_SEL, XC_GPIO_A_CTRL);
	pulse_reset(XC_ETH0_RESET_MASK);
	pulse_reset(XC_ETH1_RESET_MASK);
	v = XC_ETH_TX_NEGEDGE | XC_ETH_CTRL_RESETN;
	if (boardid < 0x1103 || boardid > 0x1106)
		v |= XC_ETH_GTXCLK_SOURCE;
	xc_wr(v, XC_ETH_CTRL_REG);
	xc_wr(v, XC_ETH_CTRL_REG1);
}

static u16 ip_csum(const u8 *p, int len)
{
	u32 sum = 0;
	int i;
	for (i = 0; i + 1 < len; i += 2)
		sum += (p[i] << 8) | p[i + 1];
	while (sum >> 16)
		sum = (sum & 0xffff) + (sum >> 16);
	return ~sum;
}

static void mcpy(void *d, const void *s, u32 n) { u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; }
static void mset(void *d, int c, u32 n) { u8 *a = d; while (n--) *a++ = c; }

static int ec_init(void)
{
	int i, spec = 0;
	u32 hi, lo, cfg;
	volatile struct xg_desc *d;

	hi = xcl_csr_rd(XG_MAC_ADDR0_HI);
	lo = xcl_csr_rd(XG_MAC_ADDR0_LO);
	if ((lo | (hi & 0xffff)) && (lo | (hi & 0xffff)) != 0xffffffff) {
		ec_mac[0] = lo; ec_mac[1] = lo >> 8; ec_mac[2] = lo >> 16; ec_mac[3] = lo >> 24;
		ec_mac[4] = hi; ec_mac[5] = hi >> 8;
	}
	xcl_csr_wr(XG_DMA_BUS_MODE, XG_BUS_SWR);
	for (i = 0; i < 1000 && (xcl_csr_rd(XG_DMA_BUS_MODE) & XG_BUS_SWR); i++)
		xcl_udelay(100);
	for (i = 0; i < 300; i++) {
		spec = ec_mdio_rd(XG_PHY_SPEC_STATUS);
		if (spec >= 0 && (spec & 0x0400))
			break;
		xcl_mdelay(10);
	}
	if (spec < 0 || !(spec & 0x0400))
		return 0;
	cfg = XG_CFG_IFG_88 | XG_CFG_DO | XG_CFG_TE | XG_CFG_RE;
	if (spec & 0x2000)
		cfg |= XG_CFG_DM;
	switch ((spec >> 14) & 3) {
	case 0: cfg |= XG_CFG_PS; break;
	case 1: cfg |= XG_CFG_PS | XG_CFG_FES; break;
	default: break;
	}
	xcl_csr_wr(XG_MAC_ADDR0_HI, (ec_mac[5] << 8) | ec_mac[4]);
	xcl_csr_wr(XG_MAC_ADDR0_LO, (ec_mac[3] << 24) | (ec_mac[2] << 16) | (ec_mac[1] << 8) | ec_mac[0]);
	xcl_csr_wr(XG_MAC_CONFIG, cfg);
	xcl_csr_wr(XG_MAC_FRAME_FILTER, 0);	/* 既定: 自分宛ユニキャスト+ブロードキャスト */
	xcl_csr_wr(XG_MAC_INT_MASK, 0xffffffff);
	xcl_csr_wr(XG_MMC_RX_INTR_MASK, 0xffffffff);
	xcl_csr_wr(XG_MMC_TX_INTR_MASK, 0xffffffff);
	xcl_csr_wr(XG_MMC_RX_IPC_INTR_MASK, 0xffffffff);
	xcl_csr_wr(XG_DMA_STATUS, 0xffffffff);
	xcl_csr_wr(XG_DMA_INT_EN, 0);
	/* リング組み立て(KSEG1 経由で書く: DMA と CPU キャッシュの不整合を避ける) */
	for (i = 0; i < TXN; i++) {
		d = (volatile struct xg_desc *)K1(&tx_ring[i]);
		d->buf1 = PA(tx_bufs[i]);
		d->buf2 = 0;
		d->ctrl = 0;
		d->status = (i == TXN - 1) ? XG_TDES0_TER : 0;
	}
	for (i = 0; i < RXN; i++) {
		d = (volatile struct xg_desc *)K1(&rx_ring[i]);
		d->buf1 = PA(rx_bufs[i]);
		d->buf2 = 0;
		d->ctrl = RXSZ | (i == RXN - 1 ? XG_RDES1_RER : 0);
		d->status = XG_RDES0_OWN;
	}
	tx_next = rx_next = 0;
	xcl_csr_wr(XG_DMA_BUS_MODE, XG_BUS_FB | XG_BUS_PBL8);	/* リングモード(DSL=0) */
	xcl_csr_wr(XG_DMA_RX_BASE, PA(rx_ring));
	xcl_csr_wr(XG_DMA_TX_BASE, PA(tx_ring));
	xcl_csr_wr(XG_DMA_OP_MODE, XG_OP_SF | XG_OP_OSF | XG_OP_ST | XG_OP_SR);
	xcl_csr_wr(XG_DMA_RX_POLL, 1);
	return 1;
}

/* 1フレーム送信(同期: 完了まで待つ)。成功 0 */
int xcl_net_send_frame(const u8 *frame, u32 len)
{
	volatile struct xg_desc *d;
	u8 *buf;
	int n;

	if (!ec_ready || len > 1600)
		return -1;
	d = (volatile struct xg_desc *)K1(&tx_ring[tx_next]);
	for (n = 0; n < 20000 && (d->status & XG_TDES0_OWN); n++)
		xcl_udelay(5);
	if (d->status & XG_TDES0_OWN) {
		xcl_send_flash(2);	/* 観測専用 (§16): 待ち1で失敗 */
		return -1;
	}
	buf = (u8 *)K1(tx_bufs[tx_next]);
	mcpy(buf, frame, len);
	if (len < 60) {
		mset(buf + len, 0, 60 - len);
		len = 60;
	}
	d->buf1 = PA(tx_bufs[tx_next]);
	d->ctrl = len;
	d->status = XG_TDES0_OWN | XG_TDES0_LS | XG_TDES0_FS |
		    (tx_next == TXN - 1 ? XG_TDES0_TER : 0);
	__asm__ __volatile__("sync" ::: "memory");
	xcl_csr_wr(XG_DMA_TX_POLL, 1);
	for (n = 0; n < 20000 && (d->status & XG_TDES0_OWN); n++)
		xcl_udelay(5);
	{
		int ok = !(d->status & XG_TDES0_OWN);
		tx_next = (tx_next + 1) % TXN;
		/* 観測専用 (§16): 成功=1回 / 待ち2で失敗=3回 */
		xcl_send_flash(ok ? 1 : 3);
		return ok ? 0 : -1;
	}
}

/* ---- ARP responder (§20) ----
 * 応答対象の自 IP は、netboot が設定確定時に登録する (0 = 無効)。
 * 応答は受信プリミティブの中で、フレームを取り出した直後に行う。
 * §19 の失敗の是正: 応答コード自体はフェーズ1 から recv_classify
 * (netboot.c) にあったが、実測では線路に一度も出なかった (§19 の
 * キャプチャで、DHCP サーバと PC の ARP 要求に対する応答は
 * 全窓を通じて 0 件)。分類層に置くと「どの待ちがフレームを消費
 * したか」に依存して取りこぼすため、全ての待ちが通るここへ移した
 * (netboot.c 側の旧応答ブロックは撤去済み)。 */
static u32 arp_my_ip;
void xcl_net_arp_set_ip(u32 ip) { arp_my_ip = ip; }

static void arp_maybe_reply(const u8 *f, u32 len)
{
	u8 rep[42];
	u32 tpa;
	int i;

	if (!arp_my_ip || len < 42)
		return;
	if (f[12] != 0x08 || f[13] != 0x06)	/* EtherType = ARP */
		return;
	if (f[18] != 6 || f[19] != 4)		/* hlen / plen */
		return;
	if (f[20] != 0 || f[21] != 1)		/* op = request */
		return;
	tpa = ((u32)f[38] << 24) | ((u32)f[39] << 16) |
	      ((u32)f[40] << 8) | f[41];
	if (tpa != arp_my_ip)
		return;
	for (i = 0; i < 6; i++) rep[i] = f[6 + i];	/* dst = 要求元 MAC */
	for (i = 0; i < 6; i++) rep[6 + i] = ec_mac[i];	/* src = 自 MAC */
	rep[12] = 0x08; rep[13] = 0x06;
	for (i = 0; i < 8; i++) rep[14 + i] = f[14 + i];	/* htype〜op を複写 */
	rep[20] = 0; rep[21] = 2;			/* op = reply */
	for (i = 0; i < 6; i++) rep[22 + i] = ec_mac[i];	/* sha = 自 MAC */
	rep[28] = arp_my_ip >> 24; rep[29] = arp_my_ip >> 16;
	rep[30] = arp_my_ip >> 8;  rep[31] = arp_my_ip;	/* spa = 自 IP */
	for (i = 0; i < 6; i++) rep[32 + i] = f[22 + i];	/* tha = 要求元 sha */
	for (i = 0; i < 4; i++) rep[38 + i] = f[28 + i];	/* tpa = 要求元 spa */
	xcl_net_send_frame(rep, 42);
}

/* 1フレーム受信。戻り値: フレーム長(FCS を除く)、タイムアウトで -1。
 * 1ディスクリプタに収まらないフレーム(FS/LS 不揃い)は捨てる。 */
int xcl_net_recv_frame(u8 *buf, u32 cap, u32 timeout_ms)
{
	volatile struct xg_desc *d;
	u32 waited = 0;

	if (!ec_ready)
		return -1;
	d = (volatile struct xg_desc *)K1(&rx_ring[rx_next]);
	while (d->status & XG_RDES0_OWN) {
		if (waited >= timeout_ms)
			return -1;
		xcl_udelay(100);
		waited += 1;	/* 約0.1ms 刻みの粗い近似(ポーリング間隔) */
	}
	{
		u32 st = d->status;
		u32 len = (st & XG_RDES0_FL_MASK) >> XG_RDES0_FL_SHIFT;
		int ok = ((st & (XG_RDES0_FS | XG_RDES0_LS)) ==
			  (XG_RDES0_FS | XG_RDES0_LS)) && !(st & XG_RDES0_ES) &&
			 len >= 64 && len <= RXSZ;
		int ret = -2;
		if (ok) {
			u32 cplen = len - 4;	/* FCS を除く */
			if (cplen > cap)
				cplen = cap;
			mcpy(buf, (const u8 *)K1(rx_bufs[rx_next]), cplen);
			ret = (int)cplen;
		}
		/* ディスクリプタを DMA へ返す */
		d->ctrl = RXSZ | (rx_next == RXN - 1 ? XG_RDES1_RER : 0);
		d->buf1 = PA(rx_bufs[rx_next]);
		__asm__ __volatile__("sync" ::: "memory");
		d->status = XG_RDES0_OWN;
		rx_next = (rx_next + 1) % RXN;
		xcl_csr_wr(XG_DMA_RX_POLL, 1);
		if (ok)
			arp_maybe_reply(buf, (u32)ret);	/* §20: 自分宛 ARP 要求には即答 */
		return ret;
	}
}

int xcl_net_ready(void) { return ec_ready; }
void xcl_net_mac(u8 mac[6]) { mcpy(mac, ec_mac, 6); }
void xcl_net_set_mac(const u8 mac[6]) { mcpy(ec_mac, mac, 6); }

/* ---- コンソール(UDP 6666 ブロードキャスト、従来仕様) ---- */
static u8 cons_frame[1600] __attribute__((aligned(32)));

static void ec_send(const char *s, u32 count)
{
	u8 *f = cons_frame;
	u32 len, ip_len, udp_len;

	if (count > EC_PAYLOAD_MAX)
		count = EC_PAYLOAD_MAX;
	udp_len = 8 + count;
	ip_len = 20 + udp_len;
	len = 14 + ip_len;
	mset(f, 0xff, 6);
	mcpy(f + 6, ec_mac, 6);
	f[12] = 0x08; f[13] = 0x00; f[14] = 0x45; f[15] = 0;
	f[16] = ip_len >> 8; f[17] = ip_len;
	f[18] = ec_ipid >> 8; f[19] = ec_ipid++;
	f[20] = 0; f[21] = 0; f[22] = 64; f[23] = 17;
	f[24] = f[25] = 0;
	f[26] = 192; f[27] = 168; f[28] = 11; f[29] = 129;
	f[30] = f[31] = f[32] = f[33] = 255;
	{
		u16 c = ip_csum(f + 14, 20);
		f[24] = c >> 8; f[25] = c;
	}
	f[34] = EC_UDP_PORT >> 8; f[35] = EC_UDP_PORT & 0xff;
	f[36] = EC_UDP_PORT >> 8; f[37] = EC_UDP_PORT & 0xff;
	f[38] = udp_len >> 8; f[39] = udp_len;
	f[40] = f[41] = 0;
	mcpy(f + 42, s, count);
	xcl_net_send_frame(f, len);
}

void xcl_flush(void)
{
	if (line_len && ec_ready)
		ec_send(line, line_len);
	line_len = 0;
}

static void putch(char c)
{
	if (line_len < sizeof(line))
		line[line_len++] = c;
	if (c == '\n' || line_len >= sizeof(line) - 1)
		xcl_flush();
}
static void puts_(const char *s) { while (*s) putch(*s++); }
static void putnum(u32 v, int base, int width, char pad)
{
	char b[12];
	int n = 0;
	do { int d = v % base; b[n++] = d < 10 ? '0' + d : 'a' + d - 10; v /= base; } while (v);
	while (width > n) { putch(pad); width--; }
	while (n) putch(b[--n]);
}

void xcl_printf(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	for (; *fmt; fmt++) {
		if (*fmt != '%') { putch(*fmt); continue; }
		int width = 0; char pad = ' ';
		fmt++;
		if (*fmt == '0') { pad = '0'; fmt++; }
		while (*fmt >= '0' && *fmt <= '9') width = width * 10 + *fmt++ - '0';
		switch (*fmt) {
		case 's': { const char *s = va_arg(ap, const char *); puts_(s ? s : "(null)"); break; }
		case 'd': { int v = va_arg(ap, int); if (v < 0) { putch('-'); v = -v; } putnum(v, 10, width, pad); break; }
		case 'u': putnum(va_arg(ap, u32), 10, width, pad); break;
		case 'x': putnum(va_arg(ap, u32), 16, width, pad); break;
		case 'c': putch(va_arg(ap, int)); break;
		case '%': putch('%'); break;
		default: putch('%'); putch(*fmt); break;
		}
	}
	va_end(ap);
}

void xcl_net_init(void)
{
	xcl_stage(4);			/* net 初期化の開始 */
	eth_cold_init();
	xcl_stage(5);			/* cold 初期化済み、ec_init 実行 */
	ec_ready = ec_init();
	if (ec_ready)
		xcl_stage(6);		/* リンク確立(定常 A+B) */
	else
		xcl_stage_ex(6, XC_LED_A);	/* 段階6到達だがリンク不成立(定常 A のみ) */
	/* 旧実装はリンク失敗時に LED B のみを点けていた。段階6 の「A のみ
	 * 点灯」がその後継で、境界表示の点滅回数により到達済みと分かる。 */
}

/* E32(2026-12-07): 公式カーネルは plat_eth_init() が CG_RESET_REG の
 * ETH0/1_RESET_MASK を R-M-W する処理を、device_initcall レベル(AHCI の
 * probe の直前、リンク順で先)で行っている。これは SATA_RESET_MASK と
 * 全く同一の物理レジスタ(CG_RESET_REG、offset 0x0000)への書き込みで、
 * ローダーは従来これを起動の最初期(xcl_net_init、SATA パルスより前)
 * にしか行っておらず、「SATAパルス〜hw_initの間」という実機と同じ相対
 * 位置では一度も再現していなかった(docs/claude/
 * 2026-12-06-stage4-inflate-investigation.md の訂正節参照)。
 *
 * eth_cold_init() を単純にもう一度呼ぶと、GPIO3 経由の外部 PHY リセット
 * 分岐は ETH_CTRL_REG の RESETN が既に立っているため自動的にスキップ
 * される(xc3 PHY を再度物理リセットして数百msのリンク再確立を待つ、
 * という余計な遅延・リスクを避けられる)。CG_RESET_REG の ETH0/1 パルス
 * と ETH_CTRL_REG の再設定だけが実行される。ただしこのパルスは GMAC の
 * MAC/DMA ブロックそのものをハードリセットするため、ec_init() で設定した
 * ディスクリプタリング・MAC アドレス等の内部状態は失われる。netconsole
 * を以後も使えるよう、呼び出し直後に ec_init() をやり直して ec_ready を
 * 更新する(この再初期化じたいは数十〜数百usで終わる) */
void xcl_net_eth_reset_pulse(void)
{
	eth_cold_init();
	ec_ready = ec_init();
}

/* gcc が出す呼び出し */
void *memset(void *d, int c, unsigned long n) { mset(d, c, n); return d; }
void *memcpy(void *d, const void *s, unsigned long n) { mcpy(d, s, n); return d; }
