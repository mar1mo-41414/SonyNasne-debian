/* nasne 新カーネルの initramfs の /init (救援ブート S1 版、libc なし)。
 * init_boot.c (本番) を土台に、冒頭へ IP Reset ボタンの判定と救援モードを足したもの。
 *   1. /proc /sys /dev をマウント (本番と同じ)
 *   2. GPIO_G IN bit0 (IP Reset、アクティブ Low) を /dev/mem から読む
 *        押されている → 救援モード (switch_root しない。LED 点滅 + DHCP + dropbear)
 *        押されていない → 本番どおり p3/root.img へ switch_root (以下の手順は init_boot.c と同一)
 * 判定はディスク待ちより前の一回きりで、非押下時の経路には GPIO への書き込みを
 * 一切加えていない (LED を触るのは救援分岐だけ)。
 *
 * -DRESCUE_ALWAYS でビルドすると BKNL(スロット B)用の「常時救援」版になる(ボタン判定も本番起動も持たない)。
 *   BKNL へは、ローダーの IP Reset 分岐か、4段目ブートの A 検証失敗フォールバックで来る。
 *   公開鍵は initramfs に埋め込まず、sys1(sda1)の /nasne-rescue/authorized_keys を起動時に読む(配布版の要件、S1 記録 §9)。
 *
 * ビルド: mipsel-linux-gnu-gcc -nostdlib -static -fno-pic -mno-abicalls -mips32r2 -Os -fno-builtin -e __start -o init init_rescue.c dhcp.c
 */
#define SYS_exit       4001
#define SYS_fork       4002
#define SYS_read       4003
#define SYS_write      4004
#define SYS_open       4005
#define SYS_close      4006
#define SYS_waitpid    4007
#define SYS_execve     4011
#define SYS_chdir      4012
#define SYS_mknod      4014
#define SYS_mount      4021
#define SYS_kill       4037
#define SYS_mkdir      4039
#define SYS_umount2    4052
#define SYS_ioctl      4054
#define SYS_chroot     4061
#define SYS_dup2       4063
#define SYS_reboot     4088
#define SYS_munmap     4091
#define SYS_wait4      4114
#define SYS_nanosleep  4166
#define SYS_bind       4169
#define SYS_recvfrom   4176
#define SYS_sendto     4180
#define SYS_socket     4183
#define SYS_poll       4188
#define SYS_mmap2      4210
#define SYS_stat64     4213

#define MS_RDONLY 1
#define MS_MOVE   8192
#define O_RDWR    2
#define O_RDONLY  0
#define O_WRONLY  1
#define O_LARGEFILE 0x2000	/* MIPS */
#define O_CREAT   0x100		/* MIPS */
#define O_TRUNC   0x200		/* MIPS */
#define LOOP_SET_FD 0x4C00
#define LOOP_CTL_GET_FREE 0x4C82

/* GPIO (SoC レジスタ窓 0x1fff0000 のページ 0x1ffff000 内) */
#define GPIO_PAGE_PHYS 0x1ffff000UL
#define GPIO_G_IN   0xc60UL	/* 0x1ffffc60: bit0 = IP Reset (アクティブ Low) */
#define GPIO_G_OUT  0xc64UL	/* 0x1ffffc64: bit8 = REC LED、bit9 = LAN LED (High で点灯) */
#define GPIO_G_EN   0xc68UL	/* 0x1ffffc68: 出力許可 */
#define LED_REC 0x100UL
#define LED_LAN 0x200UL

#define AF_INET   2
#define AF_PACKET 17
#define SOCK_DGRAM 2
#define SOCK_RAW   3

static long sys6(long n, long a, long b, long c, long d, long e, long f)
{
	register long v0 __asm__("$2") = n;
	register long a0 __asm__("$4") = a;
	register long a1 __asm__("$5") = b;
	register long a2 __asm__("$6") = c;
	register long a3 __asm__("$7") = d;
	__asm__ volatile(
		".set push\n.set noat\n"
		"subu $29,$29,32\n"
		"sw %5,16($29)\n"
		"sw %6,20($29)\n"
		"syscall\n"
		"addu $29,$29,32\n"
		".set pop\n"
		: "+r"(v0), "+r"(a3)
		: "r"(a0), "r"(a1), "r"(a2), "r"(e), "r"(f)
		: "memory", "$1", "$3", "$8", "$9", "$10", "$11", "$12", "$13", "$14", "$15", "$24", "$25", "hi", "lo");
	return a3 ? -v0 : v0;
}

