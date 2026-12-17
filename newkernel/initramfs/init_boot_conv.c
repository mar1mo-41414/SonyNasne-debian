/* nasne 変換用 6.12 カーネルの initramfs の /init(libc なし、静的)。
 * init_boot.c(#142、現行本番 init)を書き換えずに並行開発するための変換対応版。
 *
 * 根拠: docs/claude/2026-11-12-debian-dlm-from-scratch-design.md §7
 * 「変換用カーネルの init 仕様」(feasibility 条件6 の具体化)。
 * 現行 init_boot.c は失敗時すべて fail-stop(kmsg 出力+無限 sleep)で
 * フォールバック分岐を持たない。本ファイルは次の分岐を追加する:
 *
 *   分岐1a (最優先、2026-12-18 追加): p3(sda3) が ext4 で、/sbin/init と完了の印(/etc/nasne-rootfs-ready。
 *          インストーラーが最後に置く)が在れば、それを直接 / として Debian へ switch_root(loop なし。p3 全体が Debian のルート)。
 *   分岐1 (旧形式): p3(sda3, XFS) の /.nasne-debian12/root.img が
 *          在れば loop+ext4 でマウントして Debian へ switch_root。
 *   分岐1.5 (追加の優先分岐): 外部 initrd として渡された自前 miniroot の init が
 *          MINIROOT_INIT_PATH に存在すれば、分岐2 より優先してそれを exec する。
 *          - 配置パスは非衝突パス /sbin/miniroot-init とする(下の定数)。
 *            理由: カーネルは組込み initramfs を展開した後に外部 initrd を
 *            上書き展開する(init/initramfs.c do_populate_rootfs)。
 *            miniroot 側が /init を含むと組込み /init(本ファイル)が上書き
 *            されてしまうため、miniroot の init は組込み initramfs と
 *            衝突しないパスに置き、本 init が存在チェックして exec する。
 *          - 2026-12-18(R8): E34 によりローダーは 6.12 へ rd_* を渡さない。そこで miniroot の本体(nminit)
 *            は外部 initrd ではなく、この組込み initramfs の /sbin/miniroot-init として入れる
 *            (mk_root.sh conv の MINIROOT_INIT)。これで分岐 1.5 が外部 initrd なしで成立する。
 *          - (旧)前提: 外部 initrd がそもそも展開されるには prom.c が rd_start/
 *            rd_size をカーネルへ渡す必要がある(現行 prom.c は捨てている。
 *            prom 調査報告を参照)。prom 未パッチの環境ではこのパスは
 *            常に不在となり、分岐は無害にスキップされる。
 *          - 優先順位は「分岐1 > 分岐1.5 > 分岐2」とする。仕様が要求する
 *            のは「分岐2 より優先」であり、root.img がある定常状態で
 *            miniroot が常駐する RFS 構成に将来なっても Debian 起動を
 *            妨げないため、分岐1 の後ろに置く。
 *   分岐2: root.img が無ければ sys2(sda2) をマウントし、その /sbin/init へ
 *          switch_root する(=インストーラ rootfs の再実行。冪等なので
 *          回復動作になる。docs/16 / stage1 の実績経路)。
 *   分岐3: sys2 も無効なら、診断情報(各候補の有無、/proc/cmdline、
 *          /proc/mounts)を kmsg へ出して停止する。次回リセットで
 *          ローダ→BKNL→miniroot→インストーラの回復チェーンが働く前提。
 *
 * 現行版からのもう一つの変更: 分岐1 の途中失敗(loop 設定・ext4 マウント
 * 失敗)でも即 fail-stop せず、分岐1.5/分岐2 の回復経路を試してから
 * 分岐3 に落とす。
 *
 * ビルド: mipsel-linux-gnu-gcc -nostdlib -static -fno-pic -mno-abicalls -mips32r2 -Os -fno-builtin -e __start -o init init_boot_conv.c
 * (init_boot.c と同一。mk_root.sh の boot モードは init_boot.c 固定なので、
 *  変換用 initramfs を作るときは mk_root.sh 相当の手順で本ファイルを
 *  コンパイルして root_boot 相当のツリーの /init に置くこと)
 */
