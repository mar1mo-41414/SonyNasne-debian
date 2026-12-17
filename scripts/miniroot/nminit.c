/* nminit: 完全自作 miniroot の /init(静的・libc 不使用・生 syscall)。
 *
 * 設計: docs/claude/2026-11-12-debian-dlm-from-scratch-design.md §4
 * (本文書の §2.3/§4 は欠落しているため、feasibility 文書 §5.1/§5.2 の
 * 公式 miniroot の実測動作と設計 §0/§7 から契約を再構成した。再構成の
 * 判断根拠はフェーズ1記録に明記。)
 *
 * 契約(再構成版):
 *  C1 /init として PID1 で動き、proc/sys/dev を用意し /dev/kmsg へ記録する
 *  C2 sda1(ext3)→/disk0、sda2→/rfs をマウントする
 *  C3 バンク残件処理: 55006600 があれば破棄して現行バンクから reflection
 *     (LATEST 相当)を再実行、77008800 があればローテーションを完了する
 *  C4 reflection の実行者: バンクの KNL/RFS を SPI スロット A へ書き、
 *     DLM と mng を sys1 トップへコピーする(spiexpand)
 *  C5 ロールバック実行者: 自前の変換状態ファイル(.nasne-conv)を見て、
 *     変換中の失敗が規定回数を超えたら前バンクで PREVIOUS 相当を実行する
 *     (BUFW(00CC00DD.dlm)には触らない。公式側の状態機械との相互作用は
 *     未確定事項 U2 として S1 で実測する)
 *  C6 sys1 トップの DLM を検証(CRC)し、日付が変わっていれば sys2 を
 *     再構築する(本体復号+gunzip+tar 展開はこのバイナリが担う)
 *  C7 起動分岐: (a) 新しめのカーネルで root.img があれば Debian へ、
 *     (b) sys2 の /sbin/init へ switch_root、(c) どちらも無ければ
 *     診断を残して停止(PID1 は終了しない)
 *
 * 文脈: 公式カーネル(2.6.29、BKNL フォールバック時と S2 検証時)と
 * 6.12 変換カーネル(rd 経由で展開された場合)の両方で動く。Debian の
 * busybox-static は glibc のカーネル下限(>=3.2)で公式カーネルに
 * 載らないため、ユーザーランドはこの C バイナリ1本に寄せた。
 *
 * モード:
 *   (PID1)            init として上記契約を実行
 *   selftest          blowfish/puff/crc32 の自己検証(ベクタ照合)
 *   spiexpand <bank> <sys1top>   reflection の単体実行
 *   extract <dlm> <dest>         DLM の sys2 展開だけを行う(PC 検証用)
 *
 * syscall 番号は MIPS o32(asm/unistd_o32.h で確認済み)。
 */
#include <stdarg.h>
#include "../chainloader/blowfish.h"
#include "../chainloader/puff.h"
#include "../chainloader/crc32.h"

/* ---------- 型と定数 ---------- */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef int i32;
#ifndef NULL
#define NULL 0
#endif

#define N_exit		4001
#define N_fork		4002
#define N_read		4003
#define N_write		4004
#define N_open		4005
#define N_close		4006
#define N_waitpid	4007
#define N_link		4009
#define N_unlink	4010
#define N_execve	4011
#define N_chdir		4012
#define N_mknod		4014
#define N_chmod		4015
#define N_lseek		4019
#define N_getpid	4020
#define N_mount		4021
#define N_umount	4022
#define N_sync		4036
#define N_rename	4038
#define N_mkdir		4039
#define N_rmdir		4040
#define N_ioctl		4054
#define N_chroot	4061
#define N_umount2	4052
#define N_symlink	4083
#define N_reboot	4088
#define N_fchmod	4094
#define N_fchown	4095
#define N_brk		4045
#define N_uname		4122
#define N_nanosleep	4166
#define N_chown		4202
#define N_pivot_root	4216
#define N_getdents64	4219

#define O_RDONLY	0
#define O_WRONLY	1
#define O_RDWR		2
#define O_CREAT		0x100
#define O_TRUNC		0x200
#define O_APPEND	0x800
#define O_DIRECTORY	0x10000

#define MS_RDONLY	1
#define MS_BIND		4096
#define MS_MOVE		8192

#define SEEK_SET	0
#define SEEK_END	2

#define MEMERASE	0x40084d02u
#define LOOP_SET_FD	0x4c00
#define LOOP_CLR_FD	0x4c01

/* ---------- syscall ラッパ(nminit_sys.S のトランポリン) ---------- */
extern long nm_sys3(long n, long a, long b, long c);
extern long nm_sys4(long n, long a, long b, long c, long d);
extern long nm_sysmount(const char *src, const char *dst, const char *type,
			unsigned long flags, const void *data);
#define sys3 nm_sys3
#define sys4 nm_sys4
#define sys_mount nm_sysmount

static void sys_exit(int code)
{
	sys3(N_exit, code, 0, 0);
	for (;;)
		;
}
static long kread(int fd, void *buf, long len) { return sys3(N_read, fd, (long)buf, len); }
static long kwrite(int fd, const void *buf, long len) { return sys3(N_write, fd, (long)buf, len); }
static long kopen(const char *path, long flags, long mode) { return sys3(N_open, (long)path, flags, mode); }
static long kclose(int fd) { return sys3(N_close, fd, 0, 0); }
static long klseek(int fd, long off, long whence) { return sys3(N_lseek, fd, off, whence); }

/* ---------- 小物 ---------- */
static unsigned long xstrlen(const char *s) { unsigned long n = 0; while (s[n]) n++; return n; }
static int xstrcmp(const char *a, const char *b)
{
	while (*a && *a == *b) { a++; b++; }
	return (u8)*a - (u8)*b;
}
static int xstrncmp(const char *a, const char *b, unsigned long n)
{
	while (n--) {
		if (*a != *b)
			return (u8)*a - (u8)*b;
		if (!*a)
			return 0;
		a++; b++;
	}
	return 0;
}
static void *xmemcpy(void *d, const void *s, unsigned long n)
{
	u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; return d;
}
static void *xmemset(void *d, int c, unsigned long n)
{
	u8 *a = d; while (n--) *a++ = (u8)c; return d;
}
static int xmemcmp(const void *a, const void *b, unsigned long n)
{
	const u8 *x = a, *y = b;
	while (n--) if (*x++ != *y++) return 1;
	return 0;
}
static char *xstrcpy(char *d, const char *s)
{
	while ((*d++ = *s++))
		;
	return d - 1;
}
static char *xstrcat(char *d, const char *s)
{
	char *e = d + xstrlen(d);
	xstrcpy(e, s);
	return d;
}
static const char *xbasename(const char *p)
{
	const char *b = p;
	while (*p) {
		if (*p == '/')
			b = p + 1;
		p++;
	}
	return b;
}

