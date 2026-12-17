/* rescue_sh.c — nasne 救援ブート S1 用の最小シェル (libc なし、単体静的)。
 * dropbear のログインシェル (/bin/sh) として initramfs 内で動く。
 * 目的は復旧作業: ファイル操作、マウント (XFS/ext4)、loop、MTD の読み書き
 * (書き込みは KNL スロット A の範囲だけに制限)、LED、再起動。
 * ビルド: mipsel-linux-gnu-gcc -nostdlib -static -fno-pic -mno-abicalls -mips32r2 -Os -fno-builtin -e __start -o sh rescue_sh.c
 */
#define SYS_exit       4001
#define SYS_fork       4002
#define SYS_read       4003
#define SYS_write      4004
#define SYS_open       4005
#define SYS_close      4006
#define SYS_waitpid    4007
#define SYS_link       4009
#define SYS_unlink     4010
#define SYS_execve     4011
#define SYS_chdir      4012
#define SYS_mknod      4014
#define SYS_chmod      4015
#define SYS_lseek      4019
#define SYS_getpid     4020
#define SYS_mount      4021
#define SYS_getuid     4024
#define SYS_sync       4036
#define SYS_kill       4037
#define SYS_rename     4038
#define SYS_mkdir      4039
#define SYS_rmdir      4040
#define SYS_pipe       4042
#define SYS_brk        4045
#define SYS_umount2    4052
#define SYS_ioctl      4054
#define SYS_fcntl      4055
#define SYS_dup2       4063
#define SYS_symlink    4083
#define SYS_readlink   4085
#define SYS_reboot     4088
#define SYS_munmap     4091
#define SYS_ftruncate  4093
#define SYS_statfs     4099
#define SYS_syslog     4103
#define SYS_wait4      4114
#define SYS_fsync      4118
#define SYS_uname      4122
#define SYS_nanosleep  4166
#define SYS_socket     4183
#define SYS_poll       4188
#define SYS_pread64    4200
#define SYS_pwrite64   4201
#define SYS_chown      4202
#define SYS_getcwd     4203
#define SYS_mmap2      4210
#define SYS_stat64     4213
#define SYS_getdents64 4219
#define SYS_exit_group 4246
#define SYS_statx      4366

#define O_RDONLY   0
#define O_WRONLY   1
#define O_RDWR     2
#define O_CREAT    0400	/* MIPS (x86 の 0100 では作成できない) */
#define O_TRUNC    01000
#define O_APPEND   010	/* MIPS (x86 の 02000 は O_EXCL) */
#define O_NONBLOCK 0200	/* MIPS (x86 の 04000 は O_NOCTTY) */
#define O_LARGEFILE 0x2000	/* MIPS */

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

#define F_GETFL 3
#define F_SETFL 4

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

/* pread64/pwrite64 の MIPS o32 ABI: 64bit オフセットは偶数スロット
 * から始まるペアで渡す。fd/buf/count が a0-a2 を占めるため a3 は
 * パディング (0) で、オフセット本体はスタック 16($sp)=lo /
 * 20($sp)=hi に置く。オフセットを sys6 の第4引数 (a3) に入れると
 * カーネルに無視され、常にオフセット 0 になる (欠陥3 の原因)。 */
static long xpread64(long fd, void *buf, long count, unsigned long long off)
{
	return sys6(SYS_pread64, fd, (long)buf, count, 0,
		    (long)(unsigned long)off,
		    (long)(unsigned long)(off >> 32));
}

static long xpwrite64(long fd, const void *buf, long count, unsigned long long off)
{
	return sys6(SYS_pwrite64, fd, (long)buf, count, 0,
		    (long)(unsigned long)off,
		    (long)(unsigned long)(off >> 32));
}

/* ---- 64bit 算術ヘルパ (libgcc を混ぜないための自前実装) ---- */
unsigned long long __udivdi3(unsigned long long n, unsigned long long d)
{
	unsigned long long q = 0, r = 0;
	int i;

	if (d == 0)
		return ~0ULL;
	for (i = 63; i >= 0; i--) {
		r = (r << 1) | ((n >> i) & 1ULL);
		if (r >= d) {
			r -= d;
			q |= 1ULL << i;
		}
	}
	return q;
}

unsigned long long __umoddi3(unsigned long long n, unsigned long long d)
{
	unsigned long long r = 0;
	int i;

	if (d == 0)
		return n;
	for (i = 63; i >= 0; i--) {
		r = (r << 1) | ((n >> i) & 1ULL);
		if (r >= d)
			r -= d;
	}
	return r;
}

long long __divdi3(long long n, long long d)
{
	int neg = 0;
	unsigned long long un, ud, q;

	if (n < 0) {
		neg = !neg;
		un = (unsigned long long)(-n);
	} else
		un = (unsigned long long)n;
	if (d < 0) {
		neg = !neg;
		ud = (unsigned long long)(-d);
	} else
		ud = (unsigned long long)d;
	q = __udivdi3(un, ud);
	return neg ? -(long long)q : (long long)q;
}

long long __moddi3(long long n, long long d)
{
	unsigned long long un, ud, r;

	if (n < 0)
		un = (unsigned long long)(-n);
	else
		un = (unsigned long long)n;
	if (d < 0)
		ud = (unsigned long long)(-d);
	else
		ud = (unsigned long long)d;
	r = __umoddi3(un, ud);
	return n < 0 ? -(long long)r : (long long)r;
}

/* 64bit シフトはコンパイラが __lshrdi3 等への libcall に展開する。
 * ヘルパ内で 64bit シフト演算子を使うと自己再帰でスタックを
 * 使い切る (sha256sum 等が SIGSEGV で落ちた原因)。
 * 32bit ハーフ同士の演算だけで実装する。 */
static unsigned long long u64_make(unsigned int lo, unsigned int hi)
{
	union {
		unsigned long long u;
		unsigned int w[2];
	} x;

	x.w[0] = lo;
	x.w[1] = hi;
	return x.u;
}

unsigned long long __lshrdi3(unsigned long long v, int n)
{
	union {
		unsigned long long u;
		unsigned int w[2];
	} x;
	unsigned int lo, hi;

	if (n <= 0)
		return v;
	if (n >= 64)
		return 0;
	x.u = v;
	lo = x.w[0];
	hi = x.w[1];
	if (n >= 32)
		return u64_make(hi >> (n - 32), 0);
	return u64_make((lo >> n) | (hi << (32 - n)), hi >> n);
}

unsigned long long __ashldi3(unsigned long long v, int n)
{
	union {
		unsigned long long u;
		unsigned int w[2];
	} x;
	unsigned int lo, hi;

	if (n <= 0)
		return v;
	if (n >= 64)
		return 0;
	x.u = v;
	lo = x.w[0];
	hi = x.w[1];
	if (n >= 32)
		return u64_make(0, lo << (n - 32));
	return u64_make(lo << n, (hi << n) | (lo >> (32 - n)));
}

long long __ashrdi3(long long v, int n)
{
	union {
		long long s;
		unsigned int w[2];
	} x;
	unsigned int lo;
	int shi;

	if (n <= 0)
		return v;
	if (n >= 64)
		return v < 0 ? -1 : 0;
	x.s = v;
	lo = x.w[0];
	shi = (int)x.w[1];
	if (n >= 32)
		return (long long)u64_make((unsigned int)(shi >> (n - 32)),
					    (unsigned int)(shi >> 31));
	return (long long)u64_make((lo >> n) | ((unsigned int)shi << (32 - n)),
					   (unsigned int)(shi >> n));
}

/* ---- 基本ヘルパ (コンパイラが参照する名前は非 static で用意する) ---- */
void *memcpy(void *d, const void *s, unsigned long n)
{
	unsigned char *dd = d;
	const unsigned char *ss = s;
	while (n--)
		*dd++ = *ss++;
	return d;
}

void *memset(void *d, int c, unsigned long n)
{
	unsigned char *dd = d;
	while (n--)
		*dd++ = (unsigned char)c;
	return d;
}

void *memmove(void *d, const void *s, unsigned long n)
{
	unsigned char *dd = d;
	const unsigned char *ss = s;

	if (dd == ss)
		return d;
	if (dd < ss) {
		while (n--)
			*dd++ = *ss++;
	} else {
		dd += n;
		ss += n;
		while (n--)
			*--dd = *--ss;
	}
	return d;
}

int memcmp(const void *a, const void *b, unsigned long n)
{
	const unsigned char *aa = a, *bb = b;
	while (n--) {
		if (*aa != *bb)
			return (int)*aa - (int)*bb;
		aa++;
		bb++;
	}
	return 0;
}

unsigned long strlen(const char *s)
{
	unsigned long n = 0;
	while (s[n])
		n++;
	return n;
}

static int slen(const char *s)
{
	return (int)strlen(s);
}

static char *scpy(char *d, const char *s)
{
	while ((*d++ = *s++))
		;
	return d - 1;
}

static int scmp(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return (unsigned char)*a - (unsigned char)*b;
}

static int sncmp(const char *a, const char *b, int n)
{
	while (n-- > 0) {
		if (*a != *b || !*a)
			return (unsigned char)*a - (unsigned char)*b;
		a++;
		b++;
	}
	return 0;
}

static const char *schr(const char *s, int c)
{
	while (*s) {
		if (*s == c)
			return s;
		s++;
	}
	return 0;
}

static int sstarts(const char *s, const char *pfx)
{
	return sncmp(s, pfx, slen(pfx)) == 0;
}

static int satol(const char *s, long *out)
{
	long v = 0;
	int neg = 0, any = 0, base = 10;

	if (*s == '-') {
		neg = 1;
		s++;
	} else if (*s == '+')
		s++;
	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
		base = 16;
		s += 2;
	} else if (s[0] == '0' && s[1])
		base = 8;
	for (;;) {
		int d;
		if (*s >= '0' && *s <= '9')
			d = *s - '0';
		else if (base == 16 && *s >= 'a' && *s <= 'f')
			d = *s - 'a' + 10;
		else if (base == 16 && *s >= 'A' && *s <= 'F')
			d = *s - 'A' + 10;
		else
			break;
		if (d >= base)
			break;
		v = v * base + d;
		any = 1;
		s++;
	}
	if (!any)
		return -1;
	*out = neg ? -v : v;
	return 0;
}

/* dd などのサイズ指定 (接尾辞 k/K=1024, M=1024^2, G=1024^3) 付き */
static int satosz(const char *s, unsigned long long *out)
{
	long v;
	unsigned long long m = 1;
	int l;

	if (satol(s, &v) < 0 || v < 0)
		return -1;
	l = slen(s);
	if (l > 0) {
		char c = s[l - 1];
		if (c == 'k' || c == 'K')
			m = 1024ULL;
		else if (c == 'M')
			m = 1024ULL * 1024;
		else if (c == 'G')
			m = 1024ULL * 1024 * 1024;
	}
	*out = (unsigned long long)v * m;
	return 0;
}

/* ---- 簡易 malloc (mmap2 のアリーナ + 先頭フィットのフリーリスト) ---- */
struct blk {
	unsigned long size;	/* ヘッダ込みの総サイズ (8 の倍数)。最下位ビット=使用中 */
	struct blk *next;	/* フリーリスト (空きのとき) */
};

static struct blk *free_list;

static void *xmalloc(unsigned long n)
{
	struct blk **pp, *b;
	unsigned long need;

	if (!n)
		n = 8;
	need = (n + sizeof(struct blk) + 7) & ~7UL;
	for (pp = &free_list; *pp; pp = &(*pp)->next) {
		b = *pp;
		if ((b->size & ~1UL) >= need) {
			unsigned long total = b->size & ~1UL;

			if (total - need >= sizeof(struct blk) + 16) {
				struct blk *nb = (struct blk *)((char *)b + need);

				nb->size = total - need;
				nb->next = b->next;
				*pp = nb;
				b->size = need;
			} else {
				*pp = b->next;
			}
			b->size |= 1;
			return (char *)b + sizeof(struct blk);
		}
	}
	{
		unsigned long chunk = (need + 65535) & ~65535UL;
		long m = sys6(SYS_mmap2, 0, chunk, 3, 0x802 /*MAP_PRIVATE|MAP_ANONYMOUS (MIPS)*/, -1, 0);

		if (m < 0 && m > -4096)
			return 0;
		b = (struct blk *)m;
		b->size = chunk;
		b->next = free_list;
		free_list = b;
		return xmalloc(n);
	}
}

static void xfree(void *p)
{
	struct blk *b;

	if (!p)
		return;
	b = (struct blk *)((char *)p - sizeof(struct blk));
	b->size &= ~1UL;
	b->next = free_list;
	free_list = b;
}

static char *xstrdup(const char *s)
{
	int n = slen(s) + 1;
	char *p = xmalloc(n);

	if (p)
		memcpy(p, s, n);
	return p;
}

/* ---- 出力 (printf 級の最小実装) ---- */
static void wfd(int fd, const char *s, int n)
{
	while (n > 0) {
		long r = sys6(SYS_write, fd, (long)s, n, 0, 0, 0);

		if (r <= 0)
			return;
		s += r;
		n -= (int)r;
	}
}

static void wrs(const char *s)
{
	wfd(1, s, slen(s));
}

static void ers(const char *s)
{
	wfd(2, s, slen(s));
}

static void u64str(char *buf, unsigned long long v, int base, int upper)
{
	char tmp[24];
	int i = 0, j = 0;
	const char *dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";

	if (!v)
		tmp[i++] = '0';
	while (v) {
		tmp[i++] = dig[v % (unsigned)base];
		v /= (unsigned)base;
	}
	while (i > 0)
		buf[j++] = tmp[--i];
	buf[j] = 0;
}

static void outf(int fd, const char *fmt, ...)
{
	__builtin_va_list ap;

	__builtin_va_start(ap, fmt);
	while (*fmt) {
		char numbuf[28];
		const char *p = fmt;
		int neg = 0, zero = 0, width = 0, lng = 0;
		char conv;

		while (*p && *p != '%')
			p++;
		wfd(fd, fmt, (int)(p - fmt));
		if (!*p)
			break;
		p++;		/* '%' */
		if (*p == '%') {
			wfd(fd, "%", 1);
			fmt = p + 1;
			continue;
		}
		if (*p == '-') {
			neg = 1;
			p++;
		}
		if (*p == '0') {
			zero = 1;
			p++;
		}
		while (*p >= '0' && *p <= '9') {
			width = width * 10 + (*p - '0');
			p++;
		}
		if (*p == 'l') {
			lng = 1;
			p++;
			if (*p == 'l') {
				lng = 2;
				p++;
			}
		}
		conv = *p ? *p++ : 0;
		fmt = p;
		if (conv == 's') {
			const char *s = __builtin_va_arg(ap, const char *);
			int l, pad;

			if (!s)
				s = "(null)";
			l = slen(s);
			pad = width > l ? width - l : 0;
			if (!neg)
				while (pad-- > 0)
					wfd(fd, " ", 1);
			wfd(fd, s, l);
			while (pad-- > 0)
				wfd(fd, " ", 1);
		} else if (conv == 'c') {
			char ch = (char)__builtin_va_arg(ap, int);

			wfd(fd, &ch, 1);
		} else if (conv == 'd' || conv == 'i' || conv == 'u' || conv == 'x' || conv == 'X') {
			unsigned long long v;
			int isneg = 0, l, pad;
			char sign = 0;

			if (conv == 'd' || conv == 'i') {
				long long sv;

				if (lng == 2)
					sv = __builtin_va_arg(ap, long long);
				else if (lng == 1)
					sv = __builtin_va_arg(ap, long);
				else
					sv = __builtin_va_arg(ap, int);
				if (sv < 0) {
					isneg = 1;
					v = (unsigned long long)(-sv);
				} else
					v = (unsigned long long)sv;
			} else {
				if (lng == 2)
					v = __builtin_va_arg(ap, unsigned long long);
				else if (lng == 1)
					v = __builtin_va_arg(ap, unsigned long);
				else
					v = __builtin_va_arg(ap, unsigned int);
			}
			u64str(numbuf, v, (conv == 'x' || conv == 'X') ? 16 : 10, conv == 'X');
			l = slen(numbuf) + (isneg ? 1 : 0);
			pad = width > l ? width - l : 0;
			if (isneg)
				sign = '-';
			if (!neg && !zero)
				while (pad-- > 0)
					wfd(fd, " ", 1);
			if (sign)
				wfd(fd, &sign, 1);
			if (!neg && zero)
				while (pad-- > 0)
					wfd(fd, "0", 1);
			wfd(fd, numbuf, slen(numbuf));
			while (pad-- > 0)
				wfd(fd, " ", 1);
		} else if (conv) {
			wfd(fd, &conv, 1);
		}
	}
	__builtin_va_end(ap);
}