#define SYS_read       4003
#define SYS_write      4004
#define SYS_open       4005
#define SYS_close      4006
#define SYS_execve     4011
#define SYS_chdir      4012
#define SYS_mount      4021
#define SYS_mkdir      4039
#define SYS_umount2    4052
#define SYS_ioctl      4054
#define SYS_chroot     4061
#define SYS_nanosleep  4166
#define SYS_stat64     4213
#define SYS_lstat64    4214

#define MS_RDONLY 1
#define MS_MOVE   8192
#define O_RDWR    2
#define O_LARGEFILE 0x2000	/* MIPS。loop の裏ファイルが 2GiB を超える場合に必須(init_boot.c と同じ) */
#define LOOP_SET_FD 0x4C00
#define LOOP_CTL_GET_FREE 0x4C82

/* ---- 配置パス定数(報告・他文書から参照される契約) ---- */
#define P3_DEV        "/dev/sda3"
#define P3_MNT        "/p3"
#define ROOT_IMG      "/p3/.nasne-debian12/root.img"
#define NEWROOT       "/newroot"
/* 外部 initrd の自前 miniroot init の配置パス(非衝突パス)。miniroot 側は
 * このパスに init 本体(バイナリ。PID 1 として exec される)を置くこと */
#define MINIROOT_INIT_PATH "/sbin/miniroot-init"
#define SYS2_DEV      "/dev/sda2"
#define SYS2_INIT_REL "/sbin/init"	/* SYS2 を NEWROOT にマウントしてから判定 */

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