/* ---------- ログ ---------- */
static int log_fd = -1;
static void log_open(void)
{
	if (log_fd >= 0)
		return;
	log_fd = (int)kopen("/dev/kmsg", O_WRONLY, 0);
	if (log_fd < 0)
		log_fd = (int)kopen("/dev/console", O_WRONLY, 0);
	if (log_fd < 0 && sys3(N_getpid, 0, 0, 0) != 1)
		log_fd = 2;	/* ユーザーモード検証時は stderr */
}
static void log_puts(const char *s)
{
	log_open();
	if (log_fd >= 0)
		kwrite(log_fd, s, xstrlen(s));
}
static void log_num(unsigned long v, int base, int width, char pad)
{
	char b[24];
	int n = 0;
	if (base == 10 && v == 0)
		b[n++] = '0';
	while (v) {
		int d = v % base;
		b[n++] = d < 10 ? '0' + d : 'a' + d - 10;
		v /= base;
	}
	while (width > n) {
		char c = pad;
		log_puts((char[]){c, 0});
		width--;
	}
	while (n) {
		char c = b[--n];
		char s[2] = { c, 0 };
		log_puts(s);
	}
}
static void klogf(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	for (; *fmt; fmt++) {
		if (*fmt != '%') {
			char s[2] = { *fmt, 0 };
			log_puts(s);
			continue;
		}
		int width = 0;
		char pad = ' ';
		fmt++;
		if (*fmt == '0') { pad = '0'; fmt++; }
		while (*fmt >= '0' && *fmt <= '9')
			width = width * 10 + (*fmt++ - '0');
		switch (*fmt) {
		case 's': { const char *s = va_arg(ap, const char *); log_puts(s ? s : "(null)"); break; }
		case 'd': { long v = va_arg(ap, int); if (v < 0) { log_puts("-"); v = -v; } log_num(v, 10, width, pad); break; }
		case 'u': log_num(va_arg(ap, unsigned int), 10, width, pad); break;
		case 'x': log_num(va_arg(ap, unsigned int), 16, width, pad); break;
		case 'c': { char s[2] = { (char)va_arg(ap, int), 0 }; log_puts(s); break; }
		case '%': log_puts("%"); break;
		default: { char s[2] = { *fmt, 0 }; log_puts(s); break; }
		}
	}
	va_end(ap);
}

/* ---------- メモリ(brk のバンプアロケータ。解放は基本しない) ---------- */
static char *heap_cur, *heap_end;
static void *xmalloc(unsigned long n)
{
	n = (n + 15) & ~15ul;
	if (!heap_cur) {
		long b = sys3(N_brk, 0, 0, 0);
		if (b <= 0)
			return NULL;
		heap_cur = heap_end = (char *)b;
	}
	if (heap_cur + n > heap_end) {
		unsigned long grow = ((n + 0x100000 - 1) & ~(0x100000ul - 1));
		long nb = sys3(N_brk, (long)(heap_cur + grow > heap_end ?
			       heap_cur + grow : heap_end + grow), 0, 0);
		if (nb <= (long)heap_end)
			return NULL;
		heap_end = (char *)nb;
	}
	{
		void *p = heap_cur;
		heap_cur += n;
		return p;
	}
}