static void die_oom(void)
{
	ers("rsh: out of memory\n");
	sys6(SYS_exit_group, 127, 0, 0, 0, 0, 0);
}

static void *xmalloc_z(unsigned long n)
{
	void *p = xmalloc(n);

	if (!p)
		die_oom();
	return p;
}

/* ---- 環境変数 ---- */
#define MAXENV 64
static char *g_env[MAXENV];
static int g_envn;
static char *g_argv0 = "sh";
static int g_status;		/* $? */
static int g_interactive;	/* stdin が端末 */
static int g_in_child;		/* パイプラインの子で実行中 (builtin の stdin は fd0 生) */

static const char *env_get(const char *name)
{
	int i, l = slen(name);

	for (i = 0; i < g_envn; i++) {
		if (sncmp(g_env[i], name, l) == 0 && g_env[i][l] == '=')
			return g_env[i] + l + 1;
	}
	return 0;
}

static void env_set(const char *name, const char *val)
{
	int i, l = slen(name);
	char *nv = xmalloc_z(l + slen(val) + 2);

	memcpy(nv, name, l);
	nv[l] = '=';
	scpy(nv + l + 1, val);
	for (i = 0; i < g_envn; i++) {
		if (sncmp(g_env[i], name, l) == 0 && g_env[i][l] == '=') {
			xfree(g_env[i]);
			g_env[i] = nv;
			return;
		}
	}
	if (g_envn < MAXENV)
		g_env[g_envn++] = nv;
	else
		xfree(nv);
}

static void env_unset(const char *name)
{
	int i, l = slen(name);

	for (i = 0; i < g_envn; i++) {
		if (sncmp(g_env[i], name, l) == 0 && g_env[i][l] == '=') {
			xfree(g_env[i]);
			g_env[i] = g_env[--g_envn];
			return;
		}
	}
}

static void env_init(char **envp)
{
	int i;

	for (i = 0; envp && envp[i] && i < MAXENV; i++)
		g_env[g_envn++] = xstrdup(envp[i]);
	if (!env_get("PATH"))
		env_set("PATH", "/usr/sbin:/usr/bin:/sbin:/bin");
	if (!env_get("HOME"))
		env_set("HOME", "/root");
}

/* ---- 端末と入力 ---- */
/* MIPS の struct termios (カーネル UAPI asm/termbits.h: NCCS=23) */
struct ktermios {
	unsigned int c_iflag, c_oflag, c_cflag, c_lflag;
	unsigned char c_line;
	unsigned char c_cc[23];
};
#define K_TCGETS 0x540d
#define K_TCSETS 0x540e
#define K_ISIG   0x00001
#define K_ICANON 0x00002
#define K_ECHO   0x00008
#define K_ECHOE  0x00010
#define K_IEXTEN 0x00100
#define K_IXON   0x0400	/* c_iflag */
#define K_ICRNL  0x0100	/* c_iflag */
#define K_VMIN   4
#define K_VTIME  5

static struct ktermios g_tio_saved;
static int g_tio_have;

static int is_tty(int fd)
{
	struct ktermios t;

	return sys6(SYS_ioctl, fd, K_TCGETS, (long)&t, 0, 0, 0) == 0;
}

static void tio_raw(void)
{
	struct ktermios t;

	if (!g_tio_have)
		return;
	t = g_tio_saved;
	t.c_lflag &= ~(K_ICANON | K_ECHO | K_ECHOE | K_ISIG | K_IEXTEN);
	t.c_iflag &= ~(K_IXON | K_ICRNL);
	t.c_cc[K_VMIN] = 1;
	t.c_cc[K_VTIME] = 0;
	sys6(SYS_ioctl, 0, K_TCSETS, (long)&t, 0, 0, 0);
}

static void tio_restore(void)
{
	if (g_tio_have)
		sys6(SYS_ioctl, 0, K_TCSETS, (long)&g_tio_saved, 0, 0, 0);
}

/* 対話入力の先読みバッファ (行編集とポンプで共用する) */
static unsigned char g_push[4096];
static int g_push_len, g_push_pos;
static int g_push_eof;

static int take_byte(void)	/* 対話用: 1 バイト返す。EOF で -1 */
{
	if (g_push_pos >= g_push_len) {
		long r;

		if (g_push_eof)
			return -1;
		r = sys6(SYS_read, 0, (long)g_push, sizeof(g_push), 0, 0, 0);
		if (r <= 0) {
			g_push_eof = 1;
			return -1;
		}
		g_push_len = (int)r;
		g_push_pos = 0;
	}
	return g_push[g_push_pos++];
}

static int peek_byte(void)
{
	int b;

	if (g_push_pos >= g_push_len) {
		b = take_byte();
		if (b < 0)
			return -1;
		g_push_pos--;	/* 戻す */
		return b;
	}
	return g_push[g_push_pos];
}

/* バッチ用: fd0 から 1 バイトずつ (先読みでコマンドの stdin を奪わない) */
static int batch_byte(void)
{
	unsigned char c;
	long r = sys6(SYS_read, 0, (long)&c, 1, 0, 0, 0);

	if (r <= 0)
		return -1;
	return c;
}

/* builtin の stdin 読み (対話時は take_byte、子/バッチ時は fd0 生) */
static int stdin_byte(void)
{
	if (g_interactive && !g_in_child)
		return take_byte();
	return batch_byte();
}

/* 行読み: malloc した行を返す (改行なし)。EOF で NULL。対話時は行編集つき */
static char *read_line(int *eof)
{
	int cap = 128, len = 0;
	char *buf = xmalloc_z(cap);

	*eof = 0;
	if (g_interactive) {
		for (;;) {
			int b = take_byte();

			if (b < 0) {
				if (len == 0) {
					xfree(buf);
					*eof = 1;
					return 0;
				}
				break;
			}
			if (b == 0x03) {	/* ^C: 行を捨てる */
				wfd(2, "^C\n", 3);
				len = 0;
				continue;
			}
			if (b == 0x04) {	/* ^D: 空行なら EOF */
				if (len == 0) {
					xfree(buf);
					*eof = 1;
					return 0;
				}
				continue;
			}
			if (b == 0x15) {	/* ^U: 行クリア */
				while (len > 0) {
					wfd(2, "\b \b", 3);
					len--;
				}
				continue;
			}
			if (b == 0x1b) {	/* ESC シーケンスは読み飛ばす */
				int b2 = take_byte();

				if (b2 == '[') {
					int b3;

					do {
						b3 = take_byte();
					} while (b3 >= 0 && !(b3 >= 0x40 && b3 <= 0x7e));
				}
				continue;
			}
			if (b == 0x7f || b == 0x08) {
				if (len > 0) {
					wfd(2, "\b \b", 3);
					len--;
				}
				continue;
			}
			if (b == '\n' || b == '\r') {
				wfd(2, "\n", 1);
				break;
			}
			if (b < 0x20 && b != '\t')
				continue;
			if (len + 1 >= cap) {
				char *nb;

				cap *= 2;
				nb = xmalloc_z(cap);
				memcpy(nb, buf, len);
				xfree(buf);
				buf = nb;
			}
			buf[len++] = (char)b;
			wfd(2, buf + len - 1, 1);	/* エコー */
		}
	} else {
		for (;;) {
			int b = batch_byte();

			if (b < 0) {
				if (len == 0) {
					xfree(buf);
					*eof = 1;
					return 0;
				}
				break;
			}
			if (b == '\n')
				break;
			if (len + 1 >= cap) {
				char *nb;

				cap *= 2;
				nb = xmalloc_z(cap);
				memcpy(nb, buf, len);
				xfree(buf);
				buf = nb;
			}
			buf[len++] = (char)b;
		}
	}
	buf[len] = 0;
	return buf;
}

/* ---- 構文解析 ---- */
#define T_WORD 1
#define T_SEMI 2
#define T_AND  3
#define T_OR   4
#define T_PIPE 5
#define T_GT   6
#define T_GTGT 7
#define T_LT   8

struct tok {
	int type;
	char *text;	/* T_WORD のみ */
};

static void expand_dollar(const char **pp, char *out, int *olen, int cap)
{
	const char *p = *pp;
	char name[64];
	int n = 0;

	p++;	/* '$' */
	if (*p == '?') {
		char tmp[16];

		u64str(tmp, (unsigned long long)g_status, 10, 0);
		while (tmp[n] && *olen < cap - 1)
			out[(*olen)++] = tmp[n++];
		*pp = p + 1;
		return;
	}
	if (*p == '$') {
		char tmp[16];

		u64str(tmp, (unsigned long long)sys6(SYS_getpid, 0, 0, 0, 0, 0, 0), 10, 0);
		while (tmp[n] && *olen < cap - 1)
			out[(*olen)++] = tmp[n++];
		*pp = p + 1;
		return;
	}
	if (*p == '0') {
		const char *v = g_argv0;

		while (*v && *olen < cap - 1)
			out[(*olen)++] = *v++;
		*pp = p + 1;
		return;
	}
	if (*p == '{') {
		p++;
		while (*p && *p != '}' && n < 60)
			name[n++] = *p++;
		if (*p == '}')
			p++;
	} else {
		while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
		       (*p >= '0' && *p <= '9') || *p == '_') {
			if (n < 60)
				name[n++] = *p;
			p++;
		}
	}
	name[n] = 0;
	if (n == 0) {	/* 単なる '$' */
		if (*olen < cap - 1)
			out[(*olen)++] = '$';
		*pp = p;
		return;
	}
	{
		const char *v = env_get(name);

		if (v)
			while (*v && *olen < cap - 1)
				out[(*olen)++] = *v++;
	}
	*pp = p;
}

/* 行をトークン列にする。戻り値はトークン数、配列は呼び出し側が解放 */
static int tokenize(const char *line, struct tok **out)
{
	int cap = 16, n = 0;
	struct tok *toks = xmalloc_z(sizeof(struct tok) * cap);
	const char *p = line;

	while (*p) {
		struct tok *t;

		if (*p == ' ' || *p == '\t' || *p == '\n') {
			p++;
			continue;
		}
		if (*p == '#')
			break;	/* コメント */
		if (n >= cap) {
			struct tok *nt;
			int i;

			cap *= 2;
			nt = xmalloc_z(sizeof(struct tok) * cap);
			for (i = 0; i < n; i++)
				nt[i] = toks[i];
			xfree(toks);
			toks = nt;
		}
		t = &toks[n];
		if (*p == ';') {
			t->type = T_SEMI;
			p++;
			n++;
			continue;
		}
		if (*p == '&' && p[1] == '&') {
			t->type = T_AND;
			p += 2;
			n++;
			continue;
		}
		if (*p == '&') {	/* 単独 & は ; と同じ扱い (ジョブ制御なし) */
			t->type = T_SEMI;
			p++;
			n++;
			continue;
		}
		if (*p == '|' && p[1] == '|') {
			t->type = T_OR;
			p += 2;
			n++;
			continue;
		}
		if (*p == '|') {
			t->type = T_PIPE;
			p++;
			n++;
			continue;
		}
		if (*p == '>' && p[1] == '>') {
			t->type = T_GTGT;
			p += 2;
			n++;
			continue;
		}
		if (*p == '>') {
			t->type = T_GT;
			p++;
			n++;
			continue;
		}
		if (*p == '<') {
			t->type = T_LT;
			p++;
			n++;
			continue;
		}
		/* ワード */
		{
			char wbuf[4096];
			int wl = 0;

			t->type = T_WORD;
			if (wl == 0 && *p == '~' && (p[1] == '/' || p[1] == 0 || p[1] == ' ')) {
				const char *h = env_get("HOME");

				if (h)
					while (*h && wl < 4000)
						wbuf[wl++] = *h++;
				p++;
			}
			while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != ';' &&
			       *p != '|' && *p != '>' && *p != '<' &&
			       !(*p == '&' && (p[1] == '&' || 1))) {
				if (*p == '\'') {
					p++;
					while (*p && *p != '\'') {
						if (wl < 4090)
							wbuf[wl++] = *p;
						p++;
					}
					if (*p == '\'')
						p++;
				} else if (*p == '"') {
					p++;
					while (*p && *p != '"') {
						if (*p == '\\' && (p[1] == '$' || p[1] == '"' || p[1] == '\\'))
							p++;
						if (*p == '$') {
							expand_dollar(&p, wbuf, &wl, 4096);
							continue;
						}
						if (wl < 4090)
							wbuf[wl++] = *p;
						if (*p)
							p++;
					}
					if (*p == '"')
						p++;
				} else if (*p == '\\' && p[1]) {
					p++;
					if (wl < 4090)
						wbuf[wl++] = *p;
					p++;
				} else if (*p == '$') {
					expand_dollar(&p, wbuf, &wl, 4096);
				} else {
					if (wl < 4090)
						wbuf[wl++] = *p;
					p++;
				}
			}
			wbuf[wl] = 0;
			t->text = xstrdup(wbuf);
			n++;
		}
	}
	*out = toks;
	return n;
}

static void free_toks(struct tok *toks, int n)
{
	int i;

	for (i = 0; i < n; i++)
		xfree(toks[i].text);
	xfree(toks);
}

/* ---- 実行エンジン ---- */
struct stage {
	char **argv;
	int argc;
	char *in_path;
	char *out_path;
	int append;
};

static int bi_echo(int, char **);
static int bi_pwd(int, char **);
static int bi_cd(int, char **);
static int bi_export(int, char **);
static int bi_unset(int, char **);
static int bi_env(int, char **);
static int bi_exit(int, char **);
static int bi_help(int, char **);
static int bi_true(int, char **);
static int bi_false(int, char **);
static int bi_test(int, char **);
static int bi_ls(int, char **);
static int bi_cat(int, char **);
static int bi_cp(int, char **);
static int bi_mv(int, char **);
static int bi_rm(int, char **);
static int bi_mkdir(int, char **);
static int bi_rmdir(int, char **);
static int bi_touch(int, char **);
static int bi_chmod(int, char **);
static int bi_ln(int, char **);
static int bi_dd(int, char **);
static int bi_md5sum(int, char **);
static int bi_sha256sum(int, char **);
static int bi_hexdump(int, char **);
static int bi_mount(int, char **);
static int bi_umount(int, char **);
static int bi_losetup(int, char **);
static int bi_mtdinfo(int, char **);
static int bi_mtdread(int, char **);
static int bi_mtderase(int, char **);
static int bi_mtdwrite(int, char **);
static int bi_dmesg(int, char **);
static int bi_ps(int, char **);
static int bi_df(int, char **);
static int bi_free(int, char **);
static int bi_netinfo(int, char **);
static int bi_led(int, char **);
static int bi_sleep(int, char **);
static int bi_sync(int, char **);
static int bi_reboot(int, char **);
static int bi_poweroff(int, char **);
static int bi_uname(int, char **);
static int bi_hostname(int, char **);
static int bi_clear(int, char **);
static int bi_kill(int, char **);

struct builtin {
	const char *name;
	int (*fn)(int, char **);
};

static const struct builtin g_builtins[] = {
	{ "echo", bi_echo }, { "pwd", bi_pwd }, { "cd", bi_cd },
	{ "export", bi_export }, { "unset", bi_unset }, { "env", bi_env },
	{ "exit", bi_exit }, { "logout", bi_exit }, { "help", bi_help },
	{ "true", bi_true }, { "false", bi_false }, { "test", bi_test },
	{ "[", bi_test },
	{ "ls", bi_ls }, { "cat", bi_cat }, { "cp", bi_cp }, { "mv", bi_mv },
	{ "rm", bi_rm }, { "mkdir", bi_mkdir }, { "rmdir", bi_rmdir },
	{ "touch", bi_touch }, { "chmod", bi_chmod }, { "ln", bi_ln },
	{ "dd", bi_dd }, { "md5sum", bi_md5sum }, { "sha256sum", bi_sha256sum },
	{ "hexdump", bi_hexdump }, { "od", bi_hexdump },
	{ "mount", bi_mount }, { "umount", bi_umount }, { "losetup", bi_losetup },
	{ "mtdinfo", bi_mtdinfo }, { "mtdread", bi_mtdread },
	{ "mtderase", bi_mtderase }, { "mtdwrite", bi_mtdwrite },
	{ "dmesg", bi_dmesg }, { "ps", bi_ps }, { "df", bi_df },
	{ "free", bi_free }, { "netinfo", bi_netinfo }, { "led", bi_led },
	{ "sleep", bi_sleep }, { "sync", bi_sync }, { "reboot", bi_reboot },
	{ "poweroff", bi_poweroff }, { "uname", bi_uname },
	{ "hostname", bi_hostname }, { "clear", bi_clear }, { "kill", bi_kill },
	{ 0, 0 }
};

