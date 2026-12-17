// SPDX-License-Identifier: GPL-2.0
/*
 * ViXS XCode 4210 "Viper"(Sony nasne): ブートローダ(4段目ブート)からの引数の受け取り
 *
 * 4段目ブートは、SoC レジスタ 0xbfff2820 に 0x55aabeef を書き、a0=argc、a1=argv、a2=envp、a3=prom で
 * カーネルへ飛ぶ。引数は「root=/dev/sda2 rw ethaddr=<MAC> rd_start=… rd_size=…」。kexec や直接ジャンプ(開発時)
 * では 0x55aabeef が無いので、引数を読まず DT の bootargs(または CONFIG_CMDLINE)を使う。
 */
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <asm/bootinfo.h>
#include <asm/setup.h>
#include <asm/mipsregs.h>
#include <linux/export.h>

#include "xcode.h"

const char *get_system_type(void)
{
	return "XCode Viper (Sony nasne)";
}

/* 4段目ブートが渡す MAC アドレス(ethaddr=xx:xx:xx:xx:xx:xx)。GMAC ドライバが DT の指定が無いときに使う */
static u8 xcode_boot_ethaddr[6];
static bool xcode_boot_ethaddr_valid;

static void __init xcode_parse_ethaddr(const char *s)
{
	u8 mac[6];
	int i;

	for (i = 0; i < 6; i++) {
		unsigned int v = 0, d = 0;

		while (d < 2 && ((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f') || (*s >= 'A' && *s <= 'F'))) {
			v = v * 16 + (*s <= '9' ? *s - '0' : (*s | 32) - 'a' + 10);
			s++;
			d++;
		}
		if (!d)
			return;
		mac[i] = v;
		if (i < 5 && *s++ != ':')
			return;
	}
	memcpy(xcode_boot_ethaddr, mac, 6);
	xcode_boot_ethaddr_valid = true;
}

bool xcode_get_boot_ethaddr(u8 *mac)
{
	if (!xcode_boot_ethaddr_valid)
		return false;
	memcpy(mac, xcode_boot_ethaddr, 6);
	return true;
}
EXPORT_SYMBOL_GPL(xcode_get_boot_ethaddr);

void __init prom_init(void)
{
	/*
	 * ベクタ割り込みを使わない(cpu_has_vint=0)ので、IntCtl.VS(ベクタ間隔)を0にして、割り込みを一般例外ベクタ
	 * (ebase+0x200)へ集める。コールドブートなら0だが、kexec で旧カーネル(ベクタ割り込みを使っていた)から来ると
	 * VS が残っていて、割り込みがベクタごとに別の(未設定の)アドレスへ飛んでしまう(開発時の kexec で固まる原因だった)。
	 */
	change_c0_intctl(0x3e0, 0);
	xcode_led_stage(1);	/* 段階1: prom_init に来た */

	if (xc_rd(XC_ETH_DUMMY_REG) == XC_BOOT_MAGIC && fw_arg0 && fw_arg0 < 64) {
		int argc = (int)fw_arg0, i;
		char **argv = (char **)fw_arg1;

		/*
		 * E34(2026-12-07): arcs_cmdline は一切書き換えない(以前は
		 * ここで丸ごと上書きしていた)。DT(nasne.dts chosen/bootargs)
		 * には ip=…(固定IP)・netconsole=…・rdinit=/init・
		 * print-fatal-signals=1 が焼き込まれているが、arcs_cmdline を
		 * 空でなくしてしまうと標準のMIPSブート列(DT bootargsより
		 * firmwareのcmdlineを優先)でこれらが丸ごと消え、ネットワーク
		 * 設定もnetconsoleも一切立たなくなる。これはkexec経由(この
		 * 分岐自体を通らない)では一度も発生せず、chainloaderからの
		 * 直接ジャンプ(真コールド)を初めて実行した2026-12-07に発覚した。
		 * 4段目は「root=/dev/sda2 rw ethaddr=<MAC> rd_start=… rd_size=…」
		 * を渡すが、root=/rd_start=/rd_size= はもう使わない
		 * (rd_size はchainloader側で常に0になる、E34)。ethaddr=だけを
		 * 拾って別変数に保存する */
		for (i = 0; i < argc; i++) {
			const char *a = argv[i];

			if (!strncmp(a, "ethaddr=", 8))
				xcode_parse_ethaddr(a + 8);
		}
	}
}