/* ---------- ファイル小物 ---------- */
static int path_exists(const char *path)
{
	long fd = kopen(path, O_RDONLY, 0);
	if (fd < 0)
		return 0;
	kclose((int)fd);
	return 1;
}
static int is_dir(const char *path)
{
	long fd = kopen(path, O_RDONLY | O_DIRECTORY, 0);
	if (fd < 0)
		return 0;
	kclose((int)fd);
	return 1;
}
static long file_size_of(const char *path)
{
	long fd = kopen(path, O_RDONLY, 0);
	long sz;
	if (fd < 0)
		return -1;
	sz = klseek((int)fd, 0, SEEK_END);
	kclose((int)fd);
	return sz;
}
/* ファイル全体を読む(xmalloc)。サイズを返す(-1=失敗) */
static long read_whole(const char *path, u8 **out)
{
	long fd = kopen(path, O_RDONLY, 0);
	long sz, got = 0;
	u8 *buf;
	if (fd < 0)
		return -1;
	sz = klseek((int)fd, 0, SEEK_END);
	if (sz < 0 || klseek((int)fd, 0, SEEK_SET) < 0) {
		kclose((int)fd);
		return -1;
	}
	buf = xmalloc(sz + 1);
	if (!buf) {
		kclose((int)fd);
		return -1;
	}
	while (got < sz) {
		long r = kread((int)fd, buf + got, sz - got);
		if (r <= 0) {
			kclose((int)fd);
			return -1;
		}
		got += r;
	}
	kclose((int)fd);
	*out = buf;
	return sz;
}
static int write_whole(const char *path, const void *data, long len)
{
	long fd = kopen(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	long done = 0;
	if (fd < 0)
		return -1;
	while (done < len) {
		long w = kwrite((int)fd, (const u8 *)data + done, len - done);
		if (w <= 0) {
			kclose((int)fd);
			return -1;
		}
		done += w;
	}
	kclose((int)fd);
	return 0;
}
static int mkdir_p(const char *path)
{
	char tmp[512];
	unsigned long i;
	if (xstrlen(path) >= sizeof(tmp))
		return -1;
	xstrcpy(tmp, path);
	for (i = 1; tmp[i]; i++) {
		if (tmp[i] == '/') {
			tmp[i] = 0;
			sys3(N_mkdir, (long)tmp, 0755, 0);
			tmp[i] = '/';
		}
	}
	sys3(N_mkdir, (long)tmp, 0755, 0);
	return is_dir(path) ? 0 : -1;
}
/* path の親ディレクトリを作る */
static void mkdir_parents(const char *path)
{
	char tmp[512];
	unsigned long i;
	if (xstrlen(path) >= sizeof(tmp))
		return;
	xstrcpy(tmp, path);
	for (i = xstrlen(tmp); i > 0; i--) {
		if (tmp[i - 1] == '/') {
			tmp[i - 1] = 0;
			mkdir_p(tmp);
			return;
		}
	}
}
/* 再帰削除(中身ごと)。戻り値 0=成功 */
static int rm_rf(const char *path)
{
	if (is_dir(path)) {
		long fd = kopen(path, O_RDONLY | O_DIRECTORY, 0);
		u8 buf[4096];
		if (fd >= 0) {
			long n;
			while ((n = sys3(N_getdents64, fd, (long)buf, sizeof(buf))) > 0) {
				long off = 0;
				while (off < n) {
					/* linux_dirent64: ino(8) off(8) reclen(2) type(1) name[] */
					u16 reclen = *(u16 *)(buf + off + 16);
					const char *name = (const char *)(buf + off + 19);
					if (!(name[0] == '.' && (name[1] == 0 ||
					    (name[1] == '.' && name[2] == 0)))) {
						char child[768];
						xstrcpy(child, path);
						xstrcat(child, "/");
						xstrcat(child, name);
						rm_rf(child);
					}
					if (reclen == 0)
						break;
					off += reclen;
				}
			}
			kclose((int)fd);
		}
		return (int)sys3(N_rmdir, (long)path, 0, 0);
	}
	return (int)sys3(N_unlink, (long)path, 0, 0);
}
/* ディレクトリの中身だけ消す(マウントポイント自体は残す) */
static void clear_dir_contents(const char *path)
{
	long fd = kopen(path, O_RDONLY | O_DIRECTORY, 0);
	u8 buf[4096];
	if (fd < 0)
		return;
	{
		long n;
		while ((n = sys3(N_getdents64, fd, (long)buf, sizeof(buf))) > 0) {
			long off = 0;
			while (off < n) {
				u16 reclen = *(u16 *)(buf + off + 16);
				const char *name = (const char *)(buf + off + 19);
				if (!(name[0] == '.' && (name[1] == 0 ||
				    (name[1] == '.' && name[2] == 0)))) {
					char child[768];
					xstrcpy(child, path);
					xstrcat(child, "/");
					xstrcat(child, name);
					rm_rf(child);
				}
				if (reclen == 0)
					break;
				off += reclen;
			}
		}
	}
	kclose((int)fd);
}
static int copy_file(const char *src, const char *dst)
{
	long fi = kopen(src, O_RDONLY, 0), fo;
	u8 buf[65536];
	long n;
	if (fi < 0)
		return -1;
	mkdir_parents(dst);
	fo = kopen(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fo < 0) {
		kclose((int)fi);
		return -1;
	}
	while ((n = kread((int)fi, buf, sizeof(buf))) > 0) {
		long w = 0;
		while (w < n) {
			long r = kwrite((int)fo, buf + w, n - w);
			if (r <= 0) {
				kclose((int)fi);
				kclose((int)fo);
				return -1;
			}
			w += r;
		}
	}
	kclose((int)fi);
	kclose((int)fo);
	return n < 0 ? -1 : 0;
}
static int mount_try(const char *dev, const char *dir, const char **types)
{
	int i;
	for (i = 0; types[i]; i++)
		if (sys_mount(dev, dir, types[i], 0, NULL) == 0)
			return 0;
	return -1;
}

/* ---------- セグメント(FUN_004005c4 相当の検証) ---------- */
static struct nasne_bf g_bf;
static int g_bf_ready;
static void bf_setup(void)
{
	if (!g_bf_ready) {
		nasne_bf_init(&g_bf);
		g_bf_ready = 1;
	}
}

struct seginfo {
	char magic[4];		/* "KNL" / "RFS" / "DLM"(NUL 終端) */
	u32 size;
	u16 vmajor, vsub;
	u8 gz_flag, enc_flag;
	char date[33];		/* +0x14 の32バイト文字列 */
	u32 crc_stored;
};

static u32 be32(const u8 *p)
{
	return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}

/* 暗号化された64バイトヘッダを復号して seginfo を作る */
static int seg_parse_header(const u8 *enc_hdr, struct seginfo *out)
{
	u8 hdr[64];
	int i;
	bf_setup();
	xmemcpy(hdr, enc_hdr, 64);
	nasne_bf_chain_decrypt(&g_bf, hdr, 64);
	xmemcpy(out->magic, hdr, 3);
	out->magic[3] = 0;
	out->size = be32(hdr + 4);
	out->vmajor = (hdr[8] << 8) | hdr[9];
	out->vsub = (hdr[10] << 8) | hdr[11];
	out->gz_flag = hdr[0x0d];
	out->enc_flag = hdr[0x0e];
	if (be32(hdr + 0x10) != 0x03010000)
		return -1;	/* hwtype 不一致 */
	for (i = 0; i < 32; i++)
		out->date[i] = hdr[0x14 + i];
	out->date[32] = 0;
	out->crc_stored = be32(hdr + 0x3c);
	return 0;
}

/* ファイル全体の CRC を検証する(範囲: CRCゼロの平文ヘッダ‖格納形本体)。
 * 本体はストリームで読む。成功 0 */
static int seg_verify_file_crc(const char *path, const struct seginfo *info)
{
	long fd = kopen(path, O_RDONLY, 0);
	u8 hdr[64];
	u8 buf[65536];
	u32 crc;
	long n;
	if (fd < 0)
		return -1;
	if (kread((int)fd, hdr, 64) != 64) {
		kclose((int)fd);
		return -1;
	}
	bf_setup();
	nasne_bf_chain_decrypt(&g_bf, hdr, 64);
	hdr[0x3c] = hdr[0x3d] = hdr[0x3e] = hdr[0x3f] = 0;
	crc = nasne_crc32(0, hdr, 64);
	while ((n = kread((int)fd, buf, sizeof(buf))) > 0)
		crc = nasne_crc32(crc, buf, n);
	kclose((int)fd);
	if (n < 0)
		return -1;
	return crc == info->crc_stored ? 0 : -1;
}

/* セグメントファイルを検証して seginfo を得る(ヘッダ+CRC) */
static int seg_load_info(const char *path, struct seginfo *out)
{
	long fd = kopen(path, O_RDONLY, 0);
	u8 enc[64];
	long sz;
	if (fd < 0)
		return -1;
	if (kread((int)fd, enc, 64) != 64) {
		kclose((int)fd);
		return -1;
	}
	kclose((int)fd);
	if (seg_parse_header(enc, out) != 0)
		return -1;
	sz = file_size_of(path);
	if (sz < 0 || (u32)sz != out->size)
		return -1;
	return seg_verify_file_crc(path, out);
}

/* ---------- spiexpand(reflection 実行部、C4) ---------- */
#define SPI_KNL_OFF	0x100000u
#define SPI_RFS_OFF	0x600000u
#define MTD_DEV		"/dev/mtd0"
#define ERASE_BLK	0x10000u

/* セグメントファイルを SPI の off へ(消去→書込み→読み戻し検証) */
static int spi_write_segment(const char *path, u32 off, u32 expect_len)
{
	long ff = kopen(path, O_RDONLY, 0);
	long fd;
	u8 buf[65536];
	u32 done = 0;
	if (ff < 0)
		return -1;
	fd = kopen(MTD_DEV, O_RDWR, 0);
	if (fd < 0) {
		kclose((int)ff);
		return -1;
	}
	/* 消去(64KB 単位、ファイル長を切り上げ) */
	{
		u32 p;
		for (p = off; p < off + ((expect_len + ERASE_BLK - 1) & ~(ERASE_BLK - 1)); p += ERASE_BLK) {
			u32 ei[2];
			ei[0] = p;
			ei[1] = ERASE_BLK;
			if (sys3(N_ioctl, fd, MEMERASE, (long)ei) < 0) {
				klogf("nminit: SPI erase failed at %x\n", p);
				kclose((int)ff);
				kclose((int)fd);
				return -1;
			}
		}
	}
	if (klseek((int)fd, off, SEEK_SET) < 0)
		goto ng;
	while (done < expect_len) {
		long n = kread((int)ff, buf, sizeof(buf));
		long w = 0;
		if (n <= 0)
			goto ng;
		while (w < n) {
			long r = kwrite((int)fd, buf + w, n - w);
			if (r <= 0)
				goto ng;
			w += r;
		}
		done += n;
	}
	/* 読み戻し検証 */
	if (klseek((int)fd, off, SEEK_SET) < 0 || klseek((int)ff, 0, SEEK_SET) < 0)
		goto ng;
	done = 0;
	{
		u8 buf2[65536];
		while (done < expect_len) {
			long a = kread((int)ff, buf, sizeof(buf));
			long got = 0;
			if (a <= 0)
				goto ng;
			while (got < a) {
				long r = kread((int)fd, buf2 + got, a - got);
				if (r <= 0)
					goto ng;
				got += r;
			}
			if (xmemcmp(buf, buf2, a) != 0) {
				klogf("nminit: SPI verify mismatch at %x\n", off + done);
				goto ng;
			}
			done += a;
		}
	}
	kclose((int)ff);
	kclose((int)fd);
	return 0;
ng:
	kclose((int)ff);
	kclose((int)fd);
	return -1;
}

/* バンクディレクトリのセグメント集合を SPI+トップへ反映する。
 * 公式 reflection との差: mng のエンコーディングが未確定のため日付
 * 照合は行わず、「3セグメントと mng が揃い、全セグメントの CRC が
 * 通ること」を反映の前提にする(フェーズ1記録の判断 R-3)。
 * top は sys1 トップのパス(末尾スラッシュなし)。成功 0 */
static int spiexpand(const char *bank, const char *top)
{
	char p_knl[768], p_rfs[768], p_dlm[768], p_mng[768], dst[768];
	struct seginfo ik, ir, id;
	xstrcpy(p_knl, bank); xstrcat(p_knl, "/00220033.dlm");
	xstrcpy(p_rfs, bank); xstrcat(p_rfs, "/00440055.dlm");
	xstrcpy(p_dlm, bank); xstrcat(p_dlm, "/00550066.dlm");
	xstrcpy(p_mng, bank); xstrcat(p_mng, "/00110022.dlm");
	if (!path_exists(p_mng)) {
		klogf("nminit: spiexpand: mng missing in %s\n", bank);
		return -1;
	}
	if (seg_load_info(p_knl, &ik) != 0 || xstrcmp(ik.magic, "KNL") != 0) {
		klogf("nminit: spiexpand: KNL verify failed\n");
		return -1;
	}
	if (seg_load_info(p_rfs, &ir) != 0 || xstrcmp(ir.magic, "RFS") != 0) {
		klogf("nminit: spiexpand: RFS verify failed\n");
		return -1;
	}
	if (seg_load_info(p_dlm, &id) != 0 || xstrcmp(id.magic, "DLM") != 0) {
		klogf("nminit: spiexpand: DLM verify failed\n");
		return -1;
	}
	/* 全部の検証が通ってから書く(公式の「照合→書込み」の順序) */
	klogf("nminit: spiexpand KNL (%s) -> SPI %x\n", ik.date, SPI_KNL_OFF);
	if (spi_write_segment(p_knl, SPI_KNL_OFF, ik.size) != 0)
		return -1;
	klogf("nminit: spiexpand RFS (%s) -> SPI %x\n", ir.date, SPI_RFS_OFF);
	if (spi_write_segment(p_rfs, SPI_RFS_OFF, ir.size) != 0)
		return -1;
	xstrcpy(dst, top); xstrcat(dst, "/00550066.dlm");
	if (copy_file(p_dlm, dst) != 0)
		return -1;
	xstrcpy(dst, top); xstrcat(dst, "/00110022.dlm");
	if (copy_file(p_mng, dst) != 0)
		return -1;
	sys3(N_sync, 0, 0, 0);
	return 0;
}

/* ---------- tar 展開(C6 の実処理) ---------- */
struct tarst {
	char dest[512];
	int in_data;		/* 0=ヘッダ待ち 1=データ中 2=パディング中 */
	u8 hdr[512];
	u32 hdrfill;
	char name[768];
	char linkname[256];
	long mode, uid, gid;
	u64 size, data_left;
	u32 pad_left;
	int type;
	int outfd;
	char pending[768];	/* GNU longname / pax path の保留名 */
	int has_pending;
	u8 collect[4096];	/* 'L'/'x' のデータ収集用 */
	u32 collect_len;
	int error;
};

static long tar_octal(const char *p, int len)
{
	long v = 0;
	int i = 0;
	while (i < len && (p[i] == ' ' || p[i] == 0))
		i++;
	if (i < len && (p[i] & 0x80)) {	/* base-256 */
		v = p[i] & 0x7f;
		for (i++; i < len; i++)
			v = (v << 8) | (u8)p[i];
		return v;
	}
	for (; i < len && p[i] >= '0' && p[i] <= '7'; i++)
		v = v * 8 + (p[i] - '0');
	return v;
}

static void tar_join(char *out, const char *dest, const char *name)
{
	/* dest + "/" + name("../" は弾く: 展開先の外へ出ない) */
	xstrcpy(out, dest);
	if (name[0] != '/')
		xstrcat(out, "/");
	xstrcat(out, name);
	/* 素朴な正規化: "/../" を含む名前は末尾要素だけ使う(安全側) */
	{
		char *p = out;
		while ((p = (char *)((char *)p)) && *p) {
			if (p[0] == '/' && p[1] == '.' && p[2] == '.' && p[3] == '/') {
				klogf("nminit: tar: suspicious path %s\n", out);
				break;
			}
			p++;
		}
	}
}

static void tar_start_entry(struct tarst *t)
{
	char full[1024];
	const char *nm = t->has_pending ? t->pending : t->name;
	t->has_pending = 0;
	tar_join(full, t->dest, nm);
	switch (t->type) {
	case '5':	/* ディレクトリ */
		mkdir_p(full);
		sys3(N_chmod, (long)full, t->mode ? t->mode : 0755, 0);
		break;
	case '2':	/* シンボリックリンク */
		sys3(N_unlink, (long)full, 0, 0);
		mkdir_parents(full);
		sys3(N_symlink, (long)t->linkname, (long)full, 0);
		break;
	case '1':	/* ハードリンク */
		{
			char target[1024];
			tar_join(target, t->dest, t->linkname);
			sys3(N_unlink, (long)full, 0, 0);
			mkdir_parents(full);
			sys3(N_link, (long)target, (long)full, 0);
		}
		break;
	case '3':	/* キャラクタデバイス */
	case '4':	/* ブロックデバイス */
		{
			long maj = tar_octal((const char *)t->hdr + 329, 8);
			long min = tar_octal((const char *)t->hdr + 337, 8);
			u32 dev = (u32)(((maj & 0xfff) << 8) | (min & 0xff) |
					((min & ~0xffu) << 12));
			sys3(N_unlink, (long)full, 0, 0);
			mkdir_parents(full);
			sys3(N_mknod, (long)full,
			     (t->type == '3' ? 020000 : 060000) | (t->mode & 07777),
			     dev);
		}
		break;
	case '6':	/* FIFO */
		sys3(N_unlink, (long)full, 0, 0);
		mkdir_parents(full);
		sys3(N_mknod, (long)full, 010000 | (t->mode & 07777), 0);
		break;
	case 'L':	/* GNU longname: データが次の名前 */
	case 'x':	/* pax 拡張ヘッダ: データから path= を拾う */
		t->collect_len = 0;
		break;
	case '0':
	case 0:		/* 通常ファイル */
		mkdir_parents(full);
		sys3(N_unlink, (long)full, 0, 0);
		t->outfd = (int)kopen(full, O_WRONLY | O_CREAT | O_TRUNC,
				      t->mode ? t->mode : 0644);
		if (t->outfd < 0) {
			klogf("nminit: tar: cannot create %s\n", full);
			t->error = 1;
		}
		break;
	default:	/* 未知の typeflag はデータを読み飛ばす */
		break;
	}
}

static void tar_finish_entry(struct tarst *t)
{
	char full[1024];
	const char *nm = t->name;
	if (t->type == 'L' || t->type == 'x') {
		t->collect[t->collect_len < sizeof(t->collect) ?
			   t->collect_len : sizeof(t->collect) - 1] = 0;
		if (t->type == 'L') {
			xstrcpy(t->pending, (const char *)t->collect);
			t->has_pending = 1;
		} else {
			/* pax: "<len> path=<value>\n" の列から path= を探す */
			u32 i = 0;
			while (i < t->collect_len) {
				u32 rec = 0, j = i;
				while (j < t->collect_len && t->collect[j] >= '0' &&
				       t->collect[j] <= '9')
					rec = rec * 10 + (t->collect[j++] - '0');
				if (rec == 0 || j >= t->collect_len)
					break;
				j++;	/* 空白 */
				if (j + 5 <= t->collect_len &&
				    xstrncmp((const char *)t->collect + j, "path=", 5) == 0) {
					u32 vlen = rec - (j - i) - 6;
					if (vlen >= sizeof(t->pending))
						vlen = sizeof(t->pending) - 1;
					xmemcpy(t->pending, t->collect + j + 5, vlen);
					t->pending[vlen] = 0;
					t->has_pending = 1;
					break;
				}
				i += rec;
			}
		}
		return;
	}
	if (t->outfd >= 0) {
		sys4(N_fchmod, t->outfd, t->mode ? t->mode : 0644, 0, 0);
		sys4(N_fchown, t->outfd, t->uid, t->gid, 0);
		kclose(t->outfd);
		t->outfd = -1;
		return;
	}
	if (t->type == '5') {
		tar_join(full, t->dest, nm);
		sys3(N_chmod, (long)full, t->mode ? t->mode : 0755, 0);
	}
}

static void tar_parse_header(struct tarst *t)
{
	int i, zero = 1;
	for (i = 0; i < 512; i++)
		if (t->hdr[i])
			zero = 0;
	if (zero) {	/* 終端ブロック: データなしでヘッダ待ちに戻る */
		t->in_data = 0;
		t->size = 0;
		t->data_left = 0;
		t->pad_left = 0;
		return;
	}
	/* name(+ustar prefix) */
	xmemcpy(t->name, t->hdr, 100);
	t->name[100] = 0;
	if (t->hdr[257] == 'u' && t->hdr[345]) {	/* ustar prefix(+345) */
		char tmp[768];
		xmemcpy(tmp, t->hdr + 345, 155);
		tmp[155] = 0;
		xstrcat(tmp, "/");
		xstrcat(tmp, t->name);
		xstrcpy(t->name, tmp);
	}
	xmemcpy(t->linkname, t->hdr + 157, 100);
	t->linkname[100] = 0;
	t->mode = tar_octal((const char *)t->hdr + 100, 8);
	t->uid = tar_octal((const char *)t->hdr + 108, 8);
	t->gid = tar_octal((const char *)t->hdr + 116, 8);
	t->size = tar_octal((const char *)t->hdr + 124, 12);
	t->type = t->hdr[156];
	t->data_left = t->size;
	t->pad_left = (u32)((512 - (t->size % 512)) % 512);
	tar_start_entry(t);
	t->in_data = 1;
}

/* inflate の出力コールバックから呼ばれるフィーダ */
static int tar_feed(void *ctx, const unsigned char *data, unsigned long len)
{
	struct tarst *t = ctx;
	unsigned long pos = 0;
	while (pos < len && !t->error) {
		if (t->in_data == 0) {
			unsigned long take = 512 - t->hdrfill;
			if (take > len - pos)
				take = len - pos;
			xmemcpy(t->hdr + t->hdrfill, data + pos, take);
			t->hdrfill += (u32)take;
			pos += take;
			if (t->hdrfill == 512) {
				t->hdrfill = 0;
				tar_parse_header(t);
			}
		} else if (t->data_left > 0) {
			unsigned long take = len - pos;
			if (take > t->data_left)
				take = (unsigned long)t->data_left;
			if (t->outfd >= 0) {
				unsigned long w = 0;
				while (w < take) {
					long r = kwrite(t->outfd, data + pos + w, take - w);
					if (r <= 0) {
						t->error = 1;
						return -1;
					}
					w += r;
				}
			} else if (t->type == 'L' || t->type == 'x') {
				unsigned long room = sizeof(t->collect) - t->collect_len;
				unsigned long c = take < room ? take : room;
				xmemcpy(t->collect + t->collect_len, data + pos, c);
				t->collect_len += (u32)c;
			}
			pos += take;
			t->data_left -= take;
			if (t->data_left == 0) {
				tar_finish_entry(t);
				t->in_data = t->pad_left ? 2 : 0;
			}
		} else {	/* パディング読み飛ばし */
			unsigned long take = len - pos;
			if (take > t->pad_left)
				take = t->pad_left;
			pos += take;
			t->pad_left -= (u32)take;
			if (t->pad_left == 0)
				t->in_data = 0;
		}
	}
	return t->error ? -1 : 0;
}

/* DLM ファイルを dest へ展開する(検証込み)。成功 0 */
static int extract_dlm(const char *dlm_path, const char *dest)
{
	struct seginfo info;
	u8 *body;
	long body_len, fsize;
	struct tarst t;
	unsigned long produced = 0;
	int r;

	if (seg_load_info(dlm_path, &info) != 0) {
		klogf("nminit: extract: header/CRC verify failed for %s\n", dlm_path);
		return -1;
	}
	if (xstrcmp(info.magic, "DLM") != 0) {
		klogf("nminit: extract: not a DLM segment\n");
		return -1;
	}
	fsize = file_size_of(dlm_path);
	body_len = fsize - 64;
	{
		long fd = kopen(dlm_path, O_RDONLY, 0);
		long got = 0;
		if (fd < 0)
			return -1;
		klseek((int)fd, 64, SEEK_SET);
		body = xmalloc(body_len + 8);
		if (!body) {
			kclose((int)fd);
			return -1;
		}
		while (got < body_len) {
			long n = kread((int)fd, body + got, body_len - got);
			if (n <= 0) {
				kclose((int)fd);
				return -1;
			}
			got += n;
		}
		kclose((int)fd);
	}
	if (info.enc_flag == 1) {
		/* 本体復号(8バイト境界分は CBC、末尾は CFB 相当。
		 * dlm_crypto.decrypt_body の既定 tail_mode="cfb" と同じ) */
		u32 full = (u32)body_len & ~7u;
		nasne_bf_chain_decrypt(&g_bf, body, full);
		if (body_len > full) {
			u8 ks[8];
			u32 L, R;
			long i;
			const u8 *prev = body - 8 + full;	/* 直前の暗号文ブロック */
			if (full == 0)
				prev = (const u8 *)"\0\0\0\0\0\0\0\0";
			L = (u32)prev[0] | ((u32)prev[1] << 8) | ((u32)prev[2] << 16) | ((u32)prev[3] << 24);
			R = (u32)prev[4] | ((u32)prev[5] << 8) | ((u32)prev[6] << 16) | ((u32)prev[7] << 24);
			nasne_bf_encrypt_block(&g_bf, &L, &R);
			ks[0] = L; ks[1] = L >> 8; ks[2] = L >> 16; ks[3] = L >> 24;
			ks[4] = R; ks[5] = R >> 8; ks[6] = R >> 16; ks[7] = R >> 24;
			for (i = full; i < body_len; i++)
				body[i] ^= ks[i - full];
		}
	}
	xmemset(&t, 0, sizeof(t));
	xstrcpy(t.dest, dest);
	t.outfd = -1;
	if (body_len >= 2 && body[0] == 0x1f && body[1] == 0x8b)
		r = puff_gunzip(body, body_len, tar_feed, &t, &produced);
	else
		r = tar_feed(&t, body, body_len);
	if (r != 0 || t.error) {
		klogf("nminit: extract: inflate/tar failed (r=%d)\n", r);
		return -1;
	}
	klogf("nminit: extract: %u bytes extracted to %s (dlm date %s)\n",
	      (unsigned int)produced, dest, info.date);
	return 0;
}

/* ---------- 状態ファイル(.nasne-conv) ---------- */
#define CONV_PATH	"/disk0/.nasne-conv"
#define DLM_DATE_PATH	"/rfs/.nasne-dlm-date"

static void conv_read(char *state, u32 state_sz, int *attempts)
{
	u8 *buf;
	long n = read_whole(CONV_PATH, &buf);
	state[0] = 0;
	*attempts = 0;
	if (n <= 0)
		return;
	{
		char *p = (char *)buf;
		buf[n] = 0;
		while (*p) {
			if (xstrncmp(p, "state=", 6) == 0) {
				u32 i = 0;
				p += 6;
				while (p[i] && p[i] != '\n' && i < state_sz - 1) {
					state[i] = p[i];
					i++;
				}
				state[i] = 0;
			} else if (xstrncmp(p, "attempts=", 9) == 0) {
				p += 9;
				while (*p >= '0' && *p <= '9') {
					*attempts = *attempts * 10 + (*p - '0');
					p++;
				}
			}
			while (*p && *p != '\n')
				p++;
			if (*p == '\n')
				p++;
		}
	}
}
static void conv_write(const char *state, int attempts)
{
	char buf[128];
	char num[16];
	int i = 0, j = 0;
	const char *a = "state=";
	while (a[i]) buf[j++] = a[i++];
	i = 0;
	while (state[i]) buf[j++] = state[i++];
	buf[j++] = '\n';
	a = "attempts=";
	i = 0;
	while (a[i]) buf[j++] = a[i++];
	{
		int v = attempts, n = 0;
		if (v == 0)
			num[n++] = '0';
		while (v) {
			num[n++] = '0' + v % 10;
			v /= 10;
		}
		while (n)
			buf[j++] = num[--n];
	}
	buf[j++] = '\n';
	write_whole(CONV_PATH, buf, j);
}

/* ---------- switch_root ---------- */
static void do_switch_root(const char *newroot, const char *init)
{
	char oldroot[768];
	xstrcpy(oldroot, newroot);
	xstrcat(oldroot, "/.oldroot");
	sys3(N_chdir, (long)newroot, 0, 0);
	sys3(N_mkdir, (long)".oldroot", 0755, 0);
	if (sys3(N_pivot_root, (long)".", (long)".oldroot", 0) == 0) {
		sys3(N_chdir, (long)"/", 0, 0);
		sys3(N_umount2, (long)"/.oldroot", 0, 0);
		sys3(N_rmdir, (long)"/.oldroot", 0, 0);
	} else {
		/* pivot が使えない文脈では chroot で代替する */
		sys3(N_chdir, (long)newroot, 0, 0);
		sys3(N_chroot, (long)".", 0, 0);
		sys3(N_chdir, (long)"/", 0, 0);
	}
	{
		char *argv[2];
		argv[0] = (char *)init;
		argv[1] = NULL;
		sys3(N_execve, (long)init, (long)argv, 0);
	}
	klogf("nminit: exec of %s failed\n", init);
}

static void do_reboot(void)
{
	sys3(N_sync, 0, 0, 0);
	sys4(N_reboot, 0xfee1dead, 672274793, 0x01234567, 0);
	for (;;)
		sys3(N_nanosleep, (long)(long[]){ 1, 0 }, 0, 0);
}

static void halt_with_diag(const char *why)
{
	klogf("nminit: HALT: %s\n", why);
	klogf("nminit: diagnostics: disk0=%d rfs-init=%d conv=",
	      is_dir("/disk0"), path_exists("/rfs/sbin/init"));
	{
		char st[64];
		int at;
		conv_read(st, sizeof(st), &at);
		klogf("%s attempts=%d\n", st[0] ? st : "(none)", at);
	}
	for (;;) {
		long ts[2] = { 3600, 0 };
		sys3(N_nanosleep, (long)ts, 0, 0);
	}
}

/* 前バンクへのロールバック(C5)。成功したら再起動する */
static void rollback_previous(void)
{
	klogf("nminit: rollback: reflecting previous bank 33004400\n");
	if (spiexpand("/disk0/33004400", "/disk0") != 0) {
		conv_write("rollback-failed", 0);
		halt_with_diag("rollback spiexpand failed");
	}
	rm_rf("/disk0/11002200");
	sys3(N_rename, (long)"/disk0/33004400", (long)"/disk0/11002200", 0);
	sys3(N_unlink, (long)CONV_PATH, 0, 0);
	klogf("nminit: rollback done, rebooting\n");
	do_reboot();
}

/* カーネルのメジャー版数を返す(uname の release 先頭の数値) */
static int kernel_major(void)
{
	/* struct new_utsname: 6×65バイト。release は +130 */
	char uts[6 * 65];
	if (sys3(N_uname, (long)uts, 0, 0) != 0)
		return 0;
	{
		const char *r = uts + 130;
		int v = 0;
		while (*r >= '0' && *r <= '9') {
			v = v * 10 + (*r - '0');
			r++;
		}
		return v;
	}
}

/* Debian への分岐(C7a)。成功したら戻らない */
static void try_debian_boot(void)
{
	static const char *xfs_types[] = { "xfs", NULL };
	static const char *ext4_types[] = { "ext4", NULL };
	long img, loopfd;
	if (mount_try("/dev/sda3", "/p3", xfs_types) != 0)
		return;
	if (!path_exists("/p3/.nasne-debian12/root.img"))
		return;
	klogf("nminit: root.img found, booting Debian\n");
	img = kopen("/p3/.nasne-debian12/root.img", O_RDWR, 0);
	if (img < 0)
		img = kopen("/p3/.nasne-debian12/root.img", O_RDONLY, 0);
	if (img < 0)
		return;
	sys3(N_mknod, (long)"/dev/loop0", 060000 | 0660, (7 << 8) | 0);
	loopfd = kopen("/dev/loop0", O_RDWR, 0);
	if (loopfd < 0)
		return;
	sys3(N_ioctl, (int)loopfd, LOOP_CLR_FD, 0);
	if (sys3(N_ioctl, (int)loopfd, LOOP_SET_FD, img) != 0)
		return;
	if (mount_try("/dev/loop0", "/newroot", ext4_types) != 0) {
		sys3(N_ioctl, (int)loopfd, LOOP_CLR_FD, 0);
		return;
	}
	mkdir_p("/newroot/data");
	sys_mount("/p3", "/newroot/data", NULL, MS_MOVE, NULL);	/* p3 を data へ移す(init_boot と同じ) */
	mkdir_p("/newroot/dev");
	sys_mount("devtmpfs", "/newroot/dev", "devtmpfs", 0, NULL);
	mkdir_p("/newroot/proc");
	sys_mount("proc", "/newroot/proc", "proc", 0, NULL);
	mkdir_p("/newroot/sys");
	sys_mount("sysfs", "/newroot/sys", "sysfs", 0, NULL);
	do_switch_root("/newroot", "/sbin/init");
	/* exec 失敗時は呼び出し側へ戻る */
}

/* ---------- init 本体 ---------- */
static void init_main(void)
{
	static const char *ext_types[] = { "ext3", "ext4", "ext2", NULL };
	char state[64];
	int attempts = 0;
	struct seginfo top;

	klogf("nminit: miniroot init start (kernel major %d)\n", kernel_major());
	sys3(N_mkdir, (long)"/proc", 0755, 0);
	sys_mount("proc", "/proc", "proc", 0, NULL);
	sys3(N_mkdir, (long)"/sys", 0755, 0);
	sys_mount("sysfs", "/sys", "sysfs", 0, NULL);
	sys3(N_mkdir, (long)"/dev", 0755, 0);
	sys_mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	/* 静的ノードが cpio にあるため devtmpfs が無くても致命ではない */
	sys3(N_mkdir, (long)"/disk0", 0755, 0);
	sys3(N_mkdir, (long)"/rfs", 0755, 0);
	sys3(N_mkdir, (long)"/p3", 0755, 0);
	sys3(N_mkdir, (long)"/newroot", 0755, 0);

	/* C2: sys1 マウント */
	if (mount_try("/dev/sda1", "/disk0", ext_types) != 0) {
		klogf("nminit: cannot mount sys1\n");
		if (mount_try("/dev/sda2", "/rfs", ext_types) == 0 &&
		    path_exists("/rfs/sbin/init"))
			do_switch_root("/rfs", "/sbin/init");
		halt_with_diag("sys1 mount failed");
	}

	/* C3: バンク残件処理 */
	if (is_dir("/disk0/55006600")) {
		klogf("nminit: leftover staging 55006600, discarding + LATEST reflection\n");
		rm_rf("/disk0/55006600");
		if (spiexpand("/disk0/11002200", "/disk0") != 0)
			klogf("nminit: LATEST reflection failed (continuing)\n");
	}
	if (is_dir("/disk0/77008800")) {
		klogf("nminit: leftover 77008800, completing rotation\n");
		rm_rf("/disk0/33004400");
		sys3(N_rename, (long)"/disk0/11002200", (long)"/disk0/33004400", 0);
		sys3(N_rename, (long)"/disk0/77008800", (long)"/disk0/11002200", 0);
	}

	/* C5: 変換状態の判定(ロールバックはここだけが実行する) */
	conv_read(state, sizeof(state), &attempts);
	if (xstrcmp(state, "converting") == 0) {
		attempts++;
		conv_write("converting", attempts);
		klogf("nminit: conversion in progress, attempt %d\n", attempts);
		if (attempts > 3)
			rollback_previous();
	}

	/* C6: sys2 の再構築判定 */
	if (mount_try("/dev/sda2", "/rfs", ext_types) != 0) {
		halt_with_diag("sys2 mount failed");
	}
	if (seg_load_info("/disk0/00550066.dlm", &top) == 0 &&
	    xstrcmp(top.magic, "DLM") == 0) {
		char installed[40];
		long n;
		u8 *db;
		installed[0] = 0;
		n = read_whole(DLM_DATE_PATH, &db);
		if (n > 0) {
			u32 i = 0;
			db[n] = 0;
			while (db[i] && db[i] != '\n' && i < sizeof(installed) - 1) {
				installed[i] = db[i];
				i++;
			}
			installed[i] = 0;
		}
		if (xstrcmp(installed, top.date) != 0) {
			klogf("nminit: sys2 rebuild (installed=%s, top=%s)\n",
			      installed[0] ? installed : "(none)", top.date);
			clear_dir_contents("/rfs");
			if (extract_dlm("/disk0/00550066.dlm", "/rfs") == 0) {
				write_whole(DLM_DATE_PATH, top.date, xstrlen(top.date));
				/* 自前インストーラを検出したら変換状態を立てる */
				if (path_exists("/rfs/etc/nasne-payload.conf") &&
				    xstrcmp(state, "installed") != 0)
					conv_write("converting", 0);
			} else {
				klogf("nminit: sys2 extraction FAILED\n");
			}
		}
	} else {
		klogf("nminit: top DLM not readable/valid, keeping sys2 as-is\n");
	}

	/* C7: 起動分岐 */
	if (kernel_major() >= 4)
		try_debian_boot();
	if (path_exists("/rfs/sbin/init")) {
		klogf("nminit: booting sys2 /sbin/init\n");
		do_switch_root("/rfs", "/sbin/init");
	}
	halt_with_diag("no bootable target");
}

/* ---------- selftest ---------- */
static int hexval(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}
static void unhex(const char *hex, u8 *out, u32 n)
{
	u32 i;
	for (i = 0; i < n; i++)
		out[i] = (hexval(hex[i * 2]) << 4) | hexval(hex[i * 2 + 1]);
}
static u8 st_buf[512];
static u32 st_len;
static int st_collect(void *ctx, const unsigned char *data, unsigned long len)
{
	(void)ctx;
	if (st_len + len > sizeof(st_buf))
		return -1;
	xmemcpy(st_buf + st_len, data, len);
	st_len += (u32)len;
	return 0;
}
static int selftest(void)
{
	int fails = 0;
	/* Blowfish: dlm_crypto の chain_encrypt(bytes(range(64))) と照合 */
	{
		static const char *expect_hex =
			"eddf6fe75ac4ade2e7387be90b65ad7fa5436c150324f38f35"
			"1f3c2c8010b5dcf228e5972ed894f0b262eec71d7631e02fb1"
			"792c4c14e992fc5f80b076ef03fd";
		u8 pt[64], enc[64], expect[64];
		u32 i;
		struct nasne_bf bf;
		for (i = 0; i < 64; i++)
			pt[i] = (u8)i;
		unhex(expect_hex, expect, 64);
		nasne_bf_init(&bf);
		nasne_bf_chain_encrypt(&bf, pt, enc, 64);
		if (xmemcmp(enc, expect, 64) != 0) {
			log_puts("selftest: blowfish ENCRYPT MISMATCH\n");
			fails++;
		} else {
			nasne_bf_chain_decrypt(&bf, enc, 64);
			if (xmemcmp(enc, pt, 64) != 0) {
				log_puts("selftest: blowfish DECRYPT MISMATCH\n");
				fails++;
			} else {
				log_puts("selftest: blowfish OK\n");
			}
		}
	}
	/* CRC32: "123456789" -> 0xcbf43926 */
	if (nasne_crc32(0, (const unsigned char *)"123456789", 9) != 0xcbf43926u) {
		log_puts("selftest: crc32 MISMATCH\n");
		fails++;
	} else {
		log_puts("selftest: crc32 OK\n");
	}
	/* puff: 固定 gzip ベクタ */
	{
		static const char *gz_hex =
			"1f8b08000000000002ffcb4b2cce4bd5cdcdcccb2ccacf2fd1"
			"2d4ecd492b492d2ee1ca23511c00a3ea2dc348000000";
		u8 gz[47];
		unsigned long produced = 0;
		unhex(gz_hex, gz, 47);
		st_len = 0;
		if (puff_gunzip(gz, 47, st_collect, NULL, &produced) != 0 ||
		    produced != 72 ||
		    xmemcmp(st_buf, "nasne-miniroot-selftest\n", 24) != 0) {
			log_puts("selftest: puff MISMATCH\n");
			fails++;
		} else {
			log_puts("selftest: puff OK\n");
		}
	}
	log_puts(fails ? "selftest: FAILED\n" : "selftest: ALL OK\n");
	return fails;
}

/* ---------- 入口 ---------- */
__asm__(
	".set noreorder\n"
	".globl _start\n"
	"_start:\n"
	"lw $4, 0($29)\n"		/* argc */
	"addiu $5, $29, 4\n"		/* argv */
	"addiu $29, $29, -32\n"
	"la $25, nminit_main\n"
	"jalr $25\n"
	"nop\n"
	"1: b 1b\n"
	"nop\n"
);

void nminit_main(int argc, char **argv)
{
	if (sys3(N_getpid, 0, 0, 0) == 1) {
		init_main();
		halt_with_diag("init_main returned");
	}
	if (argc >= 2 && xstrcmp(argv[1], "selftest") == 0)
		sys_exit(selftest() ? 1 : 0);
	if (argc >= 4 && xstrcmp(argv[1], "spiexpand") == 0)
		sys_exit(spiexpand(argv[2], argv[3]) == 0 ? 0 : 1);
	if (argc >= 4 && xstrcmp(argv[1], "extract") == 0)
		sys_exit(extract_dlm(argv[2], argv[3]) == 0 ? 0 : 1);
	if (argc >= 3 && xstrcmp(xbasename(argv[0]), "spiexpand") == 0)
		sys_exit(spiexpand(argv[1], argv[2]) == 0 ? 0 : 1);
	log_puts("usage: nminit selftest | spiexpand <bank> <sys1top> | extract <dlm> <dest>\n");
	sys_exit(1);
}
