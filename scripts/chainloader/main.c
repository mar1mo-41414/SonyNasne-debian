/* xcloader 本体: 起動元の受け渡し確認→設定ブロック解釈→
 * /boot(SATA) または ネット取得(TFTP) でカーネルを物理 0x10000000 へ
 * 置いてジャンプ。全滅時は BKNL フォールバック(bknl.c)。
 *
 * ジャンプ時の argv は4段目ブートの形式をそのまま真似る:
 *   root=/dev/sda2 rw ethaddr=<MAC> rd_start=<RFS位置> rd_size=<RFS長>
 * ポインタは標準 MIPS の KSEG0 形式(物理+0x80000000)。6.12 の prom.c が
 * BFWF の argv から ethaddr を実際に拾えている実績が根拠。
 * rd_start の値だけはジャンプ先で変える(公式カーネル=0x81400000、
 * 6.12=物理表記 0x11400000)。理由は xcl_jump_kernel 内の注記参照。
 */
#include "soc.h"
#include "cfg.h"
#include "sha256.h"

/*
 * 展開先の物理アドレス。4段目ブートの慣例(start.S xcl_launch)は物理
 * 0x10040000 へ無条件にジャンプする。BKNL(公式カーネル、bknl.c が別定義の
 * 同名KERN_PHYSで展開)はこの前提で動く(先頭0x40000がヘッダ/パディング)。
 * 6.12側は objcopy 後の raw vmlinux.bin で、ファイルオフセット0に本当の
 * エントリ(xcode_entry)があり +0x40000 の余白が無いため、0x10040000 へ展開して
 * ファイルオフセット0 をジャンプ先に乗せる(E46、2026-12-11)。
 */
#define KERN_PHYS	0x10040000u
#define ARGV_PHYS	0x1e1f0000u
#define CONF_PHYS	0x1e1e0000u
#define K1(x)		(((u32)(x) & 0x1fffffffu) | 0xa0000000u)

void xcl_cfg_load(void);
int xcl_cfg_prefer_net(void);
int xcl_netboot_configure(void);
int xcl_tftp_fetch(const char *name, u32 dst_phys, u32 *out_size,
		   struct sha256 *sha);
int xcl_cfg_kernel_expect(u32 *size, const u8 **sha);
int xcl_sata_init(void);
int xcl_part_lba(int index, u32 *out);
int xcl_ext3_mount(u32 partition_lba);
int xcl_ext3_read_file(const char *path, u32 dst_phys, u32 *out_size);
int xcl_bknl_boot(u32 rd_size);
void xcl_net_set_mac(const u8 mac[6]);
void xcl_net_mac(u8 mac[6]);
void xcl_launch(u32 argc, u32 argv, u32 envp, u32 prom);	/* start.S */

static u8 g_mac[6];
static int g_mac_ok;
static u32 g_rd_size;

static void dump_state(u32 a0, u32 a1, u32 a2, u32 a3)
{
	xcl_printf("xcloader: hello (build " __DATE__ " " __TIME__ ")\n");
	xcl_mark(1);	/* 観測専用 (§16): hello 印字から復帰した */
	xcl_printf("  a0=%08x a1=%08x a2=%08x a3=%08x  XC_ETH_DUMMY(0x2820)=%08x %s\n", a0, a1, a2, a3, xc_rd(XC_ETH_DUMMY_REG),
		   xc_rd(XC_ETH_DUMMY_REG) == XC_BOOT_MAGIC ? "(4段目の印あり)" : "(印なし)");
	if (a0 && a0 < 64 && a1) {
		char **argv = (char **)a1;
		u32 i;
		for (i = 0; i < a0; i++)
			xcl_printf("  argv[%u]=%s\n", i, argv[i]);
	}
	xcl_printf("  CP0: PRId=%08x Status=%08x Cause=%08x Config=%08x Config1=%08x IntCtl=%08x EBase=%08x\n",
		   MFC0(15, 0), MFC0(12, 0), MFC0(13, 0), MFC0(16, 0), MFC0(16, 1), MFC0(12, 1), MFC0(15, 1));
	xcl_mark(2);	/* 観測専用 (§16): dump_state 完走 */
}

/* 16進2桁 */
static void hex2(char *p, u8 v)
{
	const char *h = "0123456789abcdef";
	p[0] = h[v >> 4];
	p[1] = h[v & 15];
}