static const struct builtin *find_builtin(const char *name)
{
	int i;

	for (i = 0; g_builtins[i].name; i++)
		if (scmp(g_builtins[i].name, name) == 0)
			return &g_builtins[i];
	return 0;
}

static int decode_status(long st)
{
	if ((st & 0x7f) == 0)
		return (int)((st >> 8) & 0xff);	/* 正常終了 */
	return 128 + (int)(st & 0x7f);		/* シグナル */
}

static int xdup(int fd)
{
	return (int)sys6(SYS_fcntl, fd, 0 /*F_DUPFD*/, 0, 0, 0, 0);
}

static void xdup2(int from, int to)
{
	if (from != to)
		sys6(SYS_dup2, from, to, 0, 0, 0, 0);
}

/* 子プロセスでのリダイレクト適用 (失敗で _exit) */
static void child_redir(struct stage *s)
{
	if (s->in_path) {
		long fd = sys6(SYS_open, (long)s->in_path, O_RDONLY, 0, 0, 0, 0);

		if (fd < 0) {
			ers("rsh: ");
			ers(s->in_path);
			ers(": open failed\n");
			sys6(SYS_exit_group, 1, 0, 0, 0, 0, 0);
		}
		xdup2((int)fd, 0);
		sys6(SYS_close, fd, 0, 0, 0, 0, 0);
	}
	if (s->out_path) {
		long fd = sys6(SYS_open, (long)s->out_path,
			       O_WRONLY | O_CREAT | (s->append ? O_APPEND : O_TRUNC), 0644, 0, 0, 0);

		if (fd < 0) {
			ers("rsh: ");
			ers(s->out_path);
			ers(": open failed\n");
			sys6(SYS_exit_group, 1, 0, 0, 0, 0, 0);
		}
		xdup2((int)fd, 1);
		sys6(SYS_close, fd, 0, 0, 0, 0, 0);
	}
}

static void exec_external(char **argv)
{
	const char *path = env_get("PATH");
	char full[1024];

	if (schr(argv[0], '/')) {
		sys6(SYS_execve, (long)argv[0], (long)argv, (long)g_env, 0, 0, 0);
	} else if (path) {
		const char *p = path;

		for (;;) {
			const char *colon = schr(p, ':');
			int dl = colon ? (int)(colon - p) : slen(p);
			int nl = slen(argv[0]);

			if (dl + nl + 2 < (int)sizeof(full)) {
				memcpy(full, p, dl);
				full[dl] = '/';
				memcpy(full + dl + 1, argv[0], nl + 1);
				sys6(SYS_execve, (long)full, (long)argv, (long)g_env, 0, 0, 0);
			}
			if (!colon)
				break;
			p = colon + 1;
		}
	}
	ers("rsh: ");
	ers(argv[0]);
	ers(": command not found\n");
	sys6(SYS_exit_group, 127, 0, 0, 0, 0, 0);
}

/* 対話時: 先頭段の stdin へシェルがポンプ供給する (^C/^D を扱うため)。
 * 子が全部終わるまで面倒を見る。戻り値は最後の段のステータス。 */
static int pump_and_wait(long *pids, int n, int wrfd, int last_idx)
{
	static unsigned char outb[4096];
	int out_len = 0, reaped = 0, wr_open = 1;
	long stats[64];
	int i;

	for (i = 0; i < n; i++)
		stats[i] = -1;
	while (reaped < n) {
		struct { int fd; short events, revents; } pf[2];
		int npf = 0, can_read = 0;

		/* 先読みバッファに残りがあれば poll せず処理する */
		if (g_push_pos < g_push_len)
			can_read = 1;
		pf[npf].fd = 0;
		pf[npf].events = 1;
		pf[npf].revents = 0;
		npf++;
		if (wr_open && out_len > 0) {
			pf[npf].fd = wrfd;
			pf[npf].events = 4;	/* POLLOUT */
			pf[npf].revents = 0;
			npf++;
		}
		if (!can_read)
			sys6(SYS_poll, (long)pf, npf, 100, 0, 0, 0);
		if (can_read || (pf[0].revents & 1)) {
			/* 入力を取り、制御文字を捌きながら outb へ */
			while (g_push_pos < g_push_len || !g_push_eof) {
				int b;

				if (g_push_pos >= g_push_len) {
					long r = sys6(SYS_read, 0, (long)g_push, sizeof(g_push), 0, 0, 0);

					if (r <= 0) {
						g_push_eof = 1;
						break;
					}
					g_push_len = (int)r;
					g_push_pos = 0;
				}
				b = g_push[g_push_pos];
				if (b == 0x03) {	/* ^C: 全段へ SIGINT */
					int j;

					g_push_pos++;
					for (j = 0; j < n; j++)
						if (stats[j] < 0)
							sys6(SYS_kill, pids[j], 2, 0, 0, 0, 0);
					continue;
				}
				if (b == 0x1c) {	/* ^\ : SIGQUIT */
					int j;

					g_push_pos++;
					for (j = 0; j < n; j++)
						if (stats[j] < 0)
							sys6(SYS_kill, pids[j], 3, 0, 0, 0, 0);
					continue;
				}
				if (b == 0x04) {	/* ^D: 子の stdin を閉じる */
					g_push_pos++;
					if (wr_open) {
						sys6(SYS_close, wrfd, 0, 0, 0, 0, 0);
						wr_open = 0;
					}
					continue;
				}
				if (!wr_open || out_len >= (int)sizeof(outb))
					break;
				outb[out_len++] = g_push[g_push_pos++];
			}
			if (g_push_eof && wr_open) {
				sys6(SYS_close, wrfd, 0, 0, 0, 0, 0);
				wr_open = 0;
			}
		}
		if (wr_open && out_len > 0 && npf > 1 && (pf[1].revents & 4)) {
			long w = sys6(SYS_write, wrfd, (long)outb, out_len, 0, 0, 0);

			if (w > 0) {
				memmove(outb, outb + w, out_len - (int)w);
				out_len -= (int)w;
			} else if (w < 0) {
				sys6(SYS_close, wrfd, 0, 0, 0, 0, 0);
				wr_open = 0;
				out_len = 0;
			}
		}
		for (;;) {
			long st;
			long r = sys6(SYS_wait4, -1, (long)&st, 1 /*WNOHANG*/, 0, 0, 0);
			int j;

			if (r <= 0)
				break;
			for (j = 0; j < n; j++)
				if (pids[j] == r && stats[j] < 0) {
					stats[j] = st;
					reaped++;
				}
		}
	}
	if (wr_open)
		sys6(SYS_close, wrfd, 0, 0, 0, 0, 0);
	(void)last_idx;
	return decode_status(stats[n - 1] >= 0 ? stats[n - 1] : 0);
}

static int run_pipeline(struct stage *stages, int n)
{
	long pids[64];
	int pipes[63][2];
	int i, status = 0, use_pump = 0, pump_wr = -1;

	if (n <= 0)
		return 0;
	if (n > 62)
		n = 62;
	/* 単段 builtin はインプロセス (cd や export を効かせるため) */
	if (n == 1 && stages[0].argc > 0) {
		const struct builtin *b = find_builtin(stages[0].argv[0]);

		if (b) {
			int save0 = -1, save1 = -1, old_child = g_in_child;

			if (stages[0].in_path) {
				long fd = sys6(SYS_open, (long)stages[0].in_path, O_RDONLY, 0, 0, 0, 0);

				if (fd < 0) {
					ers("rsh: ");
					ers(stages[0].in_path);
					ers(": open failed\n");
					return 1;
				}
				save0 = xdup(0);
				xdup2((int)fd, 0);
				sys6(SYS_close, fd, 0, 0, 0, 0, 0);
				g_in_child = 1;	/* stdin は fd0 生で読む */
			}
			if (stages[0].out_path) {
				long fd = sys6(SYS_open, (long)stages[0].out_path,
					       O_WRONLY | O_CREAT | (stages[0].append ? O_APPEND : O_TRUNC),
					       0644, 0, 0, 0);

				if (fd < 0) {
					ers("rsh: ");
					ers(stages[0].out_path);
					ers(": open failed\n");
					if (save0 >= 0) {
						xdup2(save0, 0);
						sys6(SYS_close, save0, 0, 0, 0, 0, 0);
					}
					g_in_child = old_child;
					return 1;
				}
				save1 = xdup(1);
				xdup2((int)fd, 1);
				sys6(SYS_close, fd, 0, 0, 0, 0, 0);
			}
			status = b->fn(stages[0].argc, stages[0].argv);
			if (save1 >= 0) {
				xdup2(save1, 1);
				sys6(SYS_close, save1, 0, 0, 0, 0, 0);
			}
			if (save0 >= 0) {
				xdup2(save0, 0);
				sys6(SYS_close, save0, 0, 0, 0, 0, 0);
			}
			g_in_child = old_child;
			return status;
		}
	}
	for (i = 0; i < n - 1; i++) {
		long pf[2];

		if (sys6(SYS_pipe, (long)pf, 0, 0, 0, 0, 0) < 0) {
			ers("rsh: pipe failed\n");
			return 1;
		}
		pipes[i][0] = (int)pf[0];
		pipes[i][1] = (int)pf[1];
	}
	use_pump = g_interactive && !g_in_child && !stages[0].in_path;
	if (use_pump) {
		long pf[2];

		if (sys6(SYS_pipe, (long)pf, 0, 0, 0, 0, 0) < 0)
			use_pump = 0;
		else {
			pump_wr = (int)pf[1];
			/* 先頭段の stdin はポンプのパイプにする (pipes[-1] の代わり) */
			/* 読み側は子にだけ渡すため、変数に保持する */
			/* ここでは pipes 配列とは別に扱う */
			/* 実装: 先頭段の fork 時に使う一時変数へ */
			/* (下のループで i==0 のとき参照する) */
			/* pump_rd を static でなく局所に置くため配列外に保持 */
			/* → 変数をこの関数のスコープで追加できないので pipes の末尾を使う */
			pipes[62][0] = (int)pf[0];
			pipes[62][1] = (int)pf[1];
		}
	}
	for (i = 0; i < n; i++) {
		long pid = sys6(SYS_fork, 0, 0, 0, 0, 0, 0);

		if (pid == 0) {
			/* 子 */
			if (i == 0) {
				if (use_pump)
					xdup2(pipes[62][0], 0);
			} else
				xdup2(pipes[i - 1][0], 0);
			if (i < n - 1)
				xdup2(pipes[i][1], 1);
			{
				int j;

				for (j = 0; j < n - 1; j++) {
					sys6(SYS_close, pipes[j][0], 0, 0, 0, 0, 0);
					sys6(SYS_close, pipes[j][1], 0, 0, 0, 0, 0);
				}
				if (use_pump) {
					sys6(SYS_close, pipes[62][0], 0, 0, 0, 0, 0);
					sys6(SYS_close, pipes[62][1], 0, 0, 0, 0, 0);
				}
			}
			child_redir(&stages[i]);
			if (stages[i].argc == 0)
				sys6(SYS_exit_group, 0, 0, 0, 0, 0, 0);
			{
				const struct builtin *b = find_builtin(stages[i].argv[0]);

				if (b) {
					int rc;

					g_in_child = 1;
					rc = b->fn(stages[i].argc, stages[i].argv);
					sys6(SYS_exit_group, rc, 0, 0, 0, 0, 0);
				}
			}
			exec_external(stages[i].argv);
		}
		pids[i] = pid;
	}
	for (i = 0; i < n - 1; i++) {
		sys6(SYS_close, pipes[i][0], 0, 0, 0, 0, 0);
		sys6(SYS_close, pipes[i][1], 0, 0, 0, 0, 0);
	}
	if (use_pump) {
		sys6(SYS_close, pipes[62][0], 0, 0, 0, 0, 0);
		return pump_and_wait(pids, n, pump_wr, n - 1);
	}
	{
		int remain = n;

		while (remain > 0) {
			long st;
			long r = sys6(SYS_wait4, -1, (long)&st, 0, 0, 0, 0);
			int j;

			if (r < 0)
				break;
			for (j = 0; j < n; j++)
				if (pids[j] == r) {
					if (j == n - 1)
						status = decode_status(st);
					pids[j] = -1;
					remain--;
				}
		}
	}
	return status;
}

/* トークン列からパイプライン群を実行する */
static int run_tokens(struct tok *toks, int ntok)
{
	int i = 0, status = 0;

	while (i < ntok) {
		struct stage stages[64];
		int ns = 0, conn = T_SEMI, j;

		memset(stages, 0, sizeof(stages));
		while (i < ntok) {
			/* 1 段分を集める */
			char *argv[256];
			int argc = 0;
			struct stage *s;

			if (ns >= 64)
				break;
			s = &stages[ns];
			while (i < ntok) {
				struct tok *t = &toks[i];

				if (t->type == T_WORD) {
					if (argc < 255)
						argv[argc++] = t->text;
					i++;
				} else if (t->type == T_GT || t->type == T_GTGT) {
					if (i + 1 < ntok && toks[i + 1].type == T_WORD) {
						s->out_path = toks[i + 1].text;
						s->append = (t->type == T_GTGT);
						i += 2;
					} else
						i++;
				} else if (t->type == T_LT) {
					if (i + 1 < ntok && toks[i + 1].type == T_WORD) {
						s->in_path = toks[i + 1].text;
						i += 2;
					} else
						i++;
				} else
					break;
			}
			argv[argc] = 0;
			s->argv = xmalloc_z(sizeof(char *) * (argc + 1));
			for (j = 0; j <= argc; j++)
				s->argv[j] = argv[j];
			s->argc = argc;
			ns++;
			if (i < ntok && toks[i].type == T_PIPE) {
				i++;
				continue;
			}
			if (i < ntok) {
				conn = toks[i].type;	/* SEMI/AND/OR */
				i++;
			}
			break;
		}
		if (ns > 0 && stages[0].argc > 0)
			status = run_pipeline(stages, ns);
		for (j = 0; j < ns; j++)
			xfree(stages[j].argv);
		g_status = status;
		if (conn == T_AND && status != 0) {
			/* 次のパイプラインを読み飛ばす */
			while (i < ntok) {
				int t = toks[i].type;

				i++;
				if (t == T_SEMI || t == T_OR)
					break;
			}
		} else if (conn == T_OR && status == 0) {
			while (i < ntok) {
				int t = toks[i].type;

				i++;
				if (t == T_SEMI || t == T_AND)
					break;
			}
		}
	}
	return status;
}

static int run_string(const char *line)
{
	struct tok *toks;
	int n = tokenize(line, &toks);
	int rc;

	if (n <= 0) {
		xfree(toks);
		return g_status;
	}
	rc = run_tokens(toks, n);
	free_toks(toks, n);
	return rc;
}

/* ---- statx ---- */
struct xstat_ts {
	long long sec;
	unsigned int nsec;
	int res;
};
struct xstat {
	unsigned int mask, blksize;
	unsigned long long attributes;
	unsigned int nlink, uid, gid;
	unsigned short mode, spare0;
	unsigned long long ino, size, blocks, attributes_mask;
	struct xstat_ts atime, btime, mtime, ctime;
	unsigned int rdev_major, rdev_minor, dev_major, dev_minor;
	unsigned long long mnt_id;
	unsigned int dio_mem_align, dio_offset_align;
	unsigned long long spare[12];
};

#define X_IFMT  0170000
#define X_IFREG 0100000
#define X_IFDIR 0040000
#define X_IFLNK 0120000
#define X_IFCHR 0020000
#define X_IFBLK 0060000
#define X_IFIFO 0010000
#define X_IFSOCK 0140000

static int xstat(const char *path, struct xstat *st, int nofollow)
{
	return (int)sys6(SYS_statx, -100, (long)path, (nofollow ? 0x100 : 0) | 0x800,
			 0x7ff, (long)st, 0);
}

static int xstat_fd(int fd, struct xstat *st)
{
	return (int)sys6(SYS_statx, fd, (long)"", 0x1000 /*AT_EMPTY_PATH*/ | 0x800,
			 0x7ff, (long)st, 0);
}

/* ファイル全体を読む (主に /proc)。NUL 終端した malloc 済みバッファを返す */
static char *read_all(const char *path, long *out_len)
{
	long fd = sys6(SYS_open, (long)path, O_RDONLY, 0, 0, 0, 0);
	int cap = 4096, len = 0;
	char *buf;

	if (fd < 0)
		return 0;
	buf = xmalloc_z(cap);
	for (;;) {
		long r;

		if (len + 2048 >= cap) {
			char *nb;

			cap *= 2;
			nb = xmalloc_z(cap);
			memcpy(nb, buf, len);
			xfree(buf);
			buf = nb;
		}
		r = sys6(SYS_read, fd, (long)(buf + len), cap - len - 1, 0, 0, 0);
		if (r <= 0)
			break;
		len += (int)r;
	}
	sys6(SYS_close, fd, 0, 0, 0, 0, 0);
	buf[len] = 0;
	if (out_len)
		*out_len = len;
	return buf;
}