/* 10進数も kmsg へ(マウント成否などの診断用) */
static void put_dec(const char *label, long v)
{
	char buf[40];
	long i = 0, j;
	unsigned long u;

	put(label);
	if (v < 0) {
		put("-");
		u = (unsigned long)(-v);
	} else {
		u = (unsigned long)v;
	}
	if (!u)
		buf[i++] = '0';
	while (u) {
		buf[i++] = '0' + (u % 10);
		u /= 10;
	}
	for (j = 0; j < i / 2; j++) {
		char t = buf[j];
		buf[j] = buf[i - 1 - j];
		buf[i - 1 - j] = t;
	}
	buf[i++] = '\n';
	buf[i] = 0;
	put(buf);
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

static int umount(const char *dst)
{
	return sys6(SYS_umount2, (long)dst, 0, 0, 0, 0, 0);
}

static int exists(const char *path)
{
	long st[32];

	return sys6(SYS_stat64, (long)path, (long)st, 0, 0, 0, 0) == 0;
}

/* シンボリックリンクそのものの有無(リンク先は辿らない)。NEWROOT の /sbin/init は絶対パスのリンク
 * (/lib/systemd/systemd)なので、stat だと initramfs 側のパスで解決されて「無い」になる(2026-12-18 実機で踏んだ) */
static int exists_l(const char *path)
{
	long st[32];

	return sys6(SYS_lstat64, (long)path, (long)st, 0, 0, 0, 0) == 0;
}

/* ファイルの中身をそのまま kmsg へ流す(分岐3 の診断用) */
static void dump_file(const char *path)
{
	static char buf[512];
	long fd, n;

	put("<6>[init-conv] --- dump ");
	put(path);
	put(" ---\n");
	fd = sys6(SYS_open, (long)path, 0, 0, 0, 0, 0);
	if (fd < 0) {
		put("<6>[init-conv] (open failed)\n");
		return;
	}
	while ((n = sys6(SYS_read, fd, (long)buf, sizeof(buf), 0, 0, 0)) > 0)
		sys6(SYS_write, kmsg, (long)buf, n, 0, 0, 0);
	sys6(SYS_close, fd, 0, 0, 0, 0, 0);
	put("\n<6>[init-conv] --- end dump ---\n");
}

/* NEWROOT にマウント済みの root へ switch_root して /sbin/init を exec する。
 * /dev /proc /sys を NEWROOT 配下へ移動する。exec に失敗したら戻る。 */
static void switch_root_and_exec(void)
{
	static char *const argv[] = { "/sbin/init", 0 };
	static char *const envp[] = { "HOME=/", "TERM=linux", "PATH=/sbin:/usr/sbin:/bin:/usr/bin", 0 };

	mount("/dev", "/newroot/dev", 0, MS_MOVE);
	mount("/proc", "/newroot/proc", 0, MS_MOVE);
	mount("/sys", "/newroot/sys", 0, MS_MOVE);
	sys6(SYS_chdir, (long)"/newroot", 0, 0, 0, 0, 0);
	mount("/newroot", "/", 0, MS_MOVE);
	sys6(SYS_chroot, (long)".", 0, 0, 0, 0, 0);
	sys6(SYS_chdir, (long)"/", 0, 0, 0, 0, 0);
	sys6(SYS_execve, (long)"/sbin/init", (long)argv, (long)envp, 0, 0, 0);
	put("<3>[init-conv] /sbin/init の exec に失敗\n");
}

/* 分岐3: 診断を出して停止する */
static void diag_fail(void)
{
	put("<3>[init-conv] no bootable target: diagnostics follow\n");
	put_dec("<6>[init-conv] exists /dev/sda1 = ", exists("/dev/sda1"));
	put_dec("<6>[init-conv] exists /dev/sda2 = ", exists("/dev/sda2"));
	put_dec("<6>[init-conv] exists /dev/sda3 = ", exists("/dev/sda3"));
	put_dec("<6>[init-conv] exists root.img = ", exists(ROOT_IMG));
	put_dec("<6>[init-conv] exists miniroot-init = ", exists(MINIROOT_INIT_PATH));
	dump_file("/proc/cmdline");
	dump_file("/proc/mounts");
	fail("<3>[init-conv] stopped (branch3). recovery chain on next reset: loader -> BKNL -> miniroot -> installer\n");
}

void __start_c(long *sp)
{
	static char loopdev[16] = "/dev/loop0";
	long i, fd, lfd, devn;
	int p3_mounted = 0;

	(void)sp;
	sys6(SYS_mkdir, (long)"/proc", 0755, 0, 0, 0, 0);
	sys6(SYS_mkdir, (long)"/sys", 0755, 0, 0, 0, 0);
	sys6(SYS_mkdir, (long)"/dev", 0755, 0, 0, 0, 0);
	mount("proc", "/proc", "proc", 0);
	mount("sysfs", "/sys", "sysfs", 0);
	mount("devtmpfs", "/dev", "devtmpfs", 0);
	kmsg = sys6(SYS_open, (long)"/dev/kmsg", 1, 0, 0, 0, 0);
	put("<6>[init-conv] start (conversion init, design 2026-11-12 sec.7)\n");

	sys6(SYS_mkdir, (long)"/p3", 0755, 0, 0, 0, 0);
	sys6(SYS_mkdir, (long)"/newroot", 0755, 0, 0, 0, 0);

	/* ---------- 分岐1: Debian ---------- */
	for (i = 0; i < 120 && !exists("/dev/sda3"); i++)
		sleep_ms(1000);
	if (!exists("/dev/sda3")) {
		put("<3>[init-conv] /dev/sda3 not found; trying fallback branches\n");
		goto fallback;
	}
	/* 分岐1a: p3 そのものが Debian の ext4 ルート。マウントが ext4 で通り /sbin/init が在れば、そのまま switch_root。
	 * 通らなければ(XFS のまま、または中途半端な書き込み)旧形式・回復経路へ進む。ここでは p3 を一切書き換えない */
	if (mount("/dev/sda3", "/newroot", "ext4", 0) == 0) {
		/* 完了の印(インストーラーが最後に置く)が無い p3 は、書き込み途中かもしれないので Debian として起動しない */
		if (exists_l("/newroot/sbin/init") && exists("/newroot/etc/nasne-rootfs-ready")) {
			put("<6>[init-conv] switch_root to Debian 12 (branch1a: p3 is the root)\n");
			switch_root_and_exec();
			put("<3>[init-conv] Debian switch_root failed; trying fallback branches\n");
			goto fallback;
		}
		put("<3>[init-conv] p3 is ext4 but not a finished install (no /sbin/init or ready marker); trying fallback branches\n");
		umount("/newroot");
		goto fallback;
	}
	if (mount("/dev/sda3", "/p3", "xfs", 0)) {
		put("<3>[init-conv] p3(XFS) mount failed; trying fallback branches\n");
		goto fallback;
	}
	p3_mounted = 1;
	if (!exists(ROOT_IMG)) {
		put("<6>[init-conv] root.img not present; trying fallback branches\n");
		goto fallback;
	}

	/* 空きの loop デバイスを探して root.img を結びつける(init_boot.c と同一) */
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
	fd = sys6(SYS_open, (long)ROOT_IMG, O_RDWR | O_LARGEFILE, 0, 0, 0, 0);
	if (lfd < 0 || fd < 0 || sys6(SYS_ioctl, lfd, LOOP_SET_FD, fd, 0, 0, 0) < 0) {
		put("<3>[init-conv] loop setup failed; trying fallback branches\n");
		goto fallback;
	}
	if (mount(loopdev, "/newroot", "ext4", 0)) {
		put("<3>[init-conv] root.img(ext4) mount failed; trying fallback branches\n");
		umount("/newroot");
		goto fallback;
	}
	sys6(SYS_mkdir, (long)"/newroot/data", 0755, 0, 0, 0, 0);
	mount("/p3", "/newroot/data", 0, MS_MOVE);
	p3_mounted = 0;	/* /p3 は /newroot/data へ移動済み */
	put("<6>[init-conv] switch_root to Debian 12 (branch1: root.img)\n");
	switch_root_and_exec();
	/* exec 失敗時は回復経路へ */
	put("<3>[init-conv] Debian switch_root failed; trying fallback branches\n");

fallback:
	/* 回復経路(miniroot・インストーラー)へ進む前に、p3 を外しておく。マウントが残ったままだと、インストーラーが p3 を
	 * 書き換えるときに「使用中」になる(2026-12-18 実機で踏んだ) */
	if (p3_mounted) {
		umount("/p3");
		p3_mounted = 0;
	}
	/* ---------- 分岐1.5: 外部 initrd の自前 miniroot init ---------- */
	if (exists(MINIROOT_INIT_PATH)) {
		static char *const m_argv[] = { MINIROOT_INIT_PATH, 0 };
		static char *const m_envp[] = { "HOME=/", "TERM=linux", "PATH=/sbin:/usr/sbin:/bin:/usr/bin", 0 };

		put("<6>[init-conv] exec miniroot init (branch1.5): " MINIROOT_INIT_PATH "\n");
		sys6(SYS_execve, (long)MINIROOT_INIT_PATH, (long)m_argv, (long)m_envp, 0, 0, 0);
		put("<3>[init-conv] miniroot init exec failed; trying sys2 (branch2)\n");
	}

	/* ---------- 分岐2: sys2 の /sbin/init へ switch_root ---------- */
	for (i = 0; i < 30 && !exists("/dev/sda2"); i++)
		sleep_ms(1000);
	if (exists("/dev/sda2")) {
		/* sys2 の実ファイルシステムは ext3(1GB、docs/02)。保険で ext4/ext2 も試す */
		if (mount("/dev/sda2", "/newroot", "ext3", 0) &&
		    mount("/dev/sda2", "/newroot", "ext4", 0) &&
		    mount("/dev/sda2", "/newroot", "ext2", 0)) {
			put("<3>[init-conv] sys2 mount failed (ext3/ext4/ext2)\n");
		} else if (!exists("/newroot" SYS2_INIT_REL)) {
			put("<3>[init-conv] sys2 has no /sbin/init; invalid installer rootfs\n");
			umount("/newroot");
		} else {
			put("<6>[init-conv] switch_root to sys2 installer rootfs (branch2)\n");
			if (p3_mounted) {
				umount("/p3");
				p3_mounted = 0;
			}
			switch_root_and_exec();
			put("<3>[init-conv] sys2 switch_root failed\n");
		}
	} else {
		put("<3>[init-conv] /dev/sda2 not found; sys2 branch unavailable\n");
	}

	/* ---------- 分岐3: 診断して停止 ---------- */
	diag_fail();
}

__asm__(".globl __start\n__start:\n\tmove $4, $29\n\tli $2, -16\n\tand $29, $29, $2\n\tsubu $29, $29, 32\n\tjal __start_c\n\tnop\n");