static long kmsg = -1;

static void put(const char *s)
{
	long n = 0;

	if (kmsg < 0)
		return;
	while (s[n])
		n++;
	sys6(SYS_write, kmsg, (long)s, n, 0, 0, 0);
}

static void put_u32(unsigned int v)
{
	char buf[12];
	int i = 11;

	buf[i] = 0;
	if (!v)
		buf[--i] = '0';
	while (v) {
		buf[--i] = '0' + (v % 10);
		v /= 10;
	}
	put(buf + i);
}

static void put_ip(unsigned int ip)	/* ホストバイトオーダを a.b.c.d で出す */
{
	put_u32((ip >> 24) & 255);
	put(".");
	put_u32((ip >> 16) & 255);
	put(".");
	put_u32((ip >> 8) & 255);
	put(".");
	put_u32(ip & 255);
}

static void sleep_ms(long ms)
{
	long ts[2] = { ms / 1000, (ms % 1000) * 1000000L };

	sys6(SYS_nanosleep, (long)ts, 0, 0, 0, 0, 0);
}

static void fail(const char *msg)
{
	put(msg);
	for (;;)
		sleep_ms(60000);
}

static int mount(const char *src, const char *dst, const char *type, unsigned long flags)
{
	return sys6(SYS_mount, (long)src, (long)dst, (long)type, flags, 0, 0);
}

static int exists(const char *path)
{
	long st[32];

	return sys6(SYS_stat64, (long)path, (long)st, 0, 0, 0, 0) == 0;
}

/* ---- GPIO (/dev/mem) ---- */
static volatile unsigned long *gpio_map(void)
{
	long fd, m;

	fd = sys6(SYS_open, (long)"/dev/mem", O_RDWR | 04010000 /*O_SYNC*/, 0, 0, 0, 0);
	if (fd < 0)
		return 0;
	m = sys6(SYS_mmap2, 0, 0x1000, 3 /*PROT_READ|PROT_WRITE*/, 1 /*MAP_SHARED*/,
		 fd, GPIO_PAGE_PHYS >> 12);
	sys6(SYS_close, fd, 0, 0, 0, 0, 0);
	if (m < 0 && m > -4096)
		return 0;
	return (volatile unsigned long *)m;
}

/* IP Reset が押されているか。5 回サンプルして全て Low のときだけ押下と判定する
 * (モーメンタリな接点のノイズで通常起動が救援に化けないように)。 */
static int button_pressed(volatile unsigned long *g)
{
	int i;

	for (i = 0; i < 5; i++) {
		if (g[GPIO_G_IN / 4] & 1UL)
			return 0;
		sleep_ms(40);
	}
	return 1;
}

static void led_set(volatile unsigned long *g, unsigned long bits)
{
	unsigned long e;

	if (!g)
		return;
	e = g[GPIO_G_EN / 4];

	if ((e & (LED_REC | LED_LAN)) != (LED_REC | LED_LAN))
		g[GPIO_G_EN / 4] = e | LED_REC | LED_LAN;
	g[GPIO_G_OUT / 4] = (g[GPIO_G_OUT / 4] & ~(LED_REC | LED_LAN)) | bits;
}

/* ---- ネットワーク (救援用) ---- */
struct ifreq_min {
	char name[16];
	union {
		struct { unsigned short family; char data[14]; } addr;
		short flags;
		int index;
		char pad[24];
	} u;
};				/* sizeof = 40 (ifreq の最小形) */

#define SIOCGIFHWADDR 0x8927
#define SIOCGIFINDEX  0x8933
#define SIOCGIFFLAGS  0x8913
#define SIOCSIFFLAGS  0x8914
#define SIOCSIFADDR   0x8916
#define SIOCSIFNETMASK 0x891c
#define SIOCADDRT     0x890b
#define IFF_UP        0x1
#define IFF_RUNNING   0x40

struct rtentry_min {
	unsigned long pad1;
	struct { unsigned short family; char data[14]; } dst;
	struct { unsigned short family; char data[14]; } gateway;
	struct { unsigned short family; char data[14]; } genmask;
	unsigned short flags;
	short pad2;
	unsigned long pad3;
	unsigned long pad4;
	short metric;
	char *dev;
	unsigned long mtu;
	unsigned long window;
	unsigned short irtt;
};