/* stdin からバッファへ読む (対話時はシェルの入力ストリーム経由) */
static long stdin_read(char *buf, long n)
{
	long got = 0;

	if (g_interactive && !g_in_child) {
		while (got < n) {
			int b = take_byte();

			if (b < 0 || b == 0x04 || b == 0x03)
				break;
			buf[got++] = (char)b;
		}
		return got;
	}
	while (got < n) {
		long r = sys6(SYS_read, 0, (long)(buf + got), n - got, 0, 0, 0);

		if (r <= 0)
			break;
		got += r;
	}
	return got;
}

static long write_all(int fd, const char *buf, long n)
{
	long done = 0;

	while (done < n) {
		long r = sys6(SYS_write, fd, (long)(buf + done), n - done, 0, 0, 0);

		if (r <= 0)
			return -1;
		done += r;
	}
	return done;
}

static char iobuf[16384];

static long copy_stream(int in, int out, unsigned long long count, int use_stdin_reader)
{
	unsigned long long total = 0;

	for (;;) {
		long want = (long)sizeof(iobuf);
		long r;

		if (count != ~0ULL && count - total < (unsigned long long)want)
			want = (long)(count - total);
		if (want <= 0)
			break;
		if (use_stdin_reader)
			r = stdin_read(iobuf, want);
		else
			r = sys6(SYS_read, in, (long)iobuf, want, 0, 0, 0);
		if (r <= 0)
			break;
		if (write_all(out, iobuf, r) < 0)
			return -1;
		total += (unsigned long long)r;
		if ((unsigned long long)r < (unsigned long long)want)
			break;
	}
	return (long)total;
}

/* ---- 基本 builtin ---- */
static int bi_echo(int argc, char **argv)
{
	int i = 1, newline = 1;

	if (i < argc && scmp(argv[i], "-n") == 0) {
		newline = 0;
		i++;
	}
	for (; i < argc; i++) {
		if (i > 1 || (i == 1 && !newline && argc > 2))
			;
		wrs(argv[i]);
		if (i + 1 < argc)
			wrs(" ");
	}
	if (newline)
		wrs("\n");
	return 0;
}

static int bi_pwd(int argc, char **argv)
{
	char buf[1024];

	(void)argc;
	(void)argv;
	if (sys6(SYS_getcwd, (long)buf, sizeof(buf), 0, 0, 0, 0) < 0) {
		ers("pwd: failed\n");
		return 1;
	}
	wrs(buf);
	wrs("\n");
	return 0;
}

static int bi_cd(int argc, char **argv)
{
	const char *dir;
	char buf[1024];

	if (argc < 2)
		dir = env_get("HOME");
	else
		dir = argv[1];
	if (!dir)
		dir = "/";
	if (sys6(SYS_chdir, (long)dir, 0, 0, 0, 0, 0) < 0) {
		ers("cd: ");
		ers(dir);
		ers(": failed\n");
		return 1;
	}
	if (sys6(SYS_getcwd, (long)buf, sizeof(buf), 0, 0, 0, 0) >= 0)
		env_set("PWD", buf);
	return 0;
}

static int bi_export(int argc, char **argv)
{
	int i, rc = 0;

	for (i = 1; i < argc; i++) {
		char *eq = (char *)schr(argv[i], '=');

		if (eq) {
			*eq = 0;
			env_set(argv[i], eq + 1);
			*eq = '=';
		} else if (!env_get(argv[i]))
			env_set(argv[i], "");
	}
	return rc;
}

static int bi_unset(int argc, char **argv)
{
	int i;

	for (i = 1; i < argc; i++)
		env_unset(argv[i]);
	return 0;
}

static int bi_env(int argc, char **argv)
{
	int i;

	(void)argc;
	(void)argv;
	for (i = 0; i < g_envn; i++) {
		wrs(g_env[i]);
		wrs("\n");
	}
	return 0;
}

static int bi_exit(int argc, char **argv)
{
	long v = g_status;

	if (argc > 1)
		satol(argv[1], &v);
	tio_restore();
	sys6(SYS_exit_group, v, 0, 0, 0, 0, 0);
	return 0;	/* 到達しない */
}

static int bi_true(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	return 0;
}

static int bi_false(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	return 1;
}

static int bi_test(int argc, char **argv)
{
	int i = 1, neg = 0;
	struct xstat st;
	const char *a, *b;

	if (argc > 1 && scmp(argv[0], "[") == 0 && scmp(argv[argc - 1], "]") == 0)
		argc--;
	if (i < argc && scmp(argv[i], "!") == 0) {
		neg = 1;
		i++;
	}
	if (i >= argc)
		return 1 ^ neg;
	a = argv[i];
	if (i + 1 >= argc)	/* 単なる文字列: 空でなければ真 */
		return (a[0] ? 0 : 1) ^ neg;
	if (scmp(a, "-e") == 0)
		return (xstat(argv[i + 1], &st, 0) == 0 ? 0 : 1) ^ neg;
	if (scmp(a, "-f") == 0)
		return (xstat(argv[i + 1], &st, 1) == 0 && (st.mode & X_IFMT) == X_IFREG ? 0 : 1) ^ neg;
	if (scmp(a, "-d") == 0)
		return (xstat(argv[i + 1], &st, 1) == 0 && (st.mode & X_IFMT) == X_IFDIR ? 0 : 1) ^ neg;
	if (scmp(a, "-L") == 0 || scmp(a, "-h") == 0)
		return (xstat(argv[i + 1], &st, 1) == 0 && (st.mode & X_IFMT) == X_IFLNK ? 0 : 1) ^ neg;
	if (scmp(a, "-s") == 0)
		return (xstat(argv[i + 1], &st, 1) == 0 && st.size > 0 ? 0 : 1) ^ neg;
	if (scmp(a, "-z") == 0)
		return (argv[i + 1][0] == 0 ? 0 : 1) ^ neg;
	if (scmp(a, "-n") == 0)
		return (argv[i + 1][0] != 0 ? 0 : 1) ^ neg;
	if (i + 2 < argc) {
		long x, y;

		b = argv[i + 2];
		if (scmp(argv[i + 1], "=") == 0)
			return (scmp(a, b) == 0 ? 0 : 1) ^ neg;
		if (scmp(argv[i + 1], "!=") == 0)
			return (scmp(a, b) != 0 ? 0 : 1) ^ neg;
		if (satol(a, &x) == 0 && satol(b, &y) == 0) {
			if (scmp(argv[i + 1], "-eq") == 0)
				return (x == y ? 0 : 1) ^ neg;
			if (scmp(argv[i + 1], "-ne") == 0)
				return (x != y ? 0 : 1) ^ neg;
			if (scmp(argv[i + 1], "-lt") == 0)
				return (x < y ? 0 : 1) ^ neg;
			if (scmp(argv[i + 1], "-le") == 0)
				return (x <= y ? 0 : 1) ^ neg;
			if (scmp(argv[i + 1], "-gt") == 0)
				return (x > y ? 0 : 1) ^ neg;
			if (scmp(argv[i + 1], "-ge") == 0)
				return (x >= y ? 0 : 1) ^ neg;
		}
	}
	return 1 ^ neg;
}

static int bi_clear(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	wrs("\033[H\033[2J");
	return 0;
}

static int bi_sleep(int argc, char **argv)
{
	long sec = 0, ts[2];

	if (argc < 2 || satol(argv[1], &sec) < 0 || sec < 0) {
		ers("usage: sleep <seconds>\n");
		return 1;
	}
	ts[0] = sec;
	ts[1] = 0;
	sys6(SYS_nanosleep, (long)ts, 0, 0, 0, 0, 0);
	return 0;
}

static int bi_sync(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	sys6(SYS_sync, 0, 0, 0, 0, 0, 0);
	return 0;
}

static int bi_kill(int argc, char **argv)
{
	int i = 1, sig = 15, rc = 0;
	long pid;

	if (i < argc && argv[i][0] == '-') {
		if (satol(argv[i] + 1, &pid) == 0)
			sig = (int)pid;
		i++;
	}
	for (; i < argc; i++) {
		if (satol(argv[i], &pid) < 0 ||
		    sys6(SYS_kill, pid, sig, 0, 0, 0, 0) < 0) {
			ers("kill: ");
			ers(argv[i]);
			ers(": failed\n");
			rc = 1;
		}
	}
	return rc;
}

struct kuname {
	char sysname[65], nodename[65], release[65], version[65], machine[65], domain[65];
};

static int bi_uname(int argc, char **argv)
{
	struct kuname u;
	int all = 0, i;

	memset(&u, 0, sizeof(u));
	if (sys6(SYS_uname, (long)&u, 0, 0, 0, 0, 0) < 0) {
		ers("uname: failed\n");
		return 1;
	}
	if (argc < 2)
		all = 1;
	for (i = 1; i < argc; i++)
		if (scmp(argv[i], "-a") == 0)
			all = 1;
	if (all) {
		outf(1, "%s %s %s %s %s\n", u.sysname, u.nodename, u.release, u.version, u.machine);
		return 0;
	}
	for (i = 1; i < argc; i++) {
		if (scmp(argv[i], "-r") == 0)
			outf(1, "%s\n", u.release);
		else if (scmp(argv[i], "-m") == 0)
			outf(1, "%s\n", u.machine);
		else if (scmp(argv[i], "-n") == 0)
			outf(1, "%s\n", u.nodename);
		else if (scmp(argv[i], "-v") == 0)
			outf(1, "%s\n", u.version);
		else if (scmp(argv[i], "-s") == 0)
			outf(1, "%s\n", u.sysname);
	}
	return 0;
}

static int bi_hostname(int argc, char **argv)
{
	struct kuname u;

	(void)argc;
	(void)argv;
	memset(&u, 0, sizeof(u));
	if (sys6(SYS_uname, (long)&u, 0, 0, 0, 0, 0) < 0)
		return 1;
	wrs(u.nodename);
	wrs("\n");
	return 0;
}

static int bi_help(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	wrs("nasne rescue shell (S1) — builtins:\n"
	    "  help echo pwd cd export unset env exit true false test [ clear\n"
	    "  ls cat cp mv rm mkdir rmdir touch chmod ln dd md5sum sha256sum hexdump\n"
	    "  mount umount losetup mtdinfo mtdread mtderase mtdwrite\n"
	    "  dmesg ps df free netinfo led sleep sync kill uname hostname\n"
	    "  reboot poweroff\n"
	    "syntax: ; && || | > >> <, quotes ' \" \\, $VAR ${VAR} $? ~ expansion\n"
	    "mtd write/erase are restricted to KNL slot A (SPI 0x100000-0x37ffff).\n"
	    "typical recovery: mount -t xfs /dev/sda3 /p3; losetup /dev/loop0 /p3/.nasne-debian12/root.img;\n"
	    "  mount -t ext4 /dev/loop0 /newroot; ... edit ...; umount /newroot; umount /p3; reboot\n"
	    "interactive: ^C interrupts the running command, ^D sends EOF to it.\n");
	return 0;
}

/* ---- ファイル操作 builtin ---- */
/* epoch 秒 → UTC の年月日時分秒 (civil-from-days) */
static void fmt_time(long long sec, char *out)
{
	long long days = sec / 86400, rem = sec % 86400;
	long long z, era, doe, yoe, y, doy, mp, d, m;
	int hh, mm, ss;

	if (rem < 0) {
		rem += 86400;
		days--;
	}
	hh = (int)(rem / 3600);
	mm = (int)((rem % 3600) / 60);
	ss = (int)(rem % 60);
	z = days + 719468;
	era = (z >= 0 ? z : z - 146096) / 146097;
	doe = z - era * 146097;
	yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	y = yoe + era * 400;
	doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	mp = (5 * doy + 2) / 153;
	d = doy - (153 * mp + 2) / 5 + 1;
	m = mp < 10 ? mp + 3 : mp - 9;
	if (m <= 2)
		y++;
	outf(0, "");	/* ダミー (outf の fd 検証回避ではなく未使用警告避け) */
	{
		char tmp[40];
		int n = 0;
		char nb[12];

		u64str(nb, (unsigned long long)y, 10, 0);
		while (nb[n])
			out[n] = nb[n], n++;
		out[n++] = '-';
		out[n++] = '0' + (char)(m / 10);
		out[n++] = '0' + (char)(m % 10);
		out[n++] = '-';
		out[n++] = '0' + (char)(d / 10);
		out[n++] = '0' + (char)(d % 10);
		out[n++] = ' ';
		out[n++] = '0' + (char)(hh / 10);
		out[n++] = '0' + (char)(hh % 10);
		out[n++] = ':';
		out[n++] = '0' + (char)(mm / 10);
		out[n++] = '0' + (char)(mm % 10);
		out[n] = 0;
		(void)tmp;
		(void)ss;
	}
}

static void perm_str(unsigned short mode, char *out)
{
	static const char *rwx = "rwxrwxrwx";
	int i;

	switch (mode & X_IFMT) {
	case X_IFREG: out[0] = '-'; break;
	case X_IFDIR: out[0] = 'd'; break;
	case X_IFLNK: out[0] = 'l'; break;
	case X_IFCHR: out[0] = 'c'; break;
	case X_IFBLK: out[0] = 'b'; break;
	case X_IFIFO: out[0] = 'p'; break;
	case X_IFSOCK: out[0] = 's'; break;
	default: out[0] = '?'; break;
	}
	for (i = 0; i < 9; i++)
		out[1 + i] = (mode & (0400 >> i)) ? rwx[i] : '-';
	if (mode & 04000)
		out[3] = mode & 0100 ? 's' : 'S';
	if (mode & 02000)
		out[6] = mode & 0010 ? 's' : 'S';
	if (mode & 01000)
		out[9] = mode & 0001 ? 't' : 'T';
	out[10] = 0;
}

struct dent64 {
	unsigned long long ino;
	long long off;
	unsigned short reclen;
	unsigned char type;
	char name[];
};

/* ディレクトリのエントリ名一覧 (malloc した配列)。失敗で NULL */
static char **list_dir(const char *path, int *out_n)
{
	long fd = sys6(SYS_open, (long)path, O_RDONLY, 0, 0, 0, 0);
	char **arr = 0;
	int cap = 0, n = 0;
	static char dbuf[8192];

	*out_n = 0;
	if (fd < 0)
		return 0;
	for (;;) {
		long r = sys6(SYS_getdents64, fd, (long)dbuf, sizeof(dbuf), 0, 0, 0);
		long pos = 0;

		if (r <= 0)
			break;
		while (pos < r) {
			struct dent64 *de = (struct dent64 *)(dbuf + pos);

			pos += de->reclen;
			if (scmp(de->name, ".") == 0 || scmp(de->name, "..") == 0)
				continue;
			if (n >= cap) {
				char **na;
				int i;

				cap = cap ? cap * 2 : 64;
				na = xmalloc_z(sizeof(char *) * cap);
				for (i = 0; i < n; i++)
					na[i] = arr[i];
				xfree(arr);
				arr = na;
			}
			arr[n++] = xstrdup(de->name);
		}
	}
	sys6(SYS_close, fd, 0, 0, 0, 0, 0);
	*out_n = n;
	return arr;
}

static void free_names(char **arr, int n)
{
	int i;

	for (i = 0; i < n; i++)
		xfree(arr[i]);
	xfree(arr);
}

static void sort_names(char **arr, int n)
{
	int i, j;

	for (i = 1; i < n; i++) {
		char *key = arr[i];

		for (j = i - 1; j >= 0 && scmp(arr[j], key) > 0; j--)
			arr[j + 1] = arr[j];
		arr[j + 1] = key;
	}
}

static char *path_join(const char *dir, const char *name)
{
	int dl = slen(dir);
	char *p = xmalloc_z(dl + slen(name) + 2);

	memcpy(p, dir, dl);
	if (dl > 0 && p[dl - 1] != '/')
		p[dl++] = '/';
	scpy(p + dl, name);
	return p;
}

