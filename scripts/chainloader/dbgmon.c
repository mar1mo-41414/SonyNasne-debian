/* 実機デバッグモニタ(2026-12-07追加)。
 *
 * 背景: UART/JTAG/Silicon Labs C2 の3経路とも、この基板リビジョンでは
 * 未実装と確定済み(docs/22_open_issues.md)。SATA の DET=1 固定を
 * 32回の実験(docs/claude/2026-12-06-stage4-inflate-investigation.md)
 * を経ても解明できておらず、「1回の実験=コード変更→ビルド→SPI書込→
 * 電源サイクル→観測」のサイクルコストが高い。ハードウェアデバッガが
 * 無い代わりに、ローダー自身に簡易モニタを仕込み、起動の任意の地点で
 * 停止して netconsole 越しの UDP コマンドで任意レジスタを read/write
 * できるようにする。
 *
 * 通信方式: 送受信とも素のイーサネットブロードキャストを使い、ARP
 * 解決を一切行わない(net.c の console 送信と同じ考え方)。
 *   - PC→ローダー: UDP ポート DBG_PORT 宛のブロードキャストに1コマンド
 *     を平文で1パケットに詰めて送る(宛先IP/MACは問わず、UDP宛先ポート
 *     のみで判定する)
 *   - ローダー→PC: 既存の netconsole(UDP 6666、xcl_printf)に結果を
 *     そのまま流す。専用の返信フレームは作らない
 *
 * コマンド書式(1パケット=1コマンド、16進数は0xなし):
 *   r <addr>         xc_rd(addr)          (SoCレジスタ窓、物理0xbfff0000)
 *   w <addr> <val>   xc_wr(val, addr)
 *   ar <addr>        AHCI間接窓の ahci_rd(addr) (P0=0x100、PxSSTS=0x28等)
 *   aw <addr> <val>  AHCI間接窓の ahci_wr(addr, val)
 *                    ※ ar/aw は SATA クロックが有効(sata_hw_init 済み)で
 *                    ないと窓自体が応答せずタイムアウトする。
 *                    sata_hw_init 直前の停止点でいきなり使うと
 *                    sata_dead が立って以後ずっと0を返すようになる
 *                    (go で抜けると自動でリセットはするが、その回の
 *                    本番試行は失敗したまま進む)。先に hwinit を打つか、
 *                    sata_hw_init 後の呼び出しで使うこと
 *   ssts             PxSSTS だけを素早く読む(DET監視用のショートカット)
 *   diag             SSTS/SCTL/SERR/TFD/CMD/GHC の一括表示
 *   pulse            sata_cg_pulse() を再実行
 *   hwinit           sata_hw_init() を再実行
 *   go  / c          モニタを抜けて起動を続行する
 *
 * 安全策: 有効な(宛先ポート一致の)パケットを受けるたびに無応答タイマを
 * リセットする。DBG_IDLE_TIMEOUT_MS の間パケットが来なければ自動的に
 * 続行する(将来、無人の複数回実験で誤って有効化されたまま固まらない
 * ようにするため)。
 */
#include "soc.h"

#define DBG_PORT		7777
#define DBG_IDLE_TIMEOUT_MS	600000u	/* 10分。無応答なら自動続行 */

static u8 dbuf[1600];