static void set_addr_bytes(struct ifreq_min *rq, unsigned int ip)
{
	rq->u.addr.family = AF_INET;
	rq->u.addr.data[0] = 0;
	rq->u.addr.data[1] = 0;
	rq->u.addr.data[2] = (char)(ip >> 24);
	rq->u.addr.data[3] = (char)(ip >> 16);
	rq->u.addr.data[4] = (char)(ip >> 8);
	rq->u.addr.data[5] = (char)ip;
}

static void name_copy(char *dst, const char *src)
{
	int i = 0;

	while (src[i] && i < 15) {
		dst[i] = src[i];
		i++;
	}
	dst[i] = 0;
}

/* dhcp.c (パケットの組み立て/解析。検証はホスト側テストで実施) */
#include "dhcp.h"

/* DHCP でアドレスを取り、eth0 に設定する。成功で 0、失敗で -1。
 * 1 回の呼び出しで DISCOVER 最大 4 回 (各 3 秒待ち) まで粘る。 */
static int try_dhcp(void)
{
	static unsigned char frame[1514], rx[2048];
	unsigned char mac[6];
	struct ifreq_min rq;
	struct dhcp_lease lease;
	long ctl, pkt, i;
	unsigned int xid;
	int ifindex, round, len, type;
	struct { int fd; short events, revents; } pfd;

	ctl = sys6(SYS_socket, AF_INET, SOCK_DGRAM, 0, 0, 0, 0);
	if (ctl < 0)
		return -1;
	/* eth0 が現れるまで待つ (最大 30 秒) */
	for (i = 0; i < 30 && !exists("/sys/class/net/eth0"); i++)
		sleep_ms(1000);
	name_copy(rq.name, "eth0");
	if (sys6(SYS_ioctl, ctl, SIOCGIFHWADDR, (long)&rq, 0, 0, 0) < 0)
		goto ng;
	for (i = 0; i < 6; i++)
		mac[i] = (unsigned char)rq.u.addr.data[i];
	name_copy(rq.name, "eth0");
	if (sys6(SYS_ioctl, ctl, SIOCGIFINDEX, (long)&rq, 0, 0, 0) < 0)
		goto ng;
	ifindex = rq.u.index;
	/* リンクを上げる */
	name_copy(rq.name, "eth0");
	if (sys6(SYS_ioctl, ctl, SIOCGIFFLAGS, (long)&rq, 0, 0, 0) < 0)
		goto ng;
	if (!(rq.u.flags & IFF_UP)) {
		rq.u.flags |= IFF_UP | IFF_RUNNING;
		name_copy(rq.name, "eth0");
		sys6(SYS_ioctl, ctl, SIOCSIFFLAGS, (long)&rq, 0, 0, 0);
	}

	pkt = sys6(SYS_socket, AF_PACKET, SOCK_RAW, 0x0300 /* htons(ETH_P_ALL) */, 0, 0, 0);
	if (pkt < 0)
		goto ng;
	{
		struct { unsigned short family, protocol; int ifindex; unsigned short hatype, pkttype; unsigned char halen, addr[8]; } sa;
		int j;

		sa.family = AF_PACKET;
		sa.protocol = 0x0300;
		sa.ifindex = ifindex;
		sa.hatype = 0;
		sa.pkttype = 0;
		sa.halen = 0;
		for (j = 0; j < 8; j++)
			sa.addr[j] = 0;
		if (sys6(SYS_bind, pkt, (long)&sa, sizeof(sa), 0, 0, 0) < 0)
			goto ng2;
	}

	xid = ((unsigned int)mac[3] << 24) | ((unsigned int)mac[4] << 16) |
	      ((unsigned int)mac[5] << 8) | 0x5a;
	for (round = 0; round < 4; round++) {
		struct { unsigned short family, protocol; int ifindex; unsigned short hatype, pkttype; unsigned char halen, addr[8]; } dst;
		int j, tries;

		for (j = 0; j < 6; j++)
			dst.addr[j] = 0xff;
		dst.addr[6] = dst.addr[7] = 0;
		dst.family = AF_PACKET;
		dst.protocol = 0x0008;	/* htons(ETH_P_IP)。SOCK_RAW ではヘッダは自前だが形式どおりに */
		dst.ifindex = ifindex;
		dst.hatype = 1;
		dst.pkttype = 0;
		dst.halen = 6;
		len = dhcp_build_discover(frame, mac, xid);
		if (sys6(SYS_sendto, pkt, (long)frame, len, 0, (long)&dst, sizeof(dst)) < 0)
			continue;
		/* OFFER を 3 秒待つ */
		for (tries = 0; tries < 30; tries++) {
			pfd.fd = (int)pkt;
			pfd.events = 1;	/* POLLIN */
			pfd.revents = 0;
			if (sys6(SYS_poll, (long)&pfd, 1, 100, 0, 0, 0) <= 0)
				continue;
			len = (int)sys6(SYS_recvfrom, pkt, (long)rx, sizeof(rx), 0, 0, 0);
			if (len <= 0)
				continue;
			type = dhcp_parse(rx, len, xid, mac, &lease);
			if (type != 2)
				continue;	/* OFFER 以外は無視 */
			/* REQUEST */
			len = dhcp_build_request(frame, mac, xid, lease.yiaddr, lease.server);
			sys6(SYS_sendto, pkt, (long)frame, len, 0, (long)&dst, sizeof(dst));
			{
				int t2, got = 0;

				for (t2 = 0; t2 < 30 && !got; t2++) {
					pfd.fd = (int)pkt;
					pfd.events = 1;
					pfd.revents = 0;
					if (sys6(SYS_poll, (long)&pfd, 1, 100, 0, 0, 0) <= 0)
						continue;
					len = (int)sys6(SYS_recvfrom, pkt, (long)rx, sizeof(rx), 0, 0, 0);
					if (len <= 0)
						continue;
					type = dhcp_parse(rx, len, xid, mac, &lease);
					if (type == 5)
						got = 1;
					else if (type == 6)
						break;	/* NAK: 最初からやり直す */
				}
				if (!got)
					continue;
			}
			/* アドレス設定 */
			name_copy(rq.name, "eth0");
			set_addr_bytes(&rq, lease.yiaddr);
			sys6(SYS_ioctl, ctl, SIOCSIFADDR, (long)&rq, 0, 0, 0);
			if (lease.mask) {
				name_copy(rq.name, "eth0");
				set_addr_bytes(&rq, lease.mask);
				sys6(SYS_ioctl, ctl, SIOCSIFNETMASK, (long)&rq, 0, 0, 0);
			}
			name_copy(rq.name, "eth0");
			rq.u.flags = IFF_UP | IFF_RUNNING;
			sys6(SYS_ioctl, ctl, SIOCSIFFLAGS, (long)&rq, 0, 0, 0);
			if (lease.router) {
				struct rtentry_min rt;
				int k;

				for (k = 0; k < (int)sizeof(rt); k++)
					((char *)&rt)[k] = 0;
				rt.dst.family = AF_INET;
				rt.gateway.family = AF_INET;
				rt.gateway.data[2] = (char)(lease.router >> 24);
				rt.gateway.data[3] = (char)(lease.router >> 16);
				rt.gateway.data[4] = (char)(lease.router >> 8);
				rt.gateway.data[5] = (char)lease.router;
				rt.genmask.family = AF_INET;
				rt.flags = 0x1 | 0x2;	/* RTF_UP | RTF_GATEWAY */
				rt.dev = "eth0";
				sys6(SYS_ioctl, ctl, SIOCADDRT, (long)&rt, 0, 0, 0);
			}
			put("<6>[rescue] DHCP lease: ip=");
			put_ip(lease.yiaddr);
			put(" mask=");
			put_ip(lease.mask);
			put(" gw=");
			put_ip(lease.router);
			put("\n");
			sys6(SYS_close, pkt, 0, 0, 0, 0, 0);
			sys6(SYS_close, ctl, 0, 0, 0, 0, 0);
			return 0;
		}
		xid++;
	}
ng2:
	sys6(SYS_close, pkt, 0, 0, 0, 0, 0);
ng:
	sys6(SYS_close, ctl, 0, 0, 0, 0, 0);
	return -1;
}