static int ls_one(const char *path, int longfmt)
{
	struct xstat st;
	char perm[12], tb[40];

	if (xstat(path, &st, 1) < 0) {
		ers("ls: ");
		ers(path);
		ers(": stat failed\n");
		return 1;
	}
	if (longfmt) {
		perm_str(st.mode, perm);
		fmt_time(st.mtime.sec, tb);
		outf(1, "%s %u %u %u %llu %s %s", perm, st.nlink, st.uid, st.gid,
		     st.size, tb, path);
		if ((st.mode & X_IFMT) == X_IFLNK) {
			char tgt[1024];
			long r = sys6(SYS_readlink, (long)path, (long)tgt, sizeof(tgt) - 1, 0, 0, 0);

			if (r > 0) {
				tgt[r] = 0;
				outf(1, " -> %s", tgt);
			}
		}
		wrs("\n");
	} else {
		wrs(path);
		if ((st.mode & X_IFMT) == X_IFDIR)
			wrs("/");
		else if ((st.mode & X_IFMT) == X_IFLNK)
			wrs("@");
		wrs("\n");
	}
	return 0;
}

static int bi_ls(int argc, char **argv)
{
	int i = 1, longfmt = 0, all = 0, rc = 0, did = 0;

	while (i < argc && argv[i][0] == '-' && argv[i][1]) {
		int j;

		for (j = 1; argv[i][j]; j++) {
			if (argv[i][j] == 'l')
				longfmt = 1;
			else if (argv[i][j] == 'a')
				all = 1;
			else if (argv[i][j] == '1')
				;
			else {
				ers("ls: unknown option\n");
				return 1;
			}
		}
		i++;
	}
	if (i >= argc) {
		argv[argc] = ".";
		argc++;
		/* argv の末尾に書く余裕は run 側の確保 (argc+1) で担保 */
	}
	for (; i < argc; i++) {
		struct xstat st;
		const char *path = argv[i];

		did = 1;
		if (xstat(path, &st, 1) < 0) {
			ers("ls: ");
			ers(path);
			ers(": no such file\n");
			rc = 1;
			continue;
		}
		if ((st.mode & X_IFMT) == X_IFDIR) {
			int n = 0, k;
			char **names = list_dir(path, &n);

			if (!names) {
				ers("ls: ");
				ers(path);
				ers(": cannot open dir\n");
				rc = 1;
				continue;
			}
			sort_names(names, n);
			if (all) {
				char *p1 = path_join(path, ".");
				char *p2 = path_join(path, "..");

				ls_one(p1, longfmt);
				ls_one(p2, longfmt);
				xfree(p1);
				xfree(p2);
			}
			for (k = 0; k < n; k++) {
				char *full = path_join(path, names[k]);

				ls_one(full, longfmt);
				xfree(full);
			}
			free_names(names, n);
		} else {
			ls_one(path, longfmt);
		}
	}
	(void)did;
	return rc;
}

static int cat_one(const char *path)
{
	long fd;

	if (scmp(path, "-") == 0)
		return copy_stream(0, 1, ~0ULL, 1) < 0 ? 1 : 0;
	fd = sys6(SYS_open, (long)path, O_RDONLY, 0, 0, 0, 0);
	if (fd < 0) {
		ers("cat: ");
		ers(path);
		ers(": open failed\n");
		return 1;
	}
	{
		int rc = copy_stream((int)fd, 1, ~0ULL, 0) < 0 ? 1 : 0;

		sys6(SYS_close, fd, 0, 0, 0, 0, 0);
		return rc;
	}
}

static int bi_cat(int argc, char **argv)
{
	int i, rc = 0;

	if (argc < 2)
		return copy_stream(0, 1, ~0ULL, 1) < 0 ? 1 : 0;
	for (i = 1; i < argc; i++)
		if (cat_one(argv[i]) != 0)
			rc = 1;
	return rc;
}

/* パス単位のコピー (ファイル/リンク/ディレクトリ再帰) */
static int copy_path(const char *src, const char *dst, int recursive);

static int copy_file(const char *src, const char *dst, unsigned short mode)
{
	long in = sys6(SYS_open, (long)src, O_RDONLY, 0, 0, 0, 0);
	long out;
	int rc;

	if (in < 0) {
		ers("cp: ");
		ers(src);
		ers(": open failed\n");
		return 1;
	}
	out = sys6(SYS_open, (long)dst, O_WRONLY | O_CREAT | O_TRUNC, mode & 07777, 0, 0, 0);
	if (out < 0) {
		ers("cp: ");
		ers(dst);
		ers(": create failed\n");
		sys6(SYS_close, in, 0, 0, 0, 0, 0);
		return 1;
	}
	rc = copy_stream((int)in, (int)out, ~0ULL, 0) < 0 ? 1 : 0;
	sys6(SYS_close, in, 0, 0, 0, 0, 0);
	sys6(SYS_close, out, 0, 0, 0, 0, 0);
	sys6(SYS_chmod, (long)dst, mode & 07777, 0, 0, 0, 0);
	return rc;
}

static int copy_path(const char *src, const char *dst, int recursive)
{
	struct xstat st;

	if (xstat(src, &st, 1) < 0) {
		ers("cp: ");
		ers(src);
		ers(": stat failed\n");
		return 1;
	}
	if ((st.mode & X_IFMT) == X_IFDIR) {
		int n = 0, k, rc = 0;
		char **names;

		if (!recursive) {
			ers("cp: ");
			ers(src);
			ers(": is a directory (use -r)\n");
			return 1;
		}
		if (sys6(SYS_mkdir, (long)dst, st.mode & 07777, 0, 0, 0, 0) < 0) {
			struct xstat dst_st;

			if (xstat(dst, &dst_st, 1) < 0 || (dst_st.mode & X_IFMT) != X_IFDIR) {
				ers("cp: ");
				ers(dst);
				ers(": mkdir failed\n");
				return 1;
			}
		}
		names = list_dir(src, &n);
		if (!names)
			return 1;
		for (k = 0; k < n; k++) {
			char *s2 = path_join(src, names[k]);
			char *d2 = path_join(dst, names[k]);

			if (copy_path(s2, d2, recursive) != 0)
				rc = 1;
			xfree(s2);
			xfree(d2);
		}
		free_names(names, n);
		sys6(SYS_chmod, (long)dst, st.mode & 07777, 0, 0, 0, 0);
		return rc;
	}
	if ((st.mode & X_IFMT) == X_IFLNK) {
		char tgt[1024];
		long r = sys6(SYS_readlink, (long)src, (long)tgt, sizeof(tgt) - 1, 0, 0, 0);

		if (r < 0)
			return 1;
		tgt[r] = 0;
		sys6(SYS_unlink, (long)dst, 0, 0, 0, 0, 0);
		if (sys6(SYS_symlink, (long)tgt, (long)dst, 0, 0, 0, 0) < 0) {
			ers("cp: ");
			ers(dst);
			ers(": symlink failed\n");
			return 1;
		}
		return 0;
	}
	return copy_file(src, dst, st.mode);
}

static int delete_path(const char *path, int recursive, int force)
{
	struct xstat st;

	if (xstat(path, &st, 1) < 0) {
		if (!force) {
			ers("rm: ");
			ers(path);
			ers(": no such file\n");
			return 1;
		}
		return 0;
	}
	if ((st.mode & X_IFMT) == X_IFDIR) {
		int n = 0, k, rc = 0;
		char **names;

		if (!recursive) {
			ers("rm: ");
			ers(path);
			ers(": is a directory (use -r)\n");
			return 1;
		}
		names = list_dir(path, &n);
		if (names) {
			for (k = 0; k < n; k++) {
				char *c = path_join(path, names[k]);

				if (delete_path(c, recursive, force) != 0)
					rc = 1;
				xfree(c);
			}
			free_names(names, n);
		}
		if (sys6(SYS_rmdir, (long)path, 0, 0, 0, 0, 0) < 0) {
			ers("rm: ");
			ers(path);
			ers(": rmdir failed\n");
			rc = 1;
		}
		return rc;
	}
	if (sys6(SYS_unlink, (long)path, 0, 0, 0, 0, 0) < 0) {
		ers("rm: ");
		ers(path);
		ers(": unlink failed\n");
		return 1;
	}
	return 0;
}

static int bi_cp(int argc, char **argv)
{
	int i = 1, recursive = 0;
	const char *dst;
	struct xstat st;

	while (i < argc && argv[i][0] == '-' && argv[i][1]) {
		int j;

		for (j = 1; argv[i][j]; j++)
			if (argv[i][j] == 'r' || argv[i][j] == 'R')
				recursive = 1;
		i++;
	}
	if (argc - i < 2) {
		ers("usage: cp [-r] src... dst\n");
		return 1;
	}
	dst = argv[argc - 1];
	if (argc - i > 2) {
		if (xstat(dst, &st, 1) < 0 || (st.mode & X_IFMT) != X_IFDIR) {
			ers("cp: target is not a directory\n");
			return 1;
		}
	}
	{
		int rc = 0;

		for (; i < argc - 1; i++) {
			const char *target = dst;
			char *joined = 0;

			if (xstat(dst, &st, 1) == 0 && (st.mode & X_IFMT) == X_IFDIR) {
				const char *base = argv[i];
				const char *slash = schr(base, '/');

				while (slash) {
					base = slash + 1;
					slash = schr(base, '/');
				}
				joined = path_join(dst, base);
				target = joined;
			}
			if (copy_path(argv[i], target, recursive) != 0)
				rc = 1;
			xfree(joined);
		}
		return rc;
	}
}

static int bi_mv(int argc, char **argv)
{
	int i = 1, rc = 0;
	const char *dst;
	struct xstat st;

	if (argc < 3) {
		ers("usage: mv src... dst\n");
		return 1;
	}
	dst = argv[argc - 1];
	for (; i < argc - 1; i++) {
		const char *target = dst;
		char *joined = 0;
		long r;

		if (xstat(dst, &st, 1) == 0 && (st.mode & X_IFMT) == X_IFDIR) {
			const char *base = argv[i];
			const char *slash = schr(base, '/');

			while (slash) {
				base = slash + 1;
				slash = schr(base, '/');
			}
			joined = path_join(dst, base);
			target = joined;
		}
		r = sys6(SYS_rename, (long)argv[i], (long)target, 0, 0, 0, 0);
		if (r < 0) {
			if (r == -18) {	/* EXDEV: コピーして消す */
				if (copy_path(argv[i], target, 1) == 0)
					delete_path(argv[i], 1, 1);
				else
					rc = 1;
			} else {
				ers("mv: ");
				ers(argv[i]);
				ers(": rename failed\n");
				rc = 1;
			}
		}
		xfree(joined);
	}
	return rc;
}

static int bi_rm(int argc, char **argv)
{
	int i = 1, recursive = 0, force = 0, rc = 0;

	while (i < argc && argv[i][0] == '-' && argv[i][1]) {
		int j;

		for (j = 1; argv[i][j]; j++) {
			if (argv[i][j] == 'r' || argv[i][j] == 'R')
				recursive = 1;
			else if (argv[i][j] == 'f')
				force = 1;
		}
		i++;
	}
	if (i >= argc) {
		ers("usage: rm [-rf] path...\n");
		return 1;
	}
	for (; i < argc; i++)
		if (delete_path(argv[i], recursive, force) != 0)
			rc = 1;
	return rc;
}

static int bi_mkdir(int argc, char **argv)
{
	int i = 1, parents = 0, rc = 0;
	long mode = 0755;

	while (i < argc && argv[i][0] == '-' && argv[i][1]) {
		int j;

		for (j = 1; argv[i][j]; j++)
			if (argv[i][j] == 'p')
				parents = 1;
		i++;
	}
	for (; i < argc; i++) {
		if (parents) {
			char tmp[1024];
			int k, l = slen(argv[i]);

			if (l >= (int)sizeof(tmp))
				l = sizeof(tmp) - 1;
			memcpy(tmp, argv[i], l);
			tmp[l] = 0;
			for (k = 1; k <= l; k++) {
				if (tmp[k] == '/' || tmp[k] == 0) {
					char save = tmp[k];

					tmp[k] = 0;
					sys6(SYS_mkdir, (long)tmp, mode, 0, 0, 0, 0);
					tmp[k] = save;
				}
			}
		} else if (sys6(SYS_mkdir, (long)argv[i], mode, 0, 0, 0, 0) < 0) {
			ers("mkdir: ");
			ers(argv[i]);
			ers(": failed\n");
			rc = 1;
		}
	}
	return rc;
}

static int bi_rmdir(int argc, char **argv)
{
	int i, rc = 0;

	for (i = 1; i < argc; i++)
		if (sys6(SYS_rmdir, (long)argv[i], 0, 0, 0, 0, 0) < 0) {
			ers("rmdir: ");
			ers(argv[i]);
			ers(": failed\n");
			rc = 1;
		}
	return rc;
}

static int bi_touch(int argc, char **argv)
{
	int i, rc = 0;

	for (i = 1; i < argc; i++) {
		long fd = sys6(SYS_open, (long)argv[i], O_WRONLY | O_CREAT, 0644, 0, 0, 0);

		if (fd < 0) {
			ers("touch: ");
			ers(argv[i]);
			ers(": failed\n");
			rc = 1;
		} else
			sys6(SYS_close, fd, 0, 0, 0, 0, 0);
	}
	return rc;
}

static int bi_chmod(int argc, char **argv)
{
	long mode;
	int i, rc = 0;

	if (argc < 3 || satol(argv[1], &mode) < 0) {
		ers("usage: chmod <octal-mode> path...\n");
		return 1;
	}
	for (i = 2; i < argc; i++)
		if (sys6(SYS_chmod, (long)argv[i], mode, 0, 0, 0, 0) < 0) {
			ers("chmod: ");
			ers(argv[i]);
			ers(": failed\n");
			rc = 1;
		}
	return rc;
}

static int bi_ln(int argc, char **argv)
{
	int i = 1, sym = 0;

	if (i < argc && scmp(argv[i], "-s") == 0) {
		sym = 1;
		i++;
	}
	if (argc - i != 2) {
		ers("usage: ln [-s] target linkname\n");
		return 1;
	}
	if (sym) {
		if (sys6(SYS_symlink, (long)argv[i], (long)argv[i + 1], 0, 0, 0, 0) < 0) {
			ers("ln: symlink failed\n");
			return 1;
		}
	} else {
		if (sys6(SYS_link, (long)argv[i], (long)argv[i + 1], 0, 0, 0, 0) < 0) {
			ers("ln: link failed\n");
			return 1;
		}
	}
	return 0;
}

/* ---- dd ---- */
static int bi_dd(int argc, char **argv)
{
	const char *in_path = 0, *out_path = 0;
	unsigned long long bs = 512, count = ~0ULL, skip = 0, seek = 0;
	int notrunc = 0, quiet = 0, i;
	long in = 0, out = 1;
	unsigned long long done = 0, bytes_done = 0;
	char *buf;
	int seekable_in = 0, seekable_out = 0;

	for (i = 1; i < argc; i++) {
		const char *a = argv[i];
		const char *eq = schr(a, '=');

		if (!eq) {
			ers("dd: bad arg (key=value expected)\n");
			return 1;
		}
		if (sstarts(a, "if="))
			in_path = eq + 1;
		else if (sstarts(a, "of="))
			out_path = eq + 1;
		else if (sstarts(a, "bs=")) {
			if (satosz(eq + 1, &bs) < 0 || bs == 0)
				return 1;
		} else if (sstarts(a, "count=")) {
			if (satosz(eq + 1, &count) < 0)
				return 1;
		} else if (sstarts(a, "skip=")) {
			if (satosz(eq + 1, &skip) < 0)
				return 1;
		} else if (sstarts(a, "seek=")) {
			if (satosz(eq + 1, &seek) < 0)
				return 1;
		} else if (sstarts(a, "conv=")) {
			if (schr(eq + 1, 'n') && sstarts(eq + 1, "notrunc"))
				notrunc = 1;
		} else if (sstarts(a, "status=")) {
			if (sstarts(eq + 1, "none"))
				quiet = 1;
		} else {
			ers("dd: unknown operand\n");
			return 1;
		}
	}
	if (bs > 1024 * 1024)
		bs = 1024 * 1024;
	buf = xmalloc_z(bs);
	if (in_path) {
		in = sys6(SYS_open, (long)in_path, O_RDONLY, 0, 0, 0, 0);
		if (in < 0) {
			ers("dd: if: open failed\n");
			xfree(buf);
			return 1;
		}
	}
	if (out_path) {
		out = sys6(SYS_open, (long)out_path,
			   O_WRONLY | O_CREAT | (notrunc ? 0 : O_TRUNC), 0644, 0, 0, 0);
		if (out < 0) {
			ers("dd: of: open failed\n");
			xfree(buf);
			return 1;
		}
	}
	if (in_path && sys6(SYS_lseek, in, 0, SEEK_CUR, 0, 0, 0) >= 0)
		seekable_in = 1;
	if (out_path && sys6(SYS_lseek, out, 0, SEEK_CUR, 0, 0, 0) >= 0)
		seekable_out = 1;
	if (skip) {
		if (seekable_in)
			sys6(SYS_lseek, in, (long)(skip * bs), SEEK_SET, 0, 0, 0);
		else {
			unsigned long long left = skip * bs;

			while (left) {
				long want = left > bs ? (long)bs : (long)left;
				long r = (in_path || g_in_child || !g_interactive)
					? sys6(SYS_read, (int)in, (long)buf, want, 0, 0, 0)
					: stdin_read(buf, want);

				if (r <= 0)
					break;
				left -= (unsigned long long)r;
			}
		}
	}
	if (seek && seekable_out)
		sys6(SYS_lseek, out, (long)(seek * bs), SEEK_SET, 0, 0, 0);
	while (done < count) {
		long want = (long)bs;
		long r, woff = 0;

		/* count はブロック数。バイト数である want との比較で
		 * クランプすると最終ブロックが count-done バイトに
		 * 化ける (単位混在バグ) ため、want は常に bs のまま。 */
		if (in_path || g_in_child || !g_interactive)
			r = sys6(SYS_read, (int)in, (long)buf, want, 0, 0, 0);
		else
			r = stdin_read(buf, want);
		if (r <= 0)
			break;
		while (woff < r) {
			long w;

			if (seek && seekable_out) {
				w = xpwrite64(out, buf + woff, r - woff,
					      seek * bs + done * bs + (unsigned long long)woff);
			} else
				w = sys6(SYS_write, out, (long)(buf + woff), r - woff, 0, 0, 0);
			if (w <= 0) {
				ers("dd: write failed\n");
				if (in_path)
					sys6(SYS_close, in, 0, 0, 0, 0, 0);
				if (out_path)
					sys6(SYS_close, out, 0, 0, 0, 0, 0);
				xfree(buf);
				return 1;
			}
			woff += w;
		}
		bytes_done += (unsigned long long)r;
		done++;
		if (r < want)
			break;
	}
	if (!quiet)
		outf(2, "%llu bytes copied\n", bytes_done);
	if (in_path)
		sys6(SYS_close, in, 0, 0, 0, 0, 0);
	if (out_path)
		sys6(SYS_close, out, 0, 0, 0, 0, 0);
	xfree(buf);
	(void)done;
	return 0;
}