static int parse_mac(const char *s, u8 mac[6])
{
	int i;
	for (i = 0; i < 6; i++) {
		unsigned int v = 0, d = 0;
		while (d < 2 && ((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f') || (*s >= 'A' && *s <= 'F'))) {
			v = v * 16 + (*s <= '9' ? *s - '0' : (*s | 32) - 'a' + 10);
			s++;
			d++;
		}
		if (!d)
			return -1;
		mac[i] = v;
		if (i < 5 && *s++ != ':')
			return -1;
	}
	return 0;
}

static u32 parse_hex(const char *s)
{
	u32 v = 0;
	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
		s += 2;
	while ((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f') || (*s >= 'A' && *s <= 'F')) {
		v = v * 16 + (*s <= '9' ? *s - '0' : (*s | 32) - 'a' + 10);
		s++;
	}
	return v;
}

static int str_prefix(const char *s, const char *p)
{
	while (*p)
		if (*s++ != *p++)
			return 0;
	return 1;
}

/* カーネルへジャンプ(戻らない)。argv を BFWF 形式で組む */
void xcl_jump_kernel(int sony_argv, u32 rd_size)
{
	char *strs = (char *)K1(ARGV_PHYS);
	u32 *arr = (u32 *)(strs + 1024);
	char *p = strs;
	u32 argc = 0;
	static const char s_root[] = "root=/dev/sda2";
	static const char s_rw[] = "rw";
	char macbuf[32], rdbuf[40];
	int i;
	xcl_stage(11);		/* 段階11: カーネル配置済み、跳躍直前 */
	/* E34(2026-12-07): sony_argv=0(6.12カーネル行き)では rd_size を
	 * 渡さない(0にする)。rd_size は4段目ブートが無条件に読み込む
	 * Sony純正miniroot(公式RFS)のサイズそのものであり、自前で用意した
	 * ものではない。newkernel/overlay/arch/mips/xcode/prom.c の冒頭注記
	 * (「外部initrdは組込みinitramfsの後に上書き展開されるため、公式RFS
	 * を指すブートで使うことは想定しない(公式minirootの/initに組込み
	 * /initが上書きされ得る)」)どおり、これまでchainloaderはこの
	 * 警告を無視してSony純正minirootをそのまま6.12カーネルへ外部initrd
	 * として渡していた。この経路(真コールドでの直接ジャンプ)は、
	 * 過去の成功実績が全てkexec経由(0x55aabeefの印が無く、この
	 * argv解釈パス自体が一度も実行されていなかった)だったため、今回
	 * 初めて踏んだ。公式kernel(sony_argv=1、bknl.c経由)はSonyのRFSを
	 * 前提にしているので、そちらはそのまま渡す */
	if (!sony_argv)
		rd_size = 0;

	{
		char *q = p;
		for (i = 0; s_root[i]; i++)
			*p++ = s_root[i];
		*p++ = 0;
		arr[argc++] = (ARGV_PHYS + (u32)(q - strs)) + 0x80000000u;
	}
	{
		char *q = p;
		for (i = 0; s_rw[i]; i++)
			*p++ = s_rw[i];
		*p++ = 0;
		arr[argc++] = (ARGV_PHYS + (u32)(q - strs)) + 0x80000000u;
	}
	/* ethaddr=xx:xx:xx:xx:xx:xx */
	{
		char *q = p;
		const char *pfx = "ethaddr=";
		for (i = 0; pfx[i]; i++)
			*p++ = pfx[i];
		for (i = 0; i < 6; i++) {
			hex2(macbuf + i * 3, g_mac[i]);
			macbuf[i * 3 + 2] = ':';
		}
		macbuf[17] = 0;
		for (i = 0; i < 17; i++)
			*p++ = macbuf[i];
		*p++ = 0;
		arr[argc++] = (ARGV_PHYS + (u32)(q - strs)) + 0x80000000u;
	}
	/* rd_start: RFS(自前 miniroot)の物理位置 0x11400000 を指す。
	 * 表記はジャンプ先で変える:
	 *  - 公式カーネル(BKNL)へ: Sony 慣例の 0x81400000(同カーネルの写像)
	 *  - 6.12 変換カーネルへ: 物理表記 0x11400000。0x81400000 は 6.12 の
	 *    init_initrd() の PAGE_OFFSET(0x90000000)検査で無効化される
	 *    (prom パッチ作業記録 README-prom.md §3 の実測・コード読み) */
	{
		char *q = p;
		const char *pfx = sony_argv ? "rd_start=0x81400000"
					    : "rd_start=0x11400000";
		for (i = 0; pfx[i]; i++)
			*p++ = pfx[i];
		*p++ = 0;
		arr[argc++] = (ARGV_PHYS + (u32)(q - strs)) + 0x80000000u;
		q = p;
		{
			const char *pfx2 = "rd_size=0x";
			for (i = 0; pfx2[i]; i++)
				*p++ = pfx2[i];
			for (i = 0; i < 8; i++) {
				u32 nib = (rd_size >> ((7 - i) * 4)) & 0xf;
				rdbuf[i] = nib < 10 ? '0' + nib : 'a' + nib - 10;
			}
			for (i = 0; i < 8; i++)
				*p++ = rdbuf[i];
		}
		*p++ = 0;
		arr[argc++] = (ARGV_PHYS + (u32)(q - strs)) + 0x80000000u;
	}
	arr[argc] = 0;
	*(u32 *)((char *)arr + 1024) = 0;	/* envp は空配列(+2048 の位置) */
	__asm__ __volatile__("sync" ::: "memory");
	xcl_printf("xcloader: jumping to kernel (argc=%u rd_size=%08x)\n", argc, rd_size);
	xcl_flush();
	xcl_launch(argc, (ARGV_PHYS + 1024) + 0x80000000u,
		   (ARGV_PHYS + 2048) + 0x80000000u, 0);
	for (;;)
		;
}

/* /boot からの起動。成功したら戻らない。失敗で -1 */
static int try_boot_files(void)
{
	u32 lba, size;
	char path[64];
	const char *kname = "vmlinux.bin";
	int i;

	xcl_stage(9);		/* 段階9: HDD 経路、SATA 初期化中 */
	if (xcl_sata_init() != 0) {
		xcl_printf("xcloader: SATA init failed\n");
		return -1;
	}
	if (xcl_part_lba(0, &lba) != 0 || xcl_ext3_mount(lba) != 0) {
		xcl_printf("xcloader: sys1 mount failed\n");
		return -1;
	}
	xcl_stage(10);		/* 段階10: マウント済み、ext3 読み出し中 */
	/* /boot/nasne-boot.conf(任意): "kernel=<name>" 行だけ読む */
	{
		u8 *conf = (u8 *)K1(CONF_PHYS);
		u32 csize;
		static char kbuf[48];
		if (xcl_ext3_read_file("/boot/nasne-boot.conf", CONF_PHYS, &csize) == 0 &&
		    csize < 4096) {
			u32 j = 0;
			conf[csize] = 0;
			while (j < csize) {
				if (conf[j] == 'k' && j + 7 < csize &&
				    conf[j + 1] == 'e' && conf[j + 2] == 'r' &&
				    conf[j + 3] == 'n' && conf[j + 4] == 'e' &&
				    conf[j + 5] == 'l' && conf[j + 6] == '=') {
					u32 n = 0;
					j += 7;
					while (j < csize && conf[j] != '\n' && conf[j] != '\r' &&
					       n < sizeof(kbuf) - 1)
						kbuf[n++] = conf[j++];
					kbuf[n] = 0;
					if (n)
						kname = kbuf;
					break;
				}
				j++;
			}
		}
	}
	{
		const char *pre = "/boot/";
		for (i = 0; pre[i]; i++)
			path[i] = pre[i];
		{
			int j = 0;
			while (kname[j] && i < 62)
				path[i++] = kname[j++];
		}
		path[i] = 0;
	}
	xcl_printf("xcloader: loading %s from sys1 /boot ...\n", path);
	if (xcl_ext3_read_file(path, KERN_PHYS, &size) != 0) {
		xcl_printf("xcloader: /boot kernel read failed\n");
		return -1;
	}
	xcl_printf("xcloader: kernel %u bytes loaded from /boot\n", size);
	xcl_mark(25);	/* 観測専用 (§16): HDD 経路でカーネル配置完了、跳躍直前 */
	xcl_jump_kernel(0, g_rd_size);
	return -1;
}

/* ネット取得。成功したら戻らない。失敗で -1 */
static int try_netboot(void)
{
	struct sha256 sha;
	u32 size = 0, expect_size = 0;
	const u8 *expect_sha = 0;
	u8 digest[32];
	int i;

	xcl_stage(7);		/* 段階7: ネット経路、設定/DHCP/ARP 中 */
	xcl_mark(17);	/* 観測専用 (§16): try_netboot 入口 */
	if (xcl_netboot_configure() != 0) {
		xcl_printf("xcloader: network configure failed\n");
		return -1;
	}
	xcl_stage(8);		/* 段階8: TFTP 取得中 */
	sha256_init(&sha);
	xcl_printf("xcloader: fetching vmlinux.bin via TFTP ...\n");
	if (xcl_tftp_fetch("vmlinux.bin", KERN_PHYS, &size, &sha) != 0) {
		xcl_printf("xcloader: TFTP fetch failed\n");
		return -1;
	}
	sha256_final(&sha, digest);
	xcl_printf("xcloader: fetched %u bytes\n", size);
	if (xcl_cfg_kernel_expect(&expect_size, &expect_sha)) {
		if (expect_size && size != expect_size) {
			xcl_printf("xcloader: size mismatch (stamped %u)\n", expect_size);
			return -1;
		}
		for (i = 0; i < 32; i++)
			if (digest[i] != expect_sha[i]) {
				xcl_printf("xcloader: SHA-256 mismatch, refusing to boot\n");
				return -1;
			}
		xcl_printf("xcloader: SHA-256 verified\n");
	} else {
		xcl_printf("xcloader: WARNING unstamped package, hash not verified\n");
	}
	xcl_mark(26);	/* 観測専用 (§16): ネット経路で取得+検証完了、跳躍直前 */
	xcl_jump_kernel(0, g_rd_size);
	return -1;
}

/* IP Reset ボタン(GPIO_G IN bit0、アクティブ Low)が押されているか */
static int ip_reset_pressed(void)
{
	int i;

	for (i = 0; i < 5; i++) {
		if (xc_rd(XC_GPIO_PORT10_IN) & 1)
			return 0;
		xcl_mdelay(40);
	}
	return 1;
}

void main(u32 a0, u32 a1, u32 a2, u32 a3)
{
	/* CP6(計装2): main 入口到達。xcl_stage の機構を使わず、インラインの
	 * volatile 参照 (xc_rd/xc_wr は static inline で呼び出しにならない) で
	 * A+B を点灯し、GPIO 読みの固定回数ループで保持する (CP0・遅延機構に
	 * 依存しない)。ここが実行されれば jalr の着地とプロローグは成立している */
	{
		u32 v = xc_rd(XC_GPIO_PORT10_OUT);
#if XCL_INSTR_DWELL
		u32 i;
#endif
		xc_wr(xc_rd(XC_GPIO_PORT10_EN) | XC_LED_A | XC_LED_B, XC_GPIO_PORT10_EN);
		xc_wr((v & ~(XC_LED_A | XC_LED_B)) | XC_LED_A | XC_LED_B, XC_GPIO_PORT10_OUT);
#if XCL_INSTR_DWELL
		for (i = 0; i < 3000000u; i++)
			(void)xc_rd(XC_GPIO_PORT10_OUT);
#endif
	}
	xcl_stage(3);		/* 段階3: main 到達(旧実装の LED A 点灯に相当) */
	/* net 初期化の前に BFWF の argv から MAC を拾う(自MACとして使う) */
	if (xc_rd(XC_ETH_DUMMY_REG) == XC_BOOT_MAGIC && a0 && a0 < 64 && a1) {
		char **argv = (char **)a1;
		u32 i;
		for (i = 0; i < a0; i++) {
			if (str_prefix(argv[i], "ethaddr=")) {
				if (parse_mac(argv[i] + 8, g_mac) == 0) {
					g_mac_ok = 1;
					xcl_net_set_mac(g_mac);
				}
			} else if (str_prefix(argv[i], "rd_size=")) {
				g_rd_size = parse_hex(argv[i] + 8);
			}
		}
	}
	xcl_net_init();
	if (!g_mac_ok)
		xcl_net_mac(g_mac);
	dump_state(a0, a1, a2, a3);
	xcl_cfg_load();
	xcl_printf("xcloader: boot start (rd_size=%08x)\n", g_rd_size);
	xcl_mark(16);	/* 観測専用 (§16): boot start 印字を通過 */
	/* IP Reset を押しながら電源を入れた場合: SATA にも通常経路にも触れず、BKNL の救援モードへ。
	 * 5 回 × 40ms 全て Low のときだけ押下と判定(接点ノイズで通常起動が救援に化けないように。カーネル側 init_rescue.c と同じ判定)。
	 * 救援が起動できなければ(BKNL が壊れている等)、通常経路へ続ける */
	if (ip_reset_pressed()) {
		xcl_printf("xcloader: IP Reset held, BKNL rescue\n");
		xcl_stage(12);
		xcl_bknl_boot(g_rd_size);	/* 成功したら戻らない */
		xcl_printf("xcloader: BKNL rescue failed, continuing normal boot\n");
	}
	{
		int prefer = xcl_cfg_prefer_net();
		int done = 0;
		if (!prefer) {
			if (try_boot_files() == 0)
				done = 1;
			if (!done && try_netboot() == 0)
				done = 1;
		} else {
			if (try_netboot() == 0)
				done = 1;
			if (!done && try_boot_files() == 0)
				done = 1;
		}
		(void)done;
	}
	xcl_printf("xcloader: all primary paths failed, BKNL fallback\n");
	xcl_stage(12);		/* 段階12: 全経路失敗、BKNL 試行中 */
	if (xcl_bknl_boot(g_rd_size) != 0) {
		xcl_printf("xcloader: BKNL fallback failed, halting\n");
		/* 旧実装は A+B と消灯の 200ms 交互点滅で停止していた。
		 * 段階13 の終端表示(点滅回数つき)に置き換えた */
		xcl_stage_halt(13);
	}
}