/* ---- 子プロセス ---- */
static char *const child_envp[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin", "HOME=/root", "TERM=linux", 0 };

static long spawn(char *const argv[], int log_to_kmsg)
{
	long pid = sys6(SYS_fork, 0, 0, 0, 0, 0, 0);

	if (pid != 0)
		return pid;
	/* 子: 標準入出力を付け替えて exec */
	{
		long nul = sys6(SYS_open, (long)"/dev/null", O_RDWR, 0, 0, 0, 0);

		if (nul >= 0) {
			sys6(SYS_dup2, nul, 0, 0, 0, 0, 0);
			if (!log_to_kmsg) {
				sys6(SYS_dup2, nul, 1, 0, 0, 0, 0);
				sys6(SYS_dup2, nul, 2, 0, 0, 0, 0);
			}
		}
		if (log_to_kmsg && kmsg >= 0) {
			sys6(SYS_dup2, kmsg, 1, 0, 0, 0, 0);
			sys6(SYS_dup2, kmsg, 2, 0, 0, 0, 0);
		}
	}
	sys6(SYS_execve, (long)argv[0], (long)argv, (long)child_envp, 0, 0, 0);
	sys6(SYS_exit, 127, 0, 0, 0, 0, 0);
	return -1;	/* 到達しない */
}

static int wait_child(long pid)	/* 終了コード (負数: 異常) */
{
	long st[1];
	long r = sys6(SYS_wait4, pid, (long)st, 0, 0, 0, 0);

	if (r < 0)
		return -1;
	return (int)((st[0] >> 8) & 0xff);
}

/* sys1(sda1)の /nasne-rescue/authorized_keys を /root/.ssh/authorized_keys へ写す。成功で 0 */
static int load_keys(void)
{
	static char buf[4096];
	long fd, n, tot = 0, out;
	int rc = -1;

	if (!exists("/dev/sda1"))
		return -1;
	sys6(SYS_mkdir, (long)"/mnt", 0755, 0, 0, 0, 0);
	if (mount("/dev/sda1", "/mnt", "ext4", MS_RDONLY))
		return -1;
	fd = sys6(SYS_open, (long)"/mnt/nasne-rescue/authorized_keys", O_RDONLY, 0, 0, 0, 0);
	if (fd >= 0) {
		while (tot < (long)sizeof(buf) && (n = sys6(SYS_read, fd, (long)buf + tot, sizeof(buf) - tot, 0, 0, 0)) > 0)
			tot += n;
		sys6(SYS_close, fd, 0, 0, 0, 0, 0);
		if (tot > 0) {
			out = sys6(SYS_open, (long)"/root/.ssh/authorized_keys", O_WRONLY | O_CREAT | O_TRUNC, 0600, 0, 0, 0);
			if (out >= 0) {
				if (sys6(SYS_write, out, (long)buf, tot, 0, 0, 0) == tot)
					rc = 0;
				sys6(SYS_close, out, 0, 0, 0, 0, 0);
			}
		}
	}
	sys6(SYS_umount2, (long)"/mnt", 0, 0, 0, 0, 0);
	return rc;
}

/* 予備パスワード(2026-12-18): eth0 の MAC(本体シールと同じ値)から 12 桁の小文字 16 進を作り、
 * RAM 上の /etc/rescue-pw へ書く。dropbear(パッチ版)が、これと照合する。
 * - 救援モード中は鍵ファイルの有無によらず有効。永続化しない(initramfs は RAM)。
 * - 公開の既定パスワードは無い。MAC が読めない/全ゼロなら作らない(= パスワードログインは常に拒否)。
 * - 値はログに出さない。成功で 0 */
static int write_rescue_pw(void)
{
	char buf[64], pw[12];
	long fd, n, i;
	int k = 0, nonzero = 0;

	fd = sys6(SYS_open, (long)"/sys/class/net/eth0/address", O_RDONLY, 0, 0, 0, 0);
	if (fd < 0)
		return -1;
	n = sys6(SYS_read, fd, (long)buf, sizeof(buf) - 1, 0, 0, 0);
	sys6(SYS_close, fd, 0, 0, 0, 0, 0);
	if (n < 17)
		return -1;
	for (i = 0; i < n && k < 12; i++) {
		char c = buf[i];

		if (c == ':')
			continue;
		if (c >= 'A' && c <= 'F')
			c = c - 'A' + 'a';
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
			return -1;
		if (c != '0')
			nonzero = 1;
		pw[k++] = c;
	}
	if (k != 12 || !nonzero)
		return -1;
	sys6(SYS_mkdir, (long)"/etc", 0755, 0, 0, 0, 0);
	fd = sys6(SYS_open, (long)"/etc/rescue-pw", O_WRONLY | O_CREAT | O_TRUNC, 0600, 0, 0, 0);
	if (fd < 0)
		return -1;
	n = sys6(SYS_write, fd, (long)pw, 12, 0, 0, 0);
	sys6(SYS_close, fd, 0, 0, 0, 0, 0);
	return n == 12 ? 0 : -1;
}

/* ---- 救援モード ---- */
#define HOSTKEY "/etc/dropbear/dropbear_ed25519_host_key"

static void rescue_mode(volatile unsigned long *g)
{
	static char *const keygen_argv[] = { "/usr/bin/dropbearkey", "-t", "ed25519", "-f", HOSTKEY, 0 };
	static char *const dropbear_argv[] = { "/usr/sbin/dropbear", "-F", "-r", HOSTKEY, "-p", "22", 0 };
	long dbpid = -1, tick = 0;
	int have_ip = 0, key_tried = 0, keys_ok = 0, pw_ok = 0;

#ifdef RESCUE_ALWAYS
	put("<6>[rescue] BKNL rescue mode (no switch_root)\n");
#else
	put("<6>[rescue] IP Reset pressed: rescue mode (no switch_root)\n");
#endif
	mount("devpts", "/dev/pts", "devpts", 0);

	for (;;) {
		/* LED: 最初の 120 秒は REC と LAN を 250ms ごとに交互点灯
		 * (通常起動では出ないパターン。認識の合図)。
		 * その後は両方点灯で固定し、以後の制御はシェルの led builtin に委ねる */
		if (tick < 480)
			led_set(g, (tick & 1) ? LED_LAN : LED_REC);
		else if (tick == 480) {
			led_set(g, LED_REC | LED_LAN);
			put("<6>[rescue] LED steady on; 'led' builtin takes over\n");
		}

		if (!pw_ok && write_rescue_pw() == 0) {
			pw_ok = 1;
			put("<6>[rescue] fallback password ready (derived from this unit's MAC)\n");
		}
		if (!have_ip) {
			if (try_dhcp() == 0)
				have_ip = 1;
			else
				put("<3>[rescue] DHCP failed, will retry\n");
		}
		if (!exists(HOSTKEY) && !key_tried) {
			long p;

			key_tried = 1;
			put("<6>[rescue] generating dropbear host key\n");
			p = spawn(keygen_argv, 1);
			if (p > 0)
				wait_child(p);
			if (!exists(HOSTKEY))
				put("<3>[rescue] host key generation failed\n");
		}
#ifdef RESCUE_ALWAYS
		/* 公開鍵は sda1 から。ディスクが上がるのを待つ(60 秒で諦めて、鍵なしで dropbear を上げる) */
		if (!keys_ok && (tick & 3) == 0) {
			if (load_keys() == 0) {
				keys_ok = 1;
				put("<6>[rescue] authorized_keys loaded from sys1\n");
			}
		}
		if (dbpid < 0 && exists(HOSTKEY) && (keys_ok || tick >= 240)) {
#else
		(void)keys_ok;
		if (dbpid < 0 && exists(HOSTKEY)) {
#endif
			dbpid = spawn(dropbear_argv, 1);
			if (dbpid > 0)
				put("<6>[rescue] dropbear started\n");
			else
				put("<3>[rescue] dropbear spawn failed\n");
		}
		if (dbpid > 0) {
			long st[1];

			if (sys6(SYS_wait4, dbpid, (long)st, 1 /*WNOHANG*/, 0, 0, 0) == dbpid) {
				put("<3>[rescue] dropbear exited, restarting\n");
				dbpid = -1;
			}
		}
		/* dropbear 以外の子 (dropbear のセッション等は init の子ではない。
		 * ゾンビ防止に、待ち子がいれば回収する) */
		sys6(SYS_wait4, -1, 0, 1 /*WNOHANG*/, 0, 0, 0);
		sleep_ms(250);
		tick++;
	}
}

/* ---- 本番起動 (init_boot.c と同一の手順) ---- */
#ifndef RESCUE_ALWAYS
static void normal_boot(void)
{
	static char *const argv[] = { "/sbin/init", 0 };
	static char *const envp[] = { "HOME=/", "TERM=linux", "PATH=/sbin:/usr/sbin:/bin:/usr/bin", 0 };
	static char loopdev[16] = "/dev/loop0";
	long i, fd, lfd, devn;

	for (i = 0; i < 120 && !exists("/dev/sda3"); i++)
		sleep_ms(1000);
	if (!exists("/dev/sda3"))
		fail("<3>[init] /dev/sda3 が見つかりません\n");
	sys6(SYS_mkdir, (long)"/p3", 0755, 0, 0, 0, 0);
	sys6(SYS_mkdir, (long)"/newroot", 0755, 0, 0, 0, 0);
	if (mount("/dev/sda3", "/p3", "xfs", 0))
		fail("<3>[init] p3(XFS) のマウントに失敗\n");
	if (!exists("/p3/.nasne-debian12/root.img"))
		fail("<3>[init] /p3/.nasne-debian12/root.img がありません\n");

	/* 空きの loop デバイスを探して root.img を結びつける */
	fd = sys6(SYS_open, (long)"/dev/loop-control", O_RDWR, 0, 0, 0, 0);
	devn = fd >= 0 ? sys6(SYS_ioctl, fd, LOOP_CTL_GET_FREE, 0, 0, 0, 0) : 0;
	if (devn < 0)
		devn = 0;
	loopdev[9] = '0' + (devn % 10);
	if (devn >= 10) {
		loopdev[9] = '0' + (devn / 10);
		loopdev[10] = '0' + (devn % 10);
		loopdev[11] = 0;
	}
	lfd = sys6(SYS_open, (long)loopdev, O_RDWR, 0, 0, 0, 0);
	fd = sys6(SYS_open, (long)"/p3/.nasne-debian12/root.img", O_RDWR | O_LARGEFILE, 0, 0, 0, 0);
	if (lfd < 0 || fd < 0 || sys6(SYS_ioctl, lfd, LOOP_SET_FD, fd, 0, 0, 0) < 0)
		fail("<3>[init] loop の設定に失敗\n");
	if (mount(loopdev, "/newroot", "ext4", 0))
		fail("<3>[init] root.img(ext4) のマウントに失敗\n");

	sys6(SYS_mkdir, (long)"/newroot/data", 0755, 0, 0, 0, 0);
	mount("/p3", "/newroot/data", 0, MS_MOVE);
	mount("/dev", "/newroot/dev", 0, MS_MOVE);
	mount("/proc", "/newroot/proc", 0, MS_MOVE);
	mount("/sys", "/newroot/sys", 0, MS_MOVE);
	put("<6>[init] switch_root to Debian 12\n");

	sys6(SYS_chdir, (long)"/newroot", 0, 0, 0, 0, 0);
	mount("/newroot", "/", 0, MS_MOVE);
	sys6(SYS_chroot, (long)".", 0, 0, 0, 0, 0);
	sys6(SYS_chdir, (long)"/", 0, 0, 0, 0, 0);
	sys6(SYS_execve, (long)"/sbin/init", (long)argv, (long)envp, 0, 0, 0);
	fail("<3>[init] /sbin/init の exec に失敗\n");
}
#endif

void __start_c(long *sp)
{
	volatile unsigned long *g;

	(void)sp;
	sys6(SYS_mkdir, (long)"/proc", 0755, 0, 0, 0, 0);
	sys6(SYS_mkdir, (long)"/sys", 0755, 0, 0, 0, 0);
	sys6(SYS_mkdir, (long)"/dev", 0755, 0, 0, 0, 0);
	mount("proc", "/proc", "proc", 0);
	mount("sysfs", "/sys", "sysfs", 0);
	mount("devtmpfs", "/dev", "devtmpfs", 0);
	kmsg = sys6(SYS_open, (long)"/dev/kmsg", 1, 0, 0, 0, 0);
	put("<6>[init] start\n");

#ifdef RESCUE_ALWAYS
	g = gpio_map();		/* LED 用。読めなくても救援は続ける */
	rescue_mode(g);		/* 戻らない */
#else
	/* ボタン判定: ディスク待ちの前に一回だけ読む。読めなければ通常起動に倒す */
	g = gpio_map();
	if (g) {
		if (button_pressed(g))
			rescue_mode(g);	/* 戻らない */
		sys6(SYS_munmap, (long)g, 0x1000, 0, 0, 0, 0);
	} else {
		put("<3>[init] /dev/mem を開けず、ボタン判定を省略\n");
	}
	normal_boot();
#endif
}

__asm__(".globl __start\n__start:\n\tmove $4, $29\n\tli $2, -16\n\tand $29, $29, $2\n\tsubu $29, $29, 32\n\tjal __start_c\n\tnop\n");