static u32 hex_parse(const char *s, const char **end)
{
	u32 v = 0;
	while (*s == ' ')
		s++;
	while ((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f') || (*s >= 'A' && *s <= 'F')) {
		u32 d = (*s <= '9') ? (u32)(*s - '0') : (u32)((*s | 0x20) - 'a' + 10);
		v = (v << 4) | d;
		s++;
	}
	if (end)
		*end = s;
	return v;
}

/* 受信フレームを UDP ポート DBG_PORT 宛でだけ分類し、ペイロードを
 * NUL 終端の文字列として out に入れる(ARP 等は一切処理しない、
 * recv_classify の簡略版)。戻り値: ペイロード長(>=0) / 該当しない
 * フレームを1つ消費した(-2、LAN上の他のブロードキャスト等。即座に
 * 再試行してよい) / 本当に何も来ていない(-1、呼び出し側の無応答
 * タイマを進める) */
static int dbg_recv_cmd(char *out, u32 cap, u32 timeout_ms)
{
	int n = xcl_net_recv_frame(dbuf, sizeof(dbuf), timeout_ms);
	u32 ihl, dport, ulen, hdr, i;

	if (n < 0)
		return -1;
	if (n < 42)
		return -2;
	if (dbuf[12] != 0x08 || dbuf[13] != 0x00 || dbuf[23] != 17)
		return -2;
	ihl = (u32)(dbuf[14] & 0x0f) * 4;
	dport = ((u32)dbuf[14 + ihl + 2] << 8) | dbuf[14 + ihl + 3];
	if (dport != DBG_PORT)
		return -2;
	ulen = ((u32)dbuf[14 + ihl + 4] << 8) | dbuf[14 + ihl + 5];
	if (ulen < 8)
		return -2;
	ulen -= 8;
	hdr = 14 + ihl + 8;
	if (hdr + ulen > (u32)n)
		ulen = (hdr <= (u32)n) ? (u32)n - hdr : 0;
	if (ulen > cap - 1)
		ulen = cap - 1;
	for (i = 0; i < ulen; i++)
		out[i] = (char)dbuf[hdr + i];
	out[ulen] = 0;
	return (int)ulen;
}

static int starts_with(const char *s, const char *pfx)
{
	while (*pfx) {
		if (*s++ != *pfx++)
			return 0;
	}
	return 1;
}

void xcl_dbgmon_run(const char *tag)
{
	char cmd[256];
	u32 idle_ms = 0;

	xcl_printf("xcloader: dbgmon: 停止(%s)。UDP:%dでコマンド待機"
		   "(無応答%u秒で自動続行)\n", tag, DBG_PORT, DBG_IDLE_TIMEOUT_MS / 1000);
	for (;;) {
		/* timeout_ms=0: xcl_net_recv_frame を非ブロッキング確認として使う
		 * (xcl_net_recv_frame 自身の待ちカウントは §22 既知の粗い近似
		 * ([約0.1ms刻み]のつもりが実測はそれより短い)なので、無応答判定の
		 * 時間計測は検証済みの xcl_udelay で自前に行う) */
		int n = dbg_recv_cmd(cmd, sizeof(cmd), 0);
		const char *p;

		if (n == -2)
			continue;	/* 該当しないフレームを1つ消費しただけ。即リトライ(LAN雑音での詰まり防止) */
		if (n < 0) {
			xcl_udelay(1000);
			if (++idle_ms >= DBG_IDLE_TIMEOUT_MS) {
				xcl_printf("xcloader: dbgmon: 無応答タイムアウト、続行します\n");
				return;
			}
			continue;
		}
		idle_ms = 0;
		if (n == 0)
			continue;
		p = cmd;
		while (*p == ' ')
			p++;
		if (starts_with(p, "go") || (p[0] == 'c' && (p[1] == 0 || p[1] == ' '))) {
			/* SATAクロック有効化(sata_hw_init)前に ar/aw を試すと
			 * win_wait() タイムアウトで sata_dead が立ってしまう。
			 * 続行後の本番試行を汚染しないよう、抜ける際に毎回リセット
			 * する(§本ファイル冒頭コメント参照) */
			xcl_sata_dbg_reset_dead();
			xcl_printf("xcloader: dbgmon: go (sata_dead reset)\n");
			return;
		} else if (starts_with(p, "ar ")) {
			u32 a = hex_parse(p + 3, 0);
			xcl_printf("xcloader: dbgmon: ar %x = %x\n", a, xcl_sata_dbg_rd(a));
		} else if (starts_with(p, "aw ")) {
			const char *e;
			u32 a = hex_parse(p + 3, &e);
			u32 v = hex_parse(e, 0);
			xcl_sata_dbg_wr(a, v);
			xcl_printf("xcloader: dbgmon: aw %x %x done, readback=%x\n",
				   a, v, xcl_sata_dbg_rd(a));
		} else if (starts_with(p, "r ")) {
			u32 a = hex_parse(p + 2, 0);
			xcl_printf("xcloader: dbgmon: r %x = %x\n", a, xc_rd(a));
		} else if (starts_with(p, "w ")) {
			const char *e;
			u32 a = hex_parse(p + 2, &e);
			u32 v = hex_parse(e, 0);
			xc_wr(v, a);
			xcl_printf("xcloader: dbgmon: w %x %x done, readback=%x\n",
				   a, v, xc_rd(a));
		} else if (starts_with(p, "ssts")) {
			xcl_printf("xcloader: dbgmon: ssts = %x\n", xcl_sata_dbg_ssts());
		} else if (starts_with(p, "diag")) {
			xcl_sata_dbg_diag();
		} else if (starts_with(p, "pulse")) {
			xcl_sata_dbg_pulse();
			xcl_printf("xcloader: dbgmon: pulse done\n");
		} else if (starts_with(p, "hwinit")) {
			xcl_sata_dbg_hwinit();
			xcl_printf("xcloader: dbgmon: hwinit done\n");
		} else {
			xcl_printf("xcloader: dbgmon: unknown cmd: %s\n", cmd);
		}
	}
}