/* ---- hexdump ---- */
static int dump_stream(int fd, int use_reader)
{
	unsigned long long off = 0;
	unsigned char buf[16];

	for (;;) {
		long r, i;

		if (use_reader)
			r = stdin_read((char *)buf, 16);
		else
			r = sys6(SYS_read, fd, (long)buf, 16, 0, 0, 0);
		if (r <= 0)
			break;
		outf(1, "%08llx  ", off);
		for (i = 0; i < 16; i++) {
			if (i < r)
				outf(1, "%02x ", buf[i]);
			else
				wrs("   ");
			if (i == 7)
				wrs(" ");
		}
		wrs(" |");
		for (i = 0; i < r; i++)
			outf(1, "%c", (buf[i] >= 0x20 && buf[i] < 0x7f) ? buf[i] : '.');
		wrs("|\n");
		off += (unsigned long long)r;
		if (r < 16)
			break;
	}
	outf(1, "%08llx\n", off);
	return 0;
}

static int bi_hexdump(int argc, char **argv)
{
	int i, rc = 0;

	if (argc < 2)
		return dump_stream(0, 1);
	for (i = 1; i < argc; i++) {
		long fd;

		if (scmp(argv[i], "-") == 0) {
			dump_stream(0, 1);
			continue;
		}
		fd = sys6(SYS_open, (long)argv[i], O_RDONLY, 0, 0, 0, 0);
		if (fd < 0) {
			ers("hexdump: ");
			ers(argv[i]);
			ers(": open failed\n");
			rc = 1;
			continue;
		}
		dump_stream((int)fd, 0);
		sys6(SYS_close, fd, 0, 0, 0, 0, 0);
	}
	return rc;
}

/* ---- MD5 (RFC 1321) ---- */
struct md5ctx {
	unsigned int h[4];
	unsigned long long bytes;
	unsigned char buf[64];
	int buflen;
};

static const unsigned int md5_k[64] = {
	0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
	0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
	0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
	0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391
};
static const unsigned char md5_s[64] = {
	7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
	5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
	4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
	6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21
};

static unsigned int rol32(unsigned int v, int n)
{
	return (v << n) | (v >> (32 - n));
}

static void md5_block(struct md5ctx *c, const unsigned char *p)
{
	unsigned int w[16], a, b, cc, d, f;
	int i, g;

	for (i = 0; i < 16; i++)
		w[i] = (unsigned int)p[i * 4] | ((unsigned int)p[i * 4 + 1] << 8) |
		       ((unsigned int)p[i * 4 + 2] << 16) | ((unsigned int)p[i * 4 + 3] << 24);
	a = c->h[0];
	b = c->h[1];
	cc = c->h[2];
	d = c->h[3];
	for (i = 0; i < 64; i++) {
		if (i < 16) {
			f = (b & cc) | (~b & d);
			g = i;
		} else if (i < 32) {
			f = (d & b) | (~d & cc);
			g = (5 * i + 1) & 15;
		} else if (i < 48) {
			f = b ^ cc ^ d;
			g = (3 * i + 5) & 15;
		} else {
			f = cc ^ (b | ~d);
			g = (7 * i) & 15;
		}
		f += a + md5_k[i] + w[g];
		a = d;
		d = cc;
		cc = b;
		b += rol32(f, md5_s[i]);
	}
	c->h[0] += a;
	c->h[1] += b;
	c->h[2] += cc;
	c->h[3] += d;
}

static void md5_init(struct md5ctx *c)
{
	c->h[0] = 0x67452301;
	c->h[1] = 0xefcdab89;
	c->h[2] = 0x98badcfe;
	c->h[3] = 0x10325476;
	c->bytes = 0;
	c->buflen = 0;
}

static void md5_update(struct md5ctx *c, const unsigned char *p, unsigned long n)
{
	c->bytes += n;
	while (n) {
		unsigned long take = 64 - (unsigned long)c->buflen;

		if (take > n)
			take = n;
		memcpy(c->buf + c->buflen, p, take);
		c->buflen += (int)take;
		p += take;
		n -= take;
		if (c->buflen == 64) {
			md5_block(c, c->buf);
			c->buflen = 0;
		}
	}
}

static void md5_final(struct md5ctx *c, unsigned char out[16])
{
	unsigned long long bits = c->bytes * 8;
	unsigned char pad = 0x80;
	int i;

	md5_update(c, &pad, 1);
	pad = 0;
	while (c->buflen != 56)
		md5_update(c, &pad, 1);
	/* ただし bytes は増えてしまうので長さは先に控えた bits を使う */
	{
		unsigned char lb[8];

		for (i = 0; i < 8; i++)
			lb[i] = (unsigned char)(bits >> (8 * i));
		/* buflen は 56 のはず: 残り 8 バイトを直接流す */
		memcpy(c->buf + 56, lb, 8);
		md5_block(c, c->buf);
	}
	for (i = 0; i < 4; i++) {
		out[i * 4] = (unsigned char)c->h[i];
		out[i * 4 + 1] = (unsigned char)(c->h[i] >> 8);
		out[i * 4 + 2] = (unsigned char)(c->h[i] >> 16);
		out[i * 4 + 3] = (unsigned char)(c->h[i] >> 24);
	}
}

/* ---- SHA-256 (FIPS 180-4) ---- */
struct sha256ctx {
	unsigned int h[8];
	unsigned long long bytes;
	unsigned char buf[64];
	int buflen;
};

static const unsigned int sha256_k[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
	0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
	0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
	0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
	0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
	0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

static unsigned int ror32(unsigned int v, int n)
{
	return (v >> n) | (v << (32 - n));
}

static void sha256_block(struct sha256ctx *c, const unsigned char *p)
{
	unsigned int w[64], a, b, cc, d, e, f, g, h, t1, t2;
	int i;

	for (i = 0; i < 16; i++)
		w[i] = ((unsigned int)p[i * 4] << 24) | ((unsigned int)p[i * 4 + 1] << 16) |
		       ((unsigned int)p[i * 4 + 2] << 8) | (unsigned int)p[i * 4 + 3];
	for (i = 16; i < 64; i++) {
		unsigned int s0 = ror32(w[i - 15], 7) ^ ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
		unsigned int s1 = ror32(w[i - 2], 17) ^ ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);

		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	a = c->h[0]; b = c->h[1]; cc = c->h[2]; d = c->h[3];
	e = c->h[4]; f = c->h[5]; g = c->h[6]; h = c->h[7];
	for (i = 0; i < 64; i++) {
		unsigned int S1 = ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25);
		unsigned int ch = (e & f) ^ (~e & g);
		unsigned int S0 = ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22);
		unsigned int mj = (a & b) ^ (a & cc) ^ (b & cc);

		t1 = h + S1 + ch + sha256_k[i] + w[i];
		t2 = S0 + mj;
		h = g; g = f; f = e; e = d + t1;
		d = cc; cc = b; b = a; a = t1 + t2;
	}
	c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
	c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}

static void sha256_init(struct sha256ctx *c)
{
	static const unsigned int h0[8] = {
		0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
		0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
	};

	memcpy(c->h, h0, sizeof(h0));
	c->bytes = 0;
	c->buflen = 0;
}

static void sha256_update(struct sha256ctx *c, const unsigned char *p, unsigned long n)
{
	c->bytes += n;
	while (n) {
		unsigned long take = 64 - (unsigned long)c->buflen;

		if (take > n)
			take = n;
		memcpy(c->buf + c->buflen, p, take);
		c->buflen += (int)take;
		p += take;
		n -= take;
		if (c->buflen == 64) {
			sha256_block(c, c->buf);
			c->buflen = 0;
		}
	}
}

static void sha256_final(struct sha256ctx *c, unsigned char out[32])
{
	unsigned long long bits = c->bytes * 8;
	unsigned char pad = 0x80;
	int i;

	sha256_update(c, &pad, 1);
	pad = 0;
	while (c->buflen != 56)
		sha256_update(c, &pad, 1);
	{
		unsigned char lb[8];

		for (i = 0; i < 8; i++)
			lb[i] = (unsigned char)(bits >> (56 - 8 * i));
		memcpy(c->buf + 56, lb, 8);
		sha256_block(c, c->buf);
	}
	for (i = 0; i < 8; i++) {
		out[i * 4] = (unsigned char)(c->h[i] >> 24);
		out[i * 4 + 1] = (unsigned char)(c->h[i] >> 16);
		out[i * 4 + 2] = (unsigned char)(c->h[i] >> 8);
		out[i * 4 + 3] = (unsigned char)c->h[i];
	}
}

static void print_hex(const unsigned char *p, int n)
{
	static const char *hexd = "0123456789abcdef";
	char buf[65];
	int i;

	for (i = 0; i < n; i++) {
		buf[i * 2] = hexd[p[i] >> 4];
		buf[i * 2 + 1] = hexd[p[i] & 15];
	}
	buf[n * 2] = 0;
	wrs(buf);
}

/* ハッシュ計算: fd から (use_reader ならシェルの stdin から)。digest へ書く */
static void hash_stream(int fd, int use_reader, int is_sha, unsigned char *digest)
{
	struct md5ctx m5;
	struct sha256ctx s2;
	unsigned char buf[8192];

	if (is_sha)
		sha256_init(&s2);
	else
		md5_init(&m5);
	for (;;) {
		long r;

		if (use_reader)
			r = stdin_read((char *)buf, sizeof(buf));
		else
			r = sys6(SYS_read, fd, (long)buf, sizeof(buf), 0, 0, 0);
		if (r <= 0)
			break;
		if (is_sha)
			sha256_update(&s2, buf, (unsigned long)r);
		else
			md5_update(&m5, buf, (unsigned long)r);
	}
	if (is_sha)
		sha256_final(&s2, digest);
	else
		md5_final(&m5, digest);
}

static int hash_cmd(int argc, char **argv, int is_sha)
{
	unsigned char digest[32];
	int i, rc = 0;

	if (argc < 2) {
		hash_stream(0, 1, is_sha, digest);
		print_hex(digest, is_sha ? 32 : 16);
		wrs("  -\n");
		return 0;
	}
	for (i = 1; i < argc; i++) {
		long fd;

		if (scmp(argv[i], "-") == 0) {
			hash_stream(0, 1, is_sha, digest);
			print_hex(digest, is_sha ? 32 : 16);
			wrs("  -\n");
			continue;
		}
		fd = sys6(SYS_open, (long)argv[i], O_RDONLY, 0, 0, 0, 0);
		if (fd < 0) {
			ers(is_sha ? "sha256sum: " : "md5sum: ");
			ers(argv[i]);
			ers(": open failed\n");
			rc = 1;
			continue;
		}
		hash_stream((int)fd, 0, is_sha, digest);
		sys6(SYS_close, fd, 0, 0, 0, 0, 0);
		print_hex(digest, is_sha ? 32 : 16);
		wrs("  ");
		wrs(argv[i]);
		wrs("\n");
	}
	return rc;
}

static int bi_md5sum(int argc, char **argv)
{
	return hash_cmd(argc, argv, 0);
}

static int bi_sha256sum(int argc, char **argv)
{
	return hash_cmd(argc, argv, 1);
}

/* ---- mount / umount / losetup ---- */
#define MS_RDONLY 1
#define MS_REMOUNT 32
#define MS_BIND 4096
#define MS_MOVE 8192
#define LOOP_SET_FD 0x4C00
#define LOOP_CLR_FD 0x4C01
#define LOOP_CTL_GET_FREE 0x4C82

static int setup_loop(const char *file, char *loopdev_out, int outcap)
{
	long ctl = sys6(SYS_open, (long)"/dev/loop-control", O_RDWR, 0, 0, 0, 0);
	long n, fd, lfd;
	char dev[32];
	int i;

	if (ctl < 0)
		return -1;
	n = sys6(SYS_ioctl, ctl, LOOP_CTL_GET_FREE, 0, 0, 0, 0);
	sys6(SYS_close, ctl, 0, 0, 0, 0, 0);
	if (n < 0)
		return -1;
	/* "/dev/loop" + 番号 */
	{
		const char *pfx = "/dev/loop";
		int l = 0;

		while (pfx[l]) {
			dev[l] = pfx[l];
			l++;
		}
		if (n >= 10) {
			dev[l++] = '0' + (char)(n / 10);
			dev[l++] = '0' + (char)(n % 10);
		} else
			dev[l++] = '0' + (char)n;
		dev[l] = 0;
	}
	fd = sys6(SYS_open, (long)file, O_RDWR | O_LARGEFILE, 0, 0, 0, 0);
	if (fd < 0)
		return -1;
	lfd = sys6(SYS_open, (long)dev, O_RDWR, 0, 0, 0, 0);
	if (lfd < 0 || sys6(SYS_ioctl, lfd, LOOP_SET_FD, fd, 0, 0, 0) < 0) {
		if (lfd >= 0)
			sys6(SYS_close, lfd, 0, 0, 0, 0, 0);
		sys6(SYS_close, fd, 0, 0, 0, 0, 0);
		return -1;
	}
	sys6(SYS_close, lfd, 0, 0, 0, 0, 0);
	sys6(SYS_close, fd, 0, 0, 0, 0, 0);
	for (i = 0; dev[i] && i < outcap - 1; i++)
		loopdev_out[i] = dev[i];
	loopdev_out[i] = 0;
	return 0;
}

