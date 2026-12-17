/* ViXS XCode 4210 の SoC レジスタ(ローダーで使うものだけ)。値は newkernel/overlay/arch/mips/xcode/xcode.h と同じ。 */
#ifndef XCL_SOC_H
#define XCL_SOC_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

#define MMREG		0xbfff0000u		/* SoC レジスタ窓(KSEG1) */
static inline u32 xc_rd(u32 off) { return *(volatile u32 *)(MMREG + off); }
static inline void xc_wr(u32 v, u32 off) { *(volatile u32 *)(MMREG + off) = v; }

#define XC_CG_RESET_REG		0x0000
#define  XC_ETH0_RESET_MASK	0x01000000
#define  XC_ETH1_RESET_MASK	0x02000000
#define  XC_SATA_RESET_MASK	0x00000080
#define XC_CG_DUMMY_REG		0x00fc		/* ボード ID */
#define XC_CG_CLK_STOP0		0x012c
#define  XC_ETHR125CLK_STOP_M	0x00800000
#define  XC_ETHR0CLK_STOP_M	0x00200000
#define  XC_ETHR1CLK_STOP_M	0x00400000
#define XC_CG_BLK_CLK_STOP0	0x0130
#define  XC_ETH0_MCLK_STOP_M	0x00100000
#define  XC_ETH0_SCLK_STOP_M	0x00200000
#define  XC_ETH1_MCLK_STOP_M	0x00400000
#define  XC_ETH1_SCLK_STOP_M	0x00800000
#define XC_LOWPOWER_HW_MUTEX	0x0454
#define XC_LOWPOWER_ETH_ID	2
#define XC_ETH_CTRL_REG		0x2810
#define XC_ETH_CTRL_REG1	0x2c10
#define  XC_ETH_CTRL_RESETN	0x00000001
#define  XC_ETH_TX_NEGEDGE	0x00000002
#define  XC_ETH_GTXCLK_SOURCE	0x00002000
#define XC_GPIO_DEDICATED_OUT	0x1100
#define XC_GPIO_DEDICATED_OUTEN	0x1104
#define  XC_GPIO_DEDICATED3	0x00000008
#define XC_GPIO_A_CTRL		0xfc0c
#define XC_GPIO_B_CTRL		0xfc1c
#define  XC_GPIO_MODE_SEL	0x80000000
#define XC_ETH_DUMMY_REG	0x2820		/* 4 段目が引数を渡したときに 0x55aabeef を書く */
#define  XC_BOOT_MAGIC		0x55aabeef
#define XC_GPIO_PORT10_IN	0xfc60	/* bit0 = IP Reset(アクティブ Low。カーネル側 init_rescue.c と同じ GPIO_G IN) */
#define XC_GPIO_PORT10_OUT	0xfc64
#define XC_GPIO_PORT10_EN	0xfc68
#define  XC_LED_A		0x100
#define  XC_LED_B		0x200

/* SATA ブロック(ahci_xcode.c と同じ。状態の表示用) */
#define SOC_CG1_CLK_STOP0	0x0928
#define SOC_CG1_BLK_CLK_STOP0	0x0930
#define SOC_SATA_SFT_RESETS	0xd010
#define SOC_SATA_CONTROL	0xd014
#define SOC_SATA0_PHY_TXRX	0xd03c
#define SOC_SATA_PHY_MPLL	0xd044
#define SOC_SATA_PHY_ANALOG	0xd048

/* CP0 */
#define MFC0(reg, sel) ({ u32 __v; __asm__ __volatile__("mfc0 %0, $" #reg ", " #sel : "=r"(__v)); __v; })

/* console(net.c) */
void xcl_net_init(void);
void xcl_printf(const char *fmt, ...);
void xcl_flush(void);
void xcl_udelay(u32 us);
void xcl_mdelay(u32 ms);
void xcl_led(u32 mask);
/* 段階マーカー(LED 計装。段階番号と LED パターンの対応表は
 * docs/claude/2026-11-13-debian-dlm-s0-marker-build.md が正) */
void xcl_stage(u32 n);		/* 境界表示+段階 n の定常パターンへ */
void xcl_stage_ex(u32 n, u32 steady);	/* 同上だが定常パターンを指定 */
void xcl_stage_burst(u32 n);	/* 失敗事象の表示のみ(定常は現在段階へ復帰) */
void xcl_stage_halt(u32 n);	/* 終端停止(段階 n の表示を繰り返す。戻らない) */
void xcl_mark(u32 n);		/* 観測専用トグル計装 (§16): A を n 回点滅し現在段階の定常へ復帰 */
/* net.c のデータパス(フェーズ1で追加) */
int xcl_net_send_frame(const u8 *frame, u32 len);
int xcl_net_recv_frame(u8 *buf, u32 cap, u32 timeout_ms);
int xcl_net_ready(void);
void xcl_net_mac(u8 mac[6]);
void xcl_net_set_mac(const u8 mac[6]);
u32 xcl_csr_rd(u32 addr);
void xcl_csr_wr(u32 addr, u32 val);
/* E32(2026-12-07): eth_cold_init()+ec_init() をもう一度やり直すための
 * 公開ラッパ。docs/claude/2026-12-06-stage4-inflate-investigation.md の
 * 「訂正: GMACのCG_RESET_REGがSATAと同一レジスタ」節の実験用 */
void xcl_net_eth_reset_pulse(void);

/* デバッグモニタ(dbgmon.c、2026-12-07追加)。UART/JTAG/C2が全て未実装と
 * 確定したこの基板で、ハードウェアデバッガ代わりに netconsole 越しの
 * UDP コマンドで任意のタイミングで停止・レジスタ read/write するための
 * 仕組み。詳細は dbgmon.c 冒頭のコメント。
 * 無人の複数回実験(E31 のリトライ等)で誤って固まらないよう、
 * 不要なときは 0 にして呼び出し側を無効化できる */
/* BKNL スロットの中身が「6.12 の救援カーネル」か「公式 2.6.29」か。1=救援(6.12 向けの argv)、0=公式(Sony の argv) */
#define XCL_BKNL_IS_RESCUE 1
#ifndef XCL_INSTR_DWELL
#define XCL_INSTR_DWELL 0	/* LED 計装の保持スピン(start.S と main.c)。診断時だけ 1 */
#endif
#define XCL_DBGMON_ENABLE 0	/* 通常は無効。実験時だけ 1 にする(sata_hw_init直前で go を待って停止する) */
void xcl_dbgmon_run(const char *tag);
/* sata.c の static ヘルパへの薄い出口(dbgmon.c から呼ぶ) */
u32 xcl_sata_dbg_rd(u32 addr);
void xcl_sata_dbg_wr(u32 addr, u32 val);
void xcl_sata_dbg_pulse(void);
void xcl_sata_dbg_hwinit(void);
void xcl_sata_dbg_diag(void);
u32 xcl_sata_dbg_ssts(void);
void xcl_sata_dbg_reset_dead(void);
#endif