static int bi_mount(int argc, char **argv)
{
	const char *type = 0, *src = 0, *dst = 0;
	char opts[256];
	int i = 1, have_opts = 0;
	unsigned long flags = 0;
	char loopdev[32];
	int use_loop = 0;

	opts[0] = 0;
	while (i < argc) {
		if (scmp(argv[i], "-t") == 0 && i + 1 < argc) {
			type = argv[i + 1];
			i += 2;
		} else if (scmp(argv[i], "-o") == 0 && i + 1 < argc) {
			const char *o = argv[i + 1];
			char tmp[256];
			int k = 0;

			while (o[k] && k < 250) {
				tmp[k] = o[k];
				k++;
			}
			tmp[k] = 0;
			/* 既知の語を flags 化し、残りを data 文字列へ */
			{
				char *p = tmp, data[256];
				int dl = 0;

				data[0] = 0;
				while (1) {
					char *comma = (char *)schr(p, ',');
					int wl = comma ? (int)(comma - p) : slen(p);
					char word[64];
					int w;

					if (wl > 60)
						wl = 60;
					memcpy(word, p, wl);
					word[wl] = 0;
					if (scmp(word, "ro") == 0)
						flags |= MS_RDONLY;
					else if (scmp(word, "rw") == 0)
						flags &= ~MS_RDONLY;
					else if (scmp(word, "bind") == 0)
						flags |= MS_BIND;
					else if (scmp(word, "move") == 0)
						flags |= MS_MOVE;
					else if (scmp(word, "remount") == 0)
						flags |= MS_REMOUNT;
					else if (scmp(word, "loop") == 0)
						use_loop = 1;
					else if (wl > 0) {
						if (dl > 0)
							data[dl++] = ',';
						for (w = 0; w < wl; w++)
							data[dl++] = word[w];
						data[dl] = 0;
					}
					if (!comma)
						break;
					p = comma + 1;
				}
				memcpy(opts, data, dl + 1);
				have_opts = dl > 0;
			}
			i += 2;
		} else if (scmp(argv[i], "-r") == 0) {
			flags |= MS_RDONLY;
			i++;
		} else if (argv[i][0] == '-') {
			i++;	/* 未知の短いオプションは読み飛ばす */
		} else if (!src) {
			src = argv[i++];
		} else if (!dst) {
			dst = argv[i++];
		} else
			i++;
	}
	if (!src || !dst) {
		/* 引数なし: /proc/mounts を表示 */
		if (!src) {
			char *m = read_all("/proc/mounts", 0);

			if (m) {
				wrs(m);
				xfree(m);
			}
			return 0;
		}
		ers("usage: mount [-t type] [-o opts] src dst\n");
		return 1;
	}
	if (use_loop) {
		if (setup_loop(src, loopdev, sizeof(loopdev)) < 0) {
			ers("mount: loop setup failed\n");
			return 1;
		}
		src = loopdev;
		outf(2, "mount: %s on %s (loop)\n", src, dst);
	}
	if (type) {
		if (sys6(SYS_mount, (long)src, (long)dst, (long)type, flags,
			 have_opts ? (long)opts : 0, 0) < 0) {
			ers("mount: failed\n");
			return 1;
		}
		outf(1, "mounted %s on %s type %s\n", src, dst, type);
		return 0;
	}
	{
		static const char *const try_types[] = { "xfs", "ext4", "ext3", "vfat", "tmpfs", "proc", "sysfs", "devpts", 0 };
		int t;

		for (t = 0; try_types[t]; t++) {
			if (sys6(SYS_mount, (long)src, (long)dst, (long)try_types[t], flags,
				 have_opts ? (long)opts : 0, 0) == 0) {
				outf(1, "mounted %s on %s type %s\n", src, dst, try_types[t]);
				return 0;
			}
		}
		ers("mount: all filesystem types failed\n");
		return 1;
	}
}

static int bi_umount(int argc, char **argv)
{
	int i = 1, rc = 0;
	unsigned long flags = 0;

	while (i < argc && argv[i][0] == '-') {
		int j;

		for (j = 1; argv[i][j]; j++) {
			if (argv[i][j] == 'l')
				flags |= 2;	/* MNT_DETACH */
			else if (argv[i][j] == 'f')
				flags |= 1;	/* MNT_FORCE */
		}
		i++;
	}
	for (; i < argc; i++)
		if (sys6(SYS_umount2, (long)argv[i], flags, 0, 0, 0, 0) < 0) {
			ers("umount: ");
			ers(argv[i]);
			ers(": failed\n");
			rc = 1;
		}
	return rc;
}

static int bi_losetup(int argc, char **argv)
{
	if (argc >= 2 && scmp(argv[1], "-f") == 0) {
		long ctl = sys6(SYS_open, (long)"/dev/loop-control", O_RDWR, 0, 0, 0, 0);
		long n;

		if (ctl < 0) {
			ers("losetup: no loop-control\n");
			return 1;
		}
		n = sys6(SYS_ioctl, ctl, LOOP_CTL_GET_FREE, 0, 0, 0, 0);
		sys6(SYS_close, ctl, 0, 0, 0, 0, 0);
		outf(1, "/dev/loop%ld\n", n);
		return 0;
	}
	if (argc >= 2 && scmp(argv[1], "-d") == 0 && argc >= 3) {
		long lfd = sys6(SYS_open, (long)argv[2], O_RDWR, 0, 0, 0, 0);
		int rc;

		if (lfd < 0) {
			ers("losetup: open failed\n");
			return 1;
		}
		rc = sys6(SYS_ioctl, lfd, LOOP_CLR_FD, 0, 0, 0, 0) < 0 ? 1 : 0;
		sys6(SYS_close, lfd, 0, 0, 0, 0, 0);
		if (rc)
			ers("losetup: detach failed\n");
		return rc;
	}
	if (argc >= 3) {
		long fd = sys6(SYS_open, (long)argv[2], O_RDWR | O_LARGEFILE, 0, 0, 0, 0);
		long lfd;
		int rc;

		if (fd < 0) {
			ers("losetup: file open failed\n");
			return 1;
		}
		lfd = sys6(SYS_open, (long)argv[1], O_RDWR, 0, 0, 0, 0);
		if (lfd < 0) {
			ers("losetup: loop open failed\n");
			sys6(SYS_close, fd, 0, 0, 0, 0, 0);
			return 1;
		}
		rc = sys6(SYS_ioctl, lfd, LOOP_SET_FD, fd, 0, 0, 0) < 0 ? 1 : 0;
		sys6(SYS_close, lfd, 0, 0, 0, 0, 0);
		sys6(SYS_close, fd, 0, 0, 0, 0, 0);
		if (rc)
			ers("losetup: set failed\n");
		return rc;
	}
	/* 一覧: /sys/block/loopN/loop/backing_file */
	{
		int n = 0, k;
		char **names = list_dir("/sys/block", &n);

		if (names) {
			for (k = 0; k < n; k++) {
				char p[300], *content;

				if (!sstarts(names[k], "loop"))
					continue;
				scpy(p, "/sys/block/");
				scpy(p + slen(p), names[k]);
				scpy(p + slen(p), "/loop/backing_file");
				content = read_all(p, 0);
				if (content && content[0]) {
					outf(1, "/dev/%s: %s", names[k], content);
					if (!schr(content, '\n'))
						wrs("\n");
				}
				xfree(content);
			}
			free_names(names, n);
		}
		return 0;
	}
}

/* ---- MTD ---- */
#define MEMGETINFO 0x40204D01	/* MIPS _IOR(M,1,32) (generic 0x80204D01 is ENOTTY on MIPS) */
#define MEMERASE   0x80084D02	/* MIPS _IOW(M,2,8) (generic 0x40084D02 is ditto; same value as mtdtool) */
#define KNL_A_START 0x100000UL
#define KNL_A_END   0x380000UL

struct mtd_info_user {
	unsigned char type;
	unsigned int flags, size, erasesize, writesize, oobsize;
	unsigned long long padding;
};

static int mtd_get_info(const char *dev, struct mtd_info_user *info)
{
	long fd = sys6(SYS_open, (long)dev, O_RDWR, 0, 0, 0, 0);
	int rc;

	if (fd < 0)
		return -1;
	rc = (int)sys6(SYS_ioctl, fd, MEMGETINFO, (long)info, 0, 0, 0);
	sys6(SYS_close, fd, 0, 0, 0, 0, 0);
	return rc;
}

static int bi_mtdinfo(int argc, char **argv)
{
	int i;
	char *pm;

	(void)argc;
	(void)argv;
	pm = read_all("/proc/mtd", 0);
	if (pm) {
		wrs(pm);
		xfree(pm);
	}
	for (i = 0; i < 4; i++) {
		char dev[16];
		struct mtd_info_user info;

		scpy(dev, "/dev/mtd");
		dev[8] = '0' + (char)i;
		dev[9] = 0;
		if (mtd_get_info(dev, &info) == 0)
			outf(1, "%s: size=%u erasesize=%u writesize=%u\n",
			     dev, info.size, info.erasesize, info.writesize);
	}
	return 0;
}

static int parse_off(const char *s, unsigned long *out)
{
	long v;

	if (satol(s, &v) < 0 || v < 0)
		return -1;
	*out = (unsigned long)v;
	return 0;
}

static int bi_mtdread(int argc, char **argv)
{
	unsigned long off, len;
	long fd, out;
	unsigned long long done = 0;

	if (argc < 4 || parse_off(argv[1], &off) < 0 || parse_off(argv[2], &len) < 0) {
		ers("usage: mtdread <spi-offset> <length> <outfile>\n");
		return 1;
	}
	fd = sys6(SYS_open, (long)"/dev/mtd0", O_RDONLY, 0, 0, 0, 0);
	if (fd < 0) {
		ers("mtdread: /dev/mtd0 open failed\n");
		return 1;
	}
	out = sys6(SYS_open, (long)argv[3], O_WRONLY | O_CREAT | O_TRUNC, 0644, 0, 0, 0);
	if (out < 0) {
		ers("mtdread: outfile create failed\n");
		sys6(SYS_close, fd, 0, 0, 0, 0, 0);
		return 1;
	}
	while (done < len) {
		long want = (long)sizeof(iobuf);
		long r;

		if (len - done < (unsigned long)want)
			want = (long)(len - done);
		r = xpread64(fd, iobuf, want, (unsigned long long)off + done);
		if (r <= 0) {
			ers("mtdread: read failed\n");
			sys6(SYS_close, fd, 0, 0, 0, 0, 0);
			sys6(SYS_close, out, 0, 0, 0, 0, 0);
			return 1;
		}
		if (write_all((int)out, iobuf, r) < 0) {
			ers("mtdread: write failed\n");
			sys6(SYS_close, fd, 0, 0, 0, 0, 0);
			sys6(SYS_close, out, 0, 0, 0, 0, 0);
			return 1;
		}
		done += (unsigned long long)r;
	}
	sys6(SYS_close, fd, 0, 0, 0, 0, 0);
	sys6(SYS_close, out, 0, 0, 0, 0, 0);
	outf(1, "mtdread: %llu bytes from 0x%lx\n", done, off);
	return 0;
}

static int check_knl_range(unsigned long off, unsigned long len)
{
	if (off < KNL_A_START || off + len > KNL_A_END || len == 0) {
		outf(2, "refused: range 0x%lx..0x%lx is outside KNL slot A (0x%lx..0x%lx)\n",
		     off, off + len, KNL_A_START, KNL_A_END);
		return -1;
	}
	return 0;
}

static int mtd_erase_range(long fd, struct mtd_info_user *info, unsigned long off, unsigned long len)
{
	unsigned long cur = off, end = off + len;

	while (cur < end) {
		struct { unsigned int start, length; } er;

		er.start = cur;
		er.length = info->erasesize;
		if (sys6(SYS_ioctl, fd, MEMERASE, (long)&er, 0, 0, 0) < 0) {
			ers("mtderase: erase failed\n");
			return -1;
		}
		cur += info->erasesize;
	}
	return 0;
}

static int bi_mtderase(int argc, char **argv)
{
	unsigned long off, len;
	struct mtd_info_user info;
	long fd;
	int rc;

	if (argc < 3 || parse_off(argv[1], &off) < 0 || parse_off(argv[2], &len) < 0) {
		ers("usage: mtderase <spi-offset> <length>  (KNL slot A only)\n");
		return 1;
	}
	if (check_knl_range(off, len) < 0)
		return 1;
	if (mtd_get_info("/dev/mtd0", &info) < 0) {
		ers("mtderase: mtd info failed\n");
		return 1;
	}
	if (off % info.erasesize || len % info.erasesize) {
		ers("mtderase: offset/length must be erase-block aligned\n");
		return 1;
	}
	fd = sys6(SYS_open, (long)"/dev/mtd0", O_RDWR, 0, 0, 0, 0);
	if (fd < 0) {
		ers("mtderase: open failed\n");
		return 1;
	}
	outf(1, "erasing 0x%lx..0x%lx on /dev/mtd0 ...\n", off, off + len);
	rc = mtd_erase_range(fd, &info, off, len);
	sys6(SYS_close, fd, 0, 0, 0, 0, 0);
	if (rc == 0)
		wrs("done\n");
	return rc ? 1 : 0;
}

static int bi_mtdwrite(int argc, char **argv)
{
	unsigned long off;
	struct mtd_info_user info;
	struct xstat st;
	long fd, in;
	unsigned char *data, *back;
	unsigned long long fsize, done = 0;
	unsigned char d1[32], d2[32];
	struct sha256ctx sc;

	if (argc < 3 || parse_off(argv[2], &off) < 0) {
		ers("usage: mtdwrite <file> <spi-offset>  (KNL slot A only)\n");
		return 1;
	}
	if (xstat(argv[1], &st, 1) < 0 || (st.mode & X_IFMT) != X_IFREG) {
		ers("mtdwrite: not a regular file\n");
		return 1;
	}
	fsize = st.size;
	if (check_knl_range(off, (unsigned long)fsize) < 0)
		return 1;
	if (mtd_get_info("/dev/mtd0", &info) < 0) {
		ers("mtdwrite: mtd info failed\n");
		return 1;
	}
	if (off % info.erasesize) {
		ers("mtdwrite: offset must be erase-block aligned\n");
		return 1;
	}
	data = xmalloc_z(fsize);
	back = xmalloc_z(fsize);
	in = sys6(SYS_open, (long)argv[1], O_RDONLY, 0, 0, 0, 0);
	if (in < 0) {
		ers("mtdwrite: file open failed\n");
		return 1;
	}
	while (done < fsize) {
		long r = sys6(SYS_read, in, (long)(data + done), fsize - done, 0, 0, 0);

		if (r <= 0) {
			ers("mtdwrite: file read failed\n");
			sys6(SYS_close, in, 0, 0, 0, 0, 0);
			return 1;
		}
		done += (unsigned long long)r;
	}
	sys6(SYS_close, in, 0, 0, 0, 0, 0);
	sha256_init(&sc);
	sha256_update(&sc, data, (unsigned long)fsize);
	sha256_final(&sc, d1);
	outf(1, "writing %llu bytes to 0x%lx (KNL slot A), sha256=", fsize, off);
	print_hex(d1, 32);
	wrs("\n");
	fd = sys6(SYS_open, (long)"/dev/mtd0", O_RDWR, 0, 0, 0, 0);
	if (fd < 0) {
		ers("mtdwrite: /dev/mtd0 open failed\n");
		return 1;
	}
	{
		unsigned long erase_len =
			(unsigned long)((fsize + info.erasesize - 1) & ~((unsigned long)info.erasesize - 1));

		if (mtd_erase_range(fd, &info, off, erase_len) < 0) {
			sys6(SYS_close, fd, 0, 0, 0, 0, 0);
			return 1;
		}
	}
	done = 0;
	while (done < fsize) {
		long want = (long)sizeof(iobuf);
		long w;

		if (fsize - done < (unsigned long long)want)
			want = (long)(fsize - done);
		memcpy(iobuf, data + done, want);
		w = xpwrite64(fd, iobuf, want, (unsigned long long)off + done);
		if (w <= 0) {
			ers("mtdwrite: write failed\n");
			sys6(SYS_close, fd, 0, 0, 0, 0, 0);
			return 1;
		}
		done += (unsigned long long)w;
	}
	/* 読み戻して照合 */
	done = 0;
	while (done < fsize) {
		long want = (long)sizeof(iobuf);
		long r;

		if (fsize - done < (unsigned long long)want)
			want = (long)(fsize - done);
		r = xpread64(fd, back + done, want, (unsigned long long)off + done);
		if (r <= 0) {
			ers("mtdwrite: readback failed\n");
			sys6(SYS_close, fd, 0, 0, 0, 0, 0);
			return 1;
		}
		done += (unsigned long long)r;
	}
	sys6(SYS_close, fd, 0, 0, 0, 0, 0);
	sha256_init(&sc);
	sha256_update(&sc, back, (unsigned long)fsize);
	sha256_final(&sc, d2);
	xfree(data);
	xfree(back);
	if (memcmp(d1, d2, 32) != 0) {
		ers("mtdwrite: VERIFY FAILED (readback sha256 mismatch)\n");
		return 1;
	}
	wrs("mtdwrite: verify OK\n");
	return 0;
}

/* ---- dmesg / ps / df / free / netinfo ---- */
static int bi_dmesg(int argc, char **argv)
{
	long size;
	char *buf;

	(void)argc;
	(void)argv;
	size = sys6(SYS_syslog, 10, 0, 0, 0, 0, 0);	/* SIZE_BUFFER */
	if (size <= 0 || size > 4 * 1024 * 1024)
		size = 256 * 1024;
	buf = xmalloc_z(size + 16);
	size = sys6(SYS_syslog, 3, (long)buf, size, 0, 0, 0);	/* READ_ALL */
	if (size > 0)
		wfd(1, buf, (int)size);
	xfree(buf);
	return size > 0 ? 0 : 1;
}

static int bi_ps(int argc, char **argv)
{
	int n = 0, k, count = 0;
	char **names;
	long *pids;

	(void)argc;
	(void)argv;
	names = list_dir("/proc", &n);
	if (!names)
		return 1;
	pids = xmalloc_z(sizeof(long) * (n + 1));
	for (k = 0; k < n; k++) {
		long v;

		if (satol(names[k], &v) == 0 && v > 0)
			pids[count++] = v;
	}
	/* 単純ソート */
	{
		int i, j;

		for (i = 1; i < count; i++) {
			long key = pids[i];

			for (j = i - 1; j >= 0 && pids[j] > key; j--)
				pids[j + 1] = pids[j];
			pids[j + 1] = key;
		}
	}
	wrs("  PID STATE COMMAND\n");
	for (k = 0; k < count; k++) {
		char path[64], *stat, *cmd;
		char state = '?';
		const char *comm = "?";
		char commbuf[256];
		int ci = 0;

		scpy(path, "/proc/");
		u64str(path + slen(path), (unsigned long long)pids[k], 10, 0);
		scpy(path + slen(path), "/stat");
		stat = read_all(path, 0);
		if (stat) {
			/* "pid (comm) state ..." — comm 内の括弧に注意して最後の ')' を探す */
			const char *lp = schr(stat, '(');
			const char *rp = 0, *q;

			for (q = stat; *q; q++)
				if (*q == ')')
					rp = q;
			if (lp && rp && rp > lp) {
				int cl = (int)(rp - lp - 1);

				if (cl > 250)
					cl = 250;
				memcpy(commbuf, lp + 1, cl);
				commbuf[cl] = 0;
				comm = commbuf;
				if (rp[1] == ' ' && rp[2])
					state = rp[2];
			}
			xfree(stat);
		}
		scpy(path, "/proc/");
		u64str(path + slen(path), (unsigned long long)pids[k], 10, 0);
		scpy(path + slen(path), "/cmdline");
		cmd = read_all(path, 0);
		outf(1, "%5ld %c     ", pids[k], state);
		if (cmd && cmd[0]) {
			long cl2 = 0, j2;

			while (cmd[cl2])
				cl2++;
			/* read_all は長さを返さないので /proc の cmdline は stat の size 的に読めない。
			 * ここでは NUL 区切りを空白に変えながら先頭の塊だけ使う */
			for (j2 = 0; cmd[j2] && j2 < 200; j2++)
				;
			/* cmdline は NUL 区切り: 全体を走査して区切りを空白化する */
			{
				long total = 0;
				char *raw = read_all(path, &total);
				long j3;

				if (raw) {
					for (j3 = 0; j3 < total; j3++)
						if (raw[j3] == 0)
							raw[j3] = ' ';
					wrs(raw);
					xfree(raw);
				}
			}
			(void)ci;
		} else {
			wrs("[");
			wrs(comm);
			wrs("]");
		}
		xfree(cmd);
		wrs("\n");
	}
	xfree(pids);
	free_names(names, n);
	return 0;
}

struct statfs_min {
	long f_type, f_bsize, f_blocks, f_bfree, f_bavail, f_files, f_ffree;
	int f_fsid[2];
	long f_namelen, f_frsize, f_flags;
	long f_spare[4];
};

static void human(unsigned long long v, char *out)
{
	static const char *units = "KMGT";
	unsigned long long div = 1;
	int u = -1;
	unsigned long long whole, frac;

	while (v >= div * 1024 && u < 3) {
		div *= 1024;
		u++;
	}
	if (u < 0) {
		u64str(out, v, 10, 0);
		scpy(out + slen(out), "B");
		return;
	}
	whole = v / div;
	frac = (v % div) * 10 / div;
	u64str(out, whole, 10, 0);
	{
		int l = slen(out);

		out[l] = '.';
		out[l + 1] = '0' + (char)frac;
		out[l + 2] = units[u];
		out[l + 3] = 0;
	}
}

static int bi_df(int argc, char **argv)
{
	char *mounts, *p;

	(void)argc;
	(void)argv;
	mounts = read_all("/proc/mounts", 0);
	if (!mounts)
		return 1;
	wrs("Filesystem        Size      Used     Avail Use% Mounted on\n");
	p = mounts;
	while (*p) {
		char src[256], dst[256], type[64];
		int fi = 0, pos = 0;
		struct statfs_min sf;

		/* src dst type opts ... の先頭 3 フィールドだけ取る */
		src[0] = dst[0] = type[0] = 0;
		while (*p && *p != '\n') {
			char field[256];
			int fl = 0;

			while (*p == ' ')
				p++;
			while (*p && *p != ' ' && *p != '\n' && fl < 250)
				field[fl++] = *p++;
			field[fl] = 0;
			if (fi == 0)
				memcpy(src, field, fl + 1);
			else if (fi == 1)
				memcpy(dst, field, fl + 1);
			else if (fi == 2)
				memcpy(type, field, fl + 1);
			fi++;
		}
		if (*p == '\n')
			p++;
		if (!dst[0])
			continue;
		memset(&sf, 0, sizeof(sf));
		if (sys6(SYS_statfs, (long)dst, (long)&sf, 0, 0, 0, 0) < 0)
			continue;
		if (sf.f_blocks == 0)
			continue;
		{
			unsigned long long bs = (unsigned long long)(sf.f_frsize ? sf.f_frsize : sf.f_bsize);
			unsigned long long total = (unsigned long long)sf.f_blocks * bs;
			unsigned long long freeb = (unsigned long long)sf.f_bfree * bs;
			unsigned long long avail = (unsigned long long)sf.f_bavail * bs;
			unsigned long long used = total - freeb;
			char s1[24], s2[24], s3[24];
			int pct = total ? (int)(used * 100 / total) : 0;

			human(total, s1);
			human(used, s2);
			human(avail, s3);
			outf(1, "%-16s %8s %9s %9s %3d%% %s\n", src, s1, s2, s3, pct, dst);
		}
		(void)pos;
	}
	xfree(mounts);
	return 0;
}

static int bi_free(int argc, char **argv)
{
	char *m;

	(void)argc;
	(void)argv;
	m = read_all("/proc/meminfo", 0);
	if (!m)
		return 1;
	{
		/* 先頭 12 行だけ出す */
		int lines = 0;
		char *p = m;

		while (*p && lines < 12) {
			char *nl = (char *)schr(p, '\n');

			if (!nl)
				break;
			wfd(1, p, (int)(nl - p) + 1);
			p = nl + 1;
			lines++;
		}
	}
	xfree(m);
	return 0;
}

struct ifreq_min2 {
	char name[16];
	union {
		struct { unsigned short family; char data[14]; } addr;
		short flags;
		char pad[24];
	} u;
};

static void fmt_ip4(const unsigned char *d, char *out)
{
	outf(0, "");	/* 未使用警告避けのダミーではない: 下で直接組む */
	{
		int n = 0, i;
		char nb[8];

		for (i = 0; i < 4; i++) {
			u64str(nb, d[i], 10, 0);
			scpy(out + n, nb);
			n += slen(nb);
			if (i < 3)
				out[n++] = '.';
		}
		out[n] = 0;
	}
}

static int bi_netinfo(int argc, char **argv)
{
	int n = 0, k;
	char **names;
	long ctl;

	(void)argc;
	(void)argv;
	names = list_dir("/sys/class/net", &n);
	ctl = sys6(SYS_socket, 2 /*AF_INET*/, 2 /*SOCK_DGRAM*/, 0, 0, 0, 0);
	if (names) {
		for (k = 0; k < n; k++) {
			char p[300], *mac, ipbuf[24];
			struct ifreq_min2 rq;

			outf(1, "%s: ", names[k]);
			scpy(p, "/sys/class/net/");
			scpy(p + slen(p), names[k]);
			scpy(p + slen(p), "/address");
			mac = read_all(p, 0);
			if (mac) {
				/* 末尾の改行を落とす */
				int l = slen(mac);

				while (l > 0 && (mac[l - 1] == '\n' || mac[l - 1] == '\r'))
					mac[--l] = 0;
				outf(1, "hwaddr %s  ", mac);
				xfree(mac);
			}
			if (ctl >= 0) {
				memset(&rq, 0, sizeof(rq));
				scpy(rq.name, names[k]);
				if (sys6(SYS_ioctl, ctl, 0x8913 /*SIOCGIFFLAGS*/, (long)&rq, 0, 0, 0) == 0)
					outf(1, "%s  ", (rq.u.flags & 1) ? "UP" : "DOWN");
				memset(&rq, 0, sizeof(rq));
				scpy(rq.name, names[k]);
				if (sys6(SYS_ioctl, ctl, 0x8916 /*SIOCGIFADDR*/, (long)&rq, 0, 0, 0) == 0) {
					fmt_ip4((const unsigned char *)rq.u.addr.data + 2, ipbuf);
					outf(1, "inet %s  ", ipbuf);
				}
				memset(&rq, 0, sizeof(rq));
				scpy(rq.name, names[k]);
				if (sys6(SYS_ioctl, ctl, 0x891c /*SIOCGIFNETMASK*/, (long)&rq, 0, 0, 0) == 0) {
					fmt_ip4((const unsigned char *)rq.u.addr.data + 2, ipbuf);
					outf(1, "mask %s", ipbuf);
				}
			}
			wrs("\n");
		}
		free_names(names, n);
	}
	if (ctl >= 0)
		sys6(SYS_close, ctl, 0, 0, 0, 0, 0);
	/* デフォルト経路 */
	{
		char *route = read_all("/proc/net/route", 0);

		if (route) {
			char *p = route;

			while (*p) {
				char *nl = (char *)schr(p, '\n');
				int linelen = nl ? (int)(nl - p) : slen(p);
				char line[512], iface[32];
				unsigned long dest = 1, gw = 0, mask = 1;
				long v;

				if (linelen > 500)
					linelen = 500;
				memcpy(line, p, linelen);
				line[linelen] = 0;
				/* Iface Destination Gateway Flags RefCnt Use Metric Mask ... */
				{
					char *fields[11];
					int nf = 0;
					char *q = line;

					while (*q && nf < 11) {
						while (*q == ' ' || *q == '\t')
							q++;
						if (!*q)
							break;
						fields[nf++] = q;
						while (*q && *q != ' ' && *q != '\t')
							q++;
						if (*q)
							*q++ = 0;
					}
					if (nf >= 8) {
						char hb[16];

						scpy(iface, fields[0]);
						/* 16 進 (リトルエンディアン) を数値へ */
						{
							const char *h = fields[1];
							unsigned long val = 0;

							while (*h) {
								int dgt;

								if (*h >= '0' && *h <= '9')
									dgt = *h - '0';
								else if (*h >= 'A' && *h <= 'F')
									dgt = *h - 'A' + 10;
								else if (*h >= 'a' && *h <= 'f')
									dgt = *h - 'a' + 10;
								else
									break;
								val = val * 16 + (unsigned long)dgt;
								h++;
							}
							dest = val;
						}
						{
							const char *h = fields[2];
							unsigned long val = 0;

							while (*h) {
								int dgt;

								if (*h >= '0' && *h <= '9')
									dgt = *h - '0';
								else if (*h >= 'A' && *h <= 'F')
									dgt = *h - 'A' + 10;
								else if (*h >= 'a' && *h <= 'f')
									dgt = *h - 'a' + 10;
								else
									break;
								val = val * 16 + (unsigned long)dgt;
								h++;
							}
							gw = val;
						}
						(void)v;
						(void)hb;
						if (dest == 0) {
							unsigned char b[4];

							b[0] = (unsigned char)gw;
							b[1] = (unsigned char)(gw >> 8);
							b[2] = (unsigned char)(gw >> 16);
							b[3] = (unsigned char)(gw >> 24);
							fmt_ip4(b, hb);
							outf(1, "default via %s dev %s\n", hb, iface);
						}
						(void)mask;
					}
				}
				if (!nl)
					break;
				p = nl + 1;
			}
			xfree(route);
		}
	}
	return 0;
}

/* ---- LED / 再起動 ---- */
static volatile unsigned long *led_map(void)
{
	long fd = sys6(SYS_open, (long)"/dev/mem", O_RDWR | 04010000, 0, 0, 0, 0);
	long m;

	if (fd < 0)
		return 0;
	m = sys6(SYS_mmap2, 0, 0x1000, 3, 1, fd, 0x1ffff);
	sys6(SYS_close, fd, 0, 0, 0, 0, 0);
	if (m < 0 && m > -4096)
		return 0;
	return (volatile unsigned long *)m;
}

static int bi_led(int argc, char **argv)
{
	volatile unsigned long *g = led_map();
	unsigned long out, en;
	int which = 0;	/* 1=REC, 2=LAN, 3=both */
	int on = -1;

	if (!g) {
		ers("led: /dev/mem open failed\n");
		return 1;
	}
	out = g[0xc64 / 4];
	en = g[0xc68 / 4];
	if (argc < 2 || scmp(argv[1], "status") == 0) {
		outf(1, "REC(L): %s  LAN: %s  (EN=0x%lx OUT=0x%lx)\n",
		     (out & 0x100) ? "on" : "off", (out & 0x200) ? "on" : "off", en, out);
		return 0;
	}
	if (scmp(argv[1], "rec") == 0)
		which = 1;
	else if (scmp(argv[1], "lan") == 0)
		which = 2;
	else if (scmp(argv[1], "both") == 0)
		which = 3;
	else {
		ers("usage: led [status|rec|lan|both] [on|off]\n");
		return 1;
	}
	if (argc >= 3) {
		if (scmp(argv[2], "on") == 0)
			on = 1;
		else if (scmp(argv[2], "off") == 0)
			on = 0;
	}
	if (on < 0) {
		ers("usage: led [rec|lan|both] [on|off]\n");
		return 1;
	}
	if ((en & 0x300) != 0x300)
		g[0xc68 / 4] = en | 0x300;
	if (which & 1)
		out = on ? (out | 0x100) : (out & ~0x100UL);
	if (which & 2)
		out = on ? (out | 0x200) : (out & ~0x200UL);
	g[0xc64 / 4] = out;
	return 0;
}

static int do_reboot(int cmd)
{
	sys6(SYS_sync, 0, 0, 0, 0, 0, 0);
	sys6(SYS_reboot, 0xfee1dead, 672274793, cmd, 0, 0, 0);
	ers("reboot: syscall failed\n");
	return 1;
}

static int bi_reboot(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	return do_reboot(0x01234567);
}

static int bi_poweroff(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	return do_reboot(0x4321fedc);
}

/* ---- main ---- */
static void print_prompt(void)
{
	char buf[1024];

	if (sys6(SYS_getcwd, (long)buf, sizeof(buf), 0, 0, 0, 0) < 0)
		scpy(buf, "?");
	outf(2, "rescue:%s# ", buf);
}

int __start_c(long *sp)
{
	long argc = sp[0];
	char **argv = (char **)(sp + 1);
	char **envp = argv + argc + 1;
	int i;

	g_argv0 = argc > 0 ? argv[0] : "sh";
	env_init(envp);
	env_set("SHELL", "/bin/sh");
	{
		char buf[1024];

		if (sys6(SYS_getcwd, (long)buf, sizeof(buf), 0, 0, 0, 0) >= 0)
			env_set("PWD", buf);
	}
	/* -c モード */
	for (i = 1; i < argc; i++) {
		if (scmp(argv[i], "-c") == 0 && i + 1 < argc) {
			int rc = run_string(argv[i + 1]);

			sys6(SYS_exit_group, rc, 0, 0, 0, 0, 0);
		}
		if (argv[i][0] != '-')
			break;
	}
	/* スクリプトファイル */
	if (i < argc) {
		long fd = sys6(SYS_open, (long)argv[i], O_RDONLY, 0, 0, 0, 0);

		if (fd >= 0) {
			xdup2((int)fd, 0);
			sys6(SYS_close, fd, 0, 0, 0, 0, 0);
		}
	}
	if (is_tty(0)) {
		g_interactive = 1;
		if (sys6(SYS_ioctl, 0, K_TCGETS, (long)&g_tio_saved, 0, 0, 0) == 0)
			g_tio_have = 1;
		tio_raw();
		ers("nasne rescue shell (S1). Type 'help'.\n");
	}
	for (;;) {
		int eof = 0;
		char *line;

		if (g_interactive)
			print_prompt();
		line = read_line(&eof);
		if (eof) {
			if (g_interactive)
				ers("\n");
			break;
		}
		if (line) {
			run_string(line);
			xfree(line);
		}
	}
	tio_restore();
	return g_status;
}

__asm__(".globl __start\n__start:\n\tmove $4, $29\n\tli $2, -16\n\tand $29, $29, $2\n\tsubu $29, $29, 32\n\tjal __start_c\n\tnop\n\tmove $4, $2\n\tli $2, 4246\n\tsyscall\n");
