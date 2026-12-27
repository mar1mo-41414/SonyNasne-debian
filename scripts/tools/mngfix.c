/*
 * mngfix — 公式 nasne(v2.60)の /disk0/00110022.dlm(マネージャ、148B)を「その場で完全版にする」ツール。
 *
 * 背景(docs/17, docs/18): rootfs(00550066.dlm)のヘッダ +8 を 0 にしておくと、miniroot の init が
 * 00110022.dlm を自動生成するが、中身は「個体ID + rootfs 日付」だけで、KNL/RFS 日付と pad が空の不完全版
 * (そのまま使うと、起動後に固まる)。このツールは、自動生成版から個体IDを読み取り、完全版を組み立てて置き換える。
 * 公式 rootfs の startdtvtuner(procmng を起動する前)から呼ぶ想定。
 *
 * 形式(scripts/dlm_mng.py と同一): [0:4]=CRC32(平文0x90, LE) + [4:148]=独自Blowfish-CBC(IV=0)で暗号化した平文0x90。
 *   平文: [0:8]=個体ID, [8:16]=pad, [0x10:0x30]=rootfs日付, [0x30:0x50]=KNL日付, [0x50:0x70]=RFS日付, [0x70:0x90]=pad×4
 * 暗号は標準 Blowfish とは非互換(docs/07、scripts/dlm_crypto.py): 鍵 f855b6e8df0ed0afd8fdcb49751f5c99、符号付きバイトロード、
 * S-box の初期状態が S_INIT[0][box] で埋め尽くされる縮退版。
 *
 * 使い方:
 *   mngfix check  <00110022.dlm>                  中身を表示(CRC・個体ID・日付)。終了コード 0=完全版, 1=不完全版, 2=読めない
 *   mngfix fix    <00110022.dlm> <KNL日付> <RFS日付> 不完全版なら完全版へ書き換える(完全版なら何もしない)。
 *                                                  日付は例: "Mon Jun 17 18:31:10 2013" "Mon Jul  9 11:26:32 2012"
 *   mngfix chipid <00110022.dlm>                   個体ID(16桁の16進、小文字)だけを出力。読めなければ終了コード 2
 *   mngfix hai    <出力dir> <個体ID16桁> <ベンダ> <モデル> <シリアル>
 *                                                  p3 直下の 00000000.hai / 00000001.hai(HDD 登録情報、65536B)を作る(scripts/nasne_hai.py の C 移植。
 *                                                  形式は docs/24。空の HDD の p3 初期構造をその場で作るため)
 *   mngfix isblank <パス> <バイト数>                先頭が全てゼロなら 0、そうでなければ 1、読めなければ 2(p3 が未初期化かの判定。od 等が無い環境向け)
 *   mngfix nvshow <登録表>                          本体のNV(SPIのjffs2)にある「登録HDDの表」(10000100 / 20000100)の中身を表示。読めなければ終了コード 2
 *   mngfix nvreg <登録表> <ベンダ> <モデル> <シリアル>  登録表の内蔵HDD(hdd0 / xfs)のレコードを、いま挿してあるHDDに書き換える(HDD換装で録画を持ち越すとき。
 *                                                  docs/30 の登録表の書き換え。他のレコード(外付けUSBの登録など)はそのまま)。
 *   mngfix nvregext <登録表> <ベンダ> <モデル> <シリアル>  登録表の外付けHDD(FS が vfat のレコード。内蔵の hdd0 / xfs ではない)を書き換える
 *                                                  (外付けHDDを新しいものへ換えて、外付けの録画を持ち越すとき。内蔵や他のレコードはそのまま)。
 *                                                  一時ファイルに書いて rename する(途中で電源が落ちても元のファイルか新しいファイルのどちらか)。
 *                                                  終了コード 0=書き換えた, 10=すでに一致(何もしない), 2=読めない/CRC不一致, 3=内蔵HDDのレコードが無い, 4=2個以上ある, 5=書けない
 *   mngfix selftest                                自己検査(暗号の往復)
 * libc 不使用の静的バイナリ(公式の 2.6.29 カーネルでも動く。mtdtool と同じ方式)。
 * ビルド: mipsel-linux-gnu-gcc -nostdlib -static -fno-pic -mno-abicalls -mips32r2 -O2 -ffreestanding
 *         -fno-tree-loop-distribute-patterns -fno-stack-protector -e __start -o mngfix mngfix.c
 * ホスト試験: -DHOST を付けると通常の main + libc でビルドできる
 */

typedef unsigned char uint8_t;
typedef unsigned int uint32_t;
typedef int int32_t;

#define S_exit 4001
#define S_read 4003
#define S_write 4004
#define S_open 4005
#define S_close 4006
#define S_rename 4038
#define S_unlink 4010
#define S_sync 4036
#define S_fsync 4118
static long syscall(long n, long a, long b, long c) {
	register long v0 __asm__("$2") = n;
	register long a0 __asm__("$4") = a;
	register long a1 __asm__("$5") = b;
	register long a2 __asm__("$6") = c;
	register long a3 __asm__("$7") = 0;
	__asm__ volatile("syscall" : "+r"(v0), "+r"(a3) : "r"(a0), "r"(a1), "r"(a2) : "memory", "$1", "$3", "$8", "$9", "$10", "$11", "$12", "$13", "$14", "$15", "$24", "$25", "hi", "lo");
	return a3 ? -v0 : v0;
}

static unsigned long slen(const char *s) { unsigned long n = 0; while (s[n]) n++; return n; }
static void ws(const char *s) { syscall(S_write, 1, (long)s, slen(s)); }
static void wsq(const char *s, int max)	/* 固定長フィールドを '...' で表示 */
{
	int n = 0;
	while (n < max && s[n]) n++;
	ws("'"); syscall(S_write, 1, (long)s, n); ws("'");
}
static void whex(const uint8_t *p, int n)
{
	char b[3]; int i;
	for (i = 0; i < n; i++) {
		int h = p[i] >> 4, l = p[i] & 15;
		b[0] = h < 10 ? '0' + h : 'a' + h - 10; b[1] = l < 10 ? '0' + l : 'a' + l - 10; b[2] = 0;
		ws(b);
	}
}
static void mcopy(uint8_t *d, const uint8_t *s, int n) { int i; for (i = 0; i < n; i++) d[i] = s[i]; }
static void mzero(uint8_t *d, int n) { int i; for (i = 0; i < n; i++) d[i] = 0; }
static int mdiff(const uint8_t *a, const uint8_t *b, int n) { int i; for (i = 0; i < n; i++) if (a[i] != b[i]) return 1; return 0; }
static int seq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

static const uint32_t P_INIT[18] = {
	0x243f6a88, 0x85a308d3, 0x13198a2e, 0x03707344, 0xa4093822, 0x299f31d0,
	0x082efa98, 0xec4e6c89, 0x452821e6, 0x38d01377, 0xbe5466cf, 0x34e90c6c,
	0xc0ac29b7, 0xc97c50dd, 0x3f84d5b5, 0xb5470917, 0x9216d5d9, 0x8979fb1b,
};
static const uint32_t S_FILL[4] = { 0xd1310ba6, 0x98dfb5ac, 0x2ffd72db, 0xd01adfb7 };
static const signed char KEY[16] = {
	(signed char)0xf8, 0x55, (signed char)0xb6, (signed char)0xe8, (signed char)0xdf, 0x0e, (signed char)0xd0, (signed char)0xaf,
	(signed char)0xd8, (signed char)0xfd, (signed char)0xcb, 0x49, 0x75, 0x1f, 0x5c, (signed char)0x99,
};
static uint32_t P[18], S[4][256];

static uint32_t F(uint32_t x)
{
	return (((S[0][x >> 24] + S[1][(x >> 16) & 255]) ^ S[2][(x >> 8) & 255]) + S[3][x & 255]);
}

static void enc_block(uint32_t *pl, uint32_t *pr)
{
	uint32_t L = *pl, R = *pr, t;
	int i;
	for (i = 0; i < 16; i++) {
		L ^= P[i];
		R ^= F(L);
		t = L; L = R; R = t;
	}
	t = L; L = R; R = t;
	R ^= P[16];
	L ^= P[17];
	*pl = L; *pr = R;
}

static void dec_block(uint32_t *pl, uint32_t *pr)
{
	uint32_t L = *pl, R = *pr, t;
	int i;
	for (i = 17; i > 1; i--) {
		L ^= P[i];
		R ^= F(L);
		t = L; L = R; R = t;
	}
	t = L; L = R; R = t;
	R ^= P[1];
	L ^= P[0];
	*pl = L; *pr = R;
}

static void bf_init(void)
{
	int i, box, ki = 0;
	uint32_t L = 0, R = 0;
	for (i = 0; i < 18; i++) P[i] = P_INIT[i];
	for (box = 0; box < 4; box++)
		for (i = 0; i < 256; i++)
			S[box][i] = S_FILL[box];
	for (i = 0; i < 18; i++) {
		uint32_t w = 0;
		int k;
		for (k = 0; k < 4; k++) {
			uint32_t a = (uint32_t)(int32_t)KEY[ki];	/* 符号付きロード(符号拡張)。OR で畳む */
			ki++;
			w = (w << 8);
			w |= a;
			if (ki >= 16)
				ki = 0;
		}
		P[i] ^= w;
	}
	for (i = 0; i < 18; i += 2) {
		enc_block(&L, &R);
		P[i] = L; P[i + 1] = R;
	}
	for (box = 0; box < 4; box++)
		for (i = 0; i < 256; i += 2) {
			enc_block(&L, &R);
			S[box][i] = L; S[box][i + 1] = R;
		}
}

static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static void wr32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

/* CBC 風(IV=0)。dlm_crypto.py の chain_decrypt/chain_encrypt と同じ。リトルエンディアンのワード */
static void chain_decrypt(const uint8_t *in, uint8_t *out, int n)
{
	uint32_t pl = 0, pr = 0;
	int i;
	for (i = 0; i < n; i += 8) {
		uint32_t L = rd32(in + i), R = rd32(in + i + 4), sl = L, sr = R;
		dec_block(&L, &R);
		L ^= pl; R ^= pr;
		wr32(out + i, L); wr32(out + i + 4, R);
		pl = sl; pr = sr;
	}
}

static void chain_encrypt(const uint8_t *in, uint8_t *out, int n)
{
	uint32_t pl = 0, pr = 0;
	int i;
	for (i = 0; i < n; i += 8) {
		uint32_t L = rd32(in + i) ^ pl, R = rd32(in + i + 4) ^ pr;
		enc_block(&L, &R);
		wr32(out + i, L); wr32(out + i + 4, R);
		pl = L; pr = R;
	}
}

static uint32_t crc32_z(const uint8_t *p, int n)
{
	uint32_t c = 0xffffffffu;
	int i, k;
	for (i = 0; i < n; i++) {
		c ^= p[i];
		for (k = 0; k < 8; k++)
			c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
	}
	return ~c;
}


/* ---- .hai(HDD 登録情報)。scripts/nasne_hai.py の encode と同じ。乱数で埋めた 65536B に 4 つの文字列を置き、255 バイト周期の鍵で XOR ---- */
static const uint8_t HAI_CONST[255] = {
	0x48, 0x77, 0x69, 0x2a, 0x6a, 0x2c, 0x50, 0x2a, 0x4a, 0x6a, 0x6e, 0x67, 0x61, 0x72, 0x6f, 0x71,
	0x34, 0x33, 0x6f, 0x68, 0x72, 0x77, 0x6e, 0x61, 0x70, 0x39, 0x2b, 0x4c, 0x69, 0x70, 0x71, 0x61,
	0x64, 0x67, 0x3a, 0x70, 0x6f, 0x69, 0x71, 0x6a, 0x3b, 0x6e, 0x6c, 0x61, 0x61, 0x39, 0x6a, 0x34,
	0x72, 0x3b, 0x6d, 0x76, 0x61, 0x67, 0x66, 0x74, 0x71, 0x61, 0x6c, 0x61, 0x3a, 0x30, 0x49, 0x4c,
	0x6c, 0x3b, 0x67, 0x71, 0x48, 0x66, 0x67, 0x65, 0x64, 0x61, 0x44, 0x52, 0x28, 0x34, 0x61, 0x67,
	0x6f, 0x45, 0x6e, 0x6c, 0x61, 0x69, 0x70, 0x65, 0x38, 0x69, 0x71, 0x34, 0x66, 0x67, 0x6b, 0x6c,
	0x61, 0x6f, 0x68, 0x67, 0x61, 0x6a, 0x66, 0x71, 0x61, 0x69, 0x72, 0x61, 0x6e, 0x7a, 0x69, 0x40,
	0x2d, 0x61, 0x68, 0x67, 0x48, 0x61, 0x71, 0x3b, 0x65, 0x6c, 0x6b, 0x6a, 0x4f, 0x55, 0x49, 0x68,
	0x67, 0x61, 0x76, 0x69, 0x6f, 0x69, 0x61, 0x72, 0x67, 0x61, 0x6c, 0x6b, 0x61, 0x3a, 0x3a, 0x71,
	0x48, 0x49, 0x4f, 0x66, 0x48, 0x46, 0x64, 0x65, 0x62, 0x6e, 0x55, 0x4f, 0x49, 0x72, 0x69, 0x6f,
	0x67, 0x61, 0x28, 0x55, 0x6d, 0x61, 0x65, 0x38, 0x34, 0x68, 0x62, 0x3d, 0x61, 0x72, 0x6c, 0x6b,
	0x61, 0x61, 0x72, 0x79, 0x67, 0x67, 0x72, 0x6f, 0x69, 0x38, 0x75, 0x70, 0x72, 0x61, 0x6c, 0x6b,
	0x6a, 0x40, 0x50, 0x4f, 0x49, 0x4a, 0x47, 0x69, 0x68, 0x61, 0x72, 0x40, 0x72, 0x72, 0x66, 0x67,
	0x67, 0x61, 0x76, 0x38, 0x39, 0x68, 0x67, 0x39, 0x61, 0x72, 0x68, 0x71, 0x6a, 0x72, 0x65, 0x47,
	0x28, 0x45, 0x54, 0x68, 0x61, 0x61, 0x69, 0x38, 0x68, 0x66, 0x70, 0x73, 0x33, 0x62, 0x76, 0x64,
	0x37, 0x75, 0x77, 0x61, 0x61, 0x3b, 0x66, 0x76, 0x55, 0x49, 0x72, 0x69, 0x3b, 0x39, 0x2b,
};
#define HAI_SIZE 0x10000
#define HAI_KEYOFF 21064
#define HAI_SUMOFF 144

static int read_random(uint8_t *p, int n)
{
	long fd = syscall(S_open, (long)"/dev/urandom", 0, 0), got = 0, r;
	if (fd < 0) return -1;
	while (got < n && (r = syscall(S_read, fd, (long)(p + got), n - got)) > 0) got += r;
	syscall(S_close, fd, 0, 0);
	return got == n ? 0 : -1;
}

static int hai_make(const char *path, const char *chipid, const char *vendor, const char *model, const char *serial)
{
	static uint8_t plain[HAI_SIZE], out[HAI_SIZE];
	static const struct { int off; } F[4] = { { 8537 }, { 5649 }, { 11375 }, { 4259 } };
	const char *val[4];
	int i, k;
	uint8_t key[255];
	uint32_t sum = 0;
	long fd, w = 0, r;
	val[0] = chipid; val[1] = vendor; val[2] = model; val[3] = serial;
	if (read_random(plain, HAI_SIZE)) { ws("乱数を読めない\n"); return -1; }
	for (k = 0; k < 4; k++) {
		unsigned long l = slen(val[k]);
		if (l > 255) { ws("文字列が長すぎる\n"); return -1; }
		mzero(plain + F[k].off, 256);
		mcopy(plain + F[k].off, (const uint8_t *)val[k], l);
	}
	for (i = 0; i < 255; i++) key[i] = plain[HAI_KEYOFF + i] ^ HAI_CONST[i];
	for (i = 0; i < HAI_SIZE; i++) out[i] = plain[i] ^ key[i % 255];
	for (i = 0; i < 255; i++) out[HAI_KEYOFF + i] = plain[HAI_KEYOFF + i];	/* 鍵の領域は平文のまま */
	mzero(out + HAI_SUMOFF, 4);
	for (i = 0; i < 0x8000; i += 2) sum += out[i] | (out[i + 1] << 8);
	wr32(out + HAI_SUMOFF, sum);
	fd = syscall(S_open, (long)path, 0x100 | 0x200 | 1, 0644);
	if (fd < 0) { ws(path); ws(": 作れない\n"); return -1; }
	while (w < HAI_SIZE) {
		r = syscall(S_write, fd, (long)(out + w), HAI_SIZE - w);
		if (r <= 0) { ws("書き込み失敗\n"); syscall(S_close, fd, 0, 0); return -1; }
		w += r;
	}
	syscall(S_fsync, fd, 0, 0);
	syscall(S_close, fd, 0, 0);
	return 0;
}

static int valid_hex16(const char *s)
{
	int i;
	if (slen(s) != 16) return 0;
	for (i = 0; i < 16; i++)
		if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return 0;
	return 1;
}

#define FILE_SZ 148
#define PT_SZ 0x90

static int load(const char *path, uint8_t pt[PT_SZ])
{
	static uint8_t buf[FILE_SZ + 8];
	long fd = syscall(S_open, (long)path, 0, 0), n, got = 0;
	if (fd < 0) { ws(path); ws(": 開けない\n"); return -1; }
	while (got < FILE_SZ + 1 && (n = syscall(S_read, fd, (long)(buf + got), FILE_SZ + 1 - got)) > 0) got += n;
	syscall(S_close, fd, 0, 0);
	if (got != FILE_SZ) { ws(path); ws(": サイズが148ではない\n"); return -1; }
	chain_decrypt(buf + 4, pt, PT_SZ);
	if (crc32_z(pt, PT_SZ) != rd32(buf)) { ws(path); ws(": CRC 不一致\n"); return -1; }
	return 0;
}

static void show(const uint8_t *pt)
{
	ws("個体ID: "); whex(pt, 8);
	ws("\npad: "); whex(pt + 8, 8);
	ws("\nrootfs日付: "); wsq((const char *)pt + 0x10, 32);
	ws("\nKNL日付: "); wsq((const char *)pt + 0x30, 32);
	ws("\nRFS日付: "); wsq((const char *)pt + 0x50, 32);
	ws("\n");
}

static int is_complete(const uint8_t *pt)
{
	return pt[0x30] != 0 && pt[0x50] != 0 && pt[8] != 0;
}

static int store(const char *path, const uint8_t pt[PT_SZ])
{
	static uint8_t buf[FILE_SZ], back[PT_SZ];
	static char tmp[512];
	unsigned long pl = slen(path), i;
	long fd, w = 0, r;
	if (pl + 5 > sizeof tmp) return -1;
	for (i = 0; i < pl; i++) tmp[i] = path[i];
	tmp[pl] = '.'; tmp[pl + 1] = 't'; tmp[pl + 2] = 'm'; tmp[pl + 3] = 'p'; tmp[pl + 4] = 0;
	wr32(buf, crc32_z(pt, PT_SZ));
	chain_encrypt(pt, buf + 4, PT_SZ);
	chain_decrypt(buf + 4, back, PT_SZ);
	if (mdiff(back, pt, PT_SZ)) { ws("内部エラー: 暗号の往復が一致しない\n"); return -1; }
	fd = syscall(S_open, (long)tmp, 0x100 | 0x200 | 1, 0644);	/* MIPS: O_CREAT=0x100 O_TRUNC=0x200 O_WRONLY=1 */
	if (fd < 0) { ws("一時ファイルを作れない\n"); return -1; }
	while (w < FILE_SZ) {
		r = syscall(S_write, fd, (long)(buf + w), FILE_SZ - w);
		if (r <= 0) { ws("書き込み失敗\n"); syscall(S_close, fd, 0, 0); return -1; }
		w += r;
	}
	syscall(S_fsync, fd, 0, 0);
	syscall(S_close, fd, 0, 0);
	if (syscall(S_rename, (long)tmp, (long)path, 0) < 0) { ws("rename 失敗\n"); return -1; }
	syscall(S_sync, 0, 0, 0);
	return 0;
}


/* ---- NV の登録HDD表(10000100 / 20000100)。形式: [CRC32(LE)][独自Blowfish-CBC(IV=0)で暗号化した平文]。平文は 1044B のレコードの並び:
 *      +0 フラグ(u32) +4 名前[256] +0x104 FS[16] +0x114 ベンダ[256] +0x214 モデル[256] +0x314 シリアル[256]。docs/30 ---- */
#define NV_REC 1044
#define NV_MAXFILE 16384
#define NV_O_NAME 4
#define NV_O_FS 260
#define NV_O_VENDOR 276
#define NV_O_MODEL 532
#define NV_O_SERIAL 788

static int nv_load(const char *path, uint8_t *plain, int *plen)
{
	static uint8_t buf[NV_MAXFILE + 8];
	long fd = syscall(S_open, (long)path, 0, 0), n, got = 0;
	if (fd < 0) { ws(path); ws(": 開けない\n"); return -1; }
	while (got < NV_MAXFILE + 1 && (n = syscall(S_read, fd, (long)(buf + got), NV_MAXFILE + 1 - got)) > 0) got += n;
	syscall(S_close, fd, 0, 0);
	if (got < 12 || got > NV_MAXFILE || ((got - 4) & 7)) { ws(path); ws(": 登録表のサイズではない\n"); return -1; }
	chain_decrypt(buf + 4, plain, (int)got - 4);
	if (crc32_z(plain, (int)got - 4) != rd32(buf)) { ws(path); ws(": CRC 不一致(登録表ではない、または壊れている)\n"); return -1; }
	*plen = (int)got - 4;
	return 0;
}

static int nv_zero(const uint8_t *r, int n) { int i; for (i = 0; i < n; i++) if (r[i]) return 0; return 1; }

/* 内蔵HDDのレコード(フラグ1・名前 hdd0・FS xfs)を探す。見つかった数を返し、最初の位置を *at に */
static int nv_find(const uint8_t *plain, int plen, int *at)
{
	int i, hits = 0;
	*at = -1;
	for (i = 0; i + NV_REC <= plen; i += NV_REC) {
		const uint8_t *r = plain + i;
		if (rd32(r) == 1 && seq((const char *)r + NV_O_NAME, "hdd0") && seq((const char *)r + NV_O_FS, "xfs")) {
			if (*at < 0) *at = i;
			hits++;
		}
	}
	return hits;
}

/* 外付けHDDのレコード(空でなく、内蔵の hdd0 / xfs ではなく、FS が vfat)を探す。見つかった数を返し、最初の位置を *at に */
static int nv_find_ext(const uint8_t *plain, int plen, int *at)
{
	int i, hits = 0;
	*at = -1;
	for (i = 0; i + NV_REC <= plen; i += NV_REC) {
		const uint8_t *r = plain + i;
		if (nv_zero(r, NV_REC)) continue;
		if (seq((const char *)r + NV_O_NAME, "hdd0") && seq((const char *)r + NV_O_FS, "xfs")) continue;
		if (seq((const char *)r + NV_O_FS, "vfat")) {
			if (*at < 0) *at = i;
			hits++;
		}
	}
	return hits;
}

static int nv_store(const char *path, const uint8_t *plain, int plen)
{
	static uint8_t buf[NV_MAXFILE + 8], back[NV_MAXFILE];
	static char tmp[512];
	unsigned long pl = slen(path), i;
	long fd, w = 0, r;
	if (pl + 7 > sizeof tmp) return -1;
	for (i = 0; i < pl; i++) tmp[i] = path[i];
	tmp[pl] = '.'; tmp[pl + 1] = 'n'; tmp[pl + 2] = 'v'; tmp[pl + 3] = 't'; tmp[pl + 4] = 'm'; tmp[pl + 5] = 'p'; tmp[pl + 6] = 0;
	wr32(buf, crc32_z(plain, plen));
	chain_encrypt(plain, buf + 4, plen);
	chain_decrypt(buf + 4, back, plen);
	if (mdiff(back, plain, plen)) { ws("内部エラー: 暗号の往復が一致しない\n"); return -1; }
	fd = syscall(S_open, (long)tmp, 0x100 | 0x200 | 1, 0644);
	if (fd < 0) { ws("一時ファイルを作れない: "); ws(tmp); ws("\n"); return -1; }
	while (w < plen + 4) {
		r = syscall(S_write, fd, (long)(buf + w), plen + 4 - w);
		if (r <= 0) { ws("書き込み失敗(空き不足など)\n"); syscall(S_close, fd, 0, 0); syscall(S_unlink, (long)tmp, 0, 0); return -1; }
		w += r;
	}
	if (syscall(S_fsync, fd, 0, 0) < 0) { ws("fsync 失敗\n"); syscall(S_close, fd, 0, 0); syscall(S_unlink, (long)tmp, 0, 0); return -1; }
	syscall(S_close, fd, 0, 0);
	if (syscall(S_rename, (long)tmp, (long)path, 0) < 0) { ws("rename 失敗\n"); syscall(S_unlink, (long)tmp, 0, 0); return -1; }
	syscall(S_sync, 0, 0, 0);
	return 0;
}

static void nv_field(uint8_t *rec, int off, const char *val)
{
	mzero(rec + off, 256);
	mcopy(rec + off, (const uint8_t *)val, slen(val));
}

static int nv_cmd(int ac, char **av)
{
	static uint8_t plain[NV_MAXFILE];
	int plen = 0, at, hits, i;
	if (nv_load(av[2], plain, &plen)) return 2;
	if (seq(av[1], "nvshow")) {
		for (i = 0; i + NV_REC <= plen; i += NV_REC) {
			const uint8_t *r = plain + i;
			if (nv_zero(r, NV_REC)) continue;
			ws("  ["); { char d[3] = { '0' + (i / NV_REC) / 10 % 10, '0' + (i / NV_REC) % 10, 0 }; ws(d); }
			ws("] 名前="); wsq((const char *)r + NV_O_NAME, 256);
			ws(" FS="); wsq((const char *)r + NV_O_FS, 16);
			ws(" ベンダ="); wsq((const char *)r + NV_O_VENDOR, 256);
			ws(" モデル="); wsq((const char *)r + NV_O_MODEL, 256);
			ws(" シリアル="); wsq((const char *)r + NV_O_SERIAL, 256);
			ws("\n");
		}
		return 0;
	}
	/* nvreg(内蔵)/ nvregext(外付け) */
	if (ac < 6) return 2;
	if (slen(av[3]) >= 256 || slen(av[4]) >= 256 || slen(av[5]) >= 256 || !av[3][0] || !av[4][0] || !av[5][0]) { ws("ベンダ・モデル・シリアルは1〜255文字\n"); return 2; }
	if (seq(av[1], "nvregext")) {
		hits = nv_find_ext(plain, plen, &at);
		if (hits == 0) { ws("外付けHDD(vfat)のレコードが無い(何もしない)\n"); return 3; }
		if (hits > 1) { ws("外付けHDDのレコードが2個以上ある(何もしない)\n"); return 4; }
	} else {
		hits = nv_find(plain, plen, &at);
		if (hits == 0) { ws("内蔵HDD(hdd0 / xfs)のレコードが無い(何もしない)\n"); return 3; }
		if (hits > 1) { ws("内蔵HDDのレコードが2個以上ある(何もしない)\n"); return 4; }
	}
	{
		uint8_t *r = plain + at;
		if (seq((const char *)r + NV_O_VENDOR, av[3]) && seq((const char *)r + NV_O_MODEL, av[4]) && seq((const char *)r + NV_O_SERIAL, av[5])) {
			ws("すでに一致(何もしない)\n");
			return 10;
		}
		ws("書き換え前: モデル="); wsq((const char *)r + NV_O_MODEL, 256); ws(" シリアル="); wsq((const char *)r + NV_O_SERIAL, 256); ws("\n");
		nv_field(r, NV_O_VENDOR, av[3]);
		nv_field(r, NV_O_MODEL, av[4]);
		nv_field(r, NV_O_SERIAL, av[5]);
	}
	if (nv_store(av[2], plain, plen)) return 5;
	ws("書き換え後: モデル="); wsq(av[4], 256); ws(" シリアル="); wsq(av[5], 256); ws("\n");
	return 0;
}

static int run(int ac, char **av)
{
	static const uint8_t PAD[8] = { 0x85, 0xa6, 0xf2, 0x15, 0x44, 0x71, 0xf4, 0xc4 };
	static uint8_t pt[PT_SZ];
	int i;
	bf_init();
	if (ac >= 2 && seq(av[1], "selftest")) {
		static uint8_t a[PT_SZ], b[PT_SZ], enc[PT_SZ];
		for (i = 0; i < PT_SZ; i++) a[i] = i * 7 + 3;
		chain_encrypt(a, enc, PT_SZ);
		chain_decrypt(enc, b, PT_SZ);
		if (mdiff(a, b, PT_SZ)) { ws("selftest: NG\n"); return 1; }
		ws("selftest: OK (enc[0..8]="); whex(enc, 8); ws(")\n");
		return 0;
	}
	if (ac >= 4 && seq(av[1], "isblank")) {
		static uint8_t b[4096];
		long fd = syscall(S_open, (long)av[2], 0, 0), r;
		unsigned long want = 0, got = 0, i;
		const char *q = av[3];
		while (*q >= '0' && *q <= '9') want = want * 10 + (*q++ - '0');
		if (fd < 0 || !want) return 2;
		while (got < want) {
			unsigned long n = want - got > sizeof b ? sizeof b : want - got;
			r = syscall(S_read, fd, (long)b, n);
			if (r <= 0) { syscall(S_close, fd, 0, 0); return 2; }
			for (i = 0; i < (unsigned long)r; i++)
				if (b[i]) { syscall(S_close, fd, 0, 0); return 1; }
			got += r;
		}
		syscall(S_close, fd, 0, 0);
		return 0;
	}
	if (ac >= 3 && seq(av[1], "chipid")) {
		if (load(av[2], pt)) return 2;
		whex(pt, 8);
		ws("\n");
		return 0;
	}
	if (ac >= 7 && seq(av[1], "hai")) {
		static char p0[512], p1[512];
		unsigned long dl = slen(av[2]);
		if (!valid_hex16(av[3])) { ws("個体IDは16桁の16進(小文字)\n"); return 2; }
		if (dl + 14 > sizeof p0) return 2;
		mcopy((uint8_t *)p0, (const uint8_t *)av[2], dl); mcopy((uint8_t *)p1, (const uint8_t *)av[2], dl);
		mcopy((uint8_t *)p0 + dl, (const uint8_t *)"/00000000.hai", 14);
		mcopy((uint8_t *)p1 + dl, (const uint8_t *)"/00000001.hai", 14);
		if (hai_make(p0, av[3], av[4], av[5], av[6]) || hai_make(p1, av[3], av[4], av[5], av[6])) return 2;
		ws("hai 作成: "); ws(p0); ws(" "); ws(p1); ws("\n");
		return 0;
	}
	if (ac >= 3 && (seq(av[1], "nvshow") || (ac >= 6 && (seq(av[1], "nvreg") || seq(av[1], "nvregext"))))) return nv_cmd(ac, av);
	if (ac >= 3 && seq(av[1], "check")) {
		if (load(av[2], pt)) return 2;
		show(pt);
		ws(is_complete(pt) ? "判定: 完全版\n" : "判定: 不完全版\n");
		return is_complete(pt) ? 0 : 1;
	}
	if (ac >= 5 && seq(av[1], "fix")) {
		if (load(av[2], pt)) return 2;
		if (is_complete(pt)) { ws("既に完全版(何もしない)\n"); return 0; }
		if (slen(av[3]) >= 32 || slen(av[4]) >= 32) { ws("日付が長すぎる\n"); return 2; }
		mcopy(pt + 8, PAD, 8);
		mzero(pt + 0x30, 0x40);
		mcopy(pt + 0x30, (const uint8_t *)av[3], slen(av[3]));
		mcopy(pt + 0x50, (const uint8_t *)av[4], slen(av[4]));
		for (i = 0; i < 4; i++) mcopy(pt + 0x70 + 8 * i, PAD, 8);
		if (store(av[2], pt)) return 2;
		if (load(av[2], pt)) return 2;
		show(pt);
		ws("完全版に書き換えた\n");
		return 0;
	}
	ws("使い方: mngfix check|chipid <00110022.dlm> | fix <00110022.dlm> <KNL日付> <RFS日付> | hai <出力dir> <個体ID> <ベンダ> <モデル> <シリアル> | nvshow <登録表> | nvreg <登録表> <ベンダ> <モデル> <シリアル> | nvregext <登録表> <ベンダ> <モデル> <シリアル> | selftest\n");
	return 2;
}

#ifdef HOST
#include <stdio.h>
int main(int ac, char **av) { return run(ac, av); }
#else
int main_c(long *sp)
{
	static char cl[1024]; static char *av[8]; int ac = 0;
	long fd = syscall(S_open, (long)"/proc/self/cmdline", 0, 0), i = 0;
	long n = fd >= 0 ? syscall(S_read, fd, (long)cl, sizeof(cl) - 1) : 0;
	(void)sp;
	if (n < 0) n = 0;
	cl[n] = 0;
	while (i < n && ac < 8) { av[ac++] = &cl[i]; while (i < n && cl[i]) i++; i++; }
	return run(ac, av);
}
__asm__(".text\n.globl __start\n.ent __start\n__start:\n"
	"move $4,$29\n"
	"subu $29,$29,32\n"
	"jal main_c\n"
	"nop\n"
	"move $4,$2\n"
	"li $2,4001\n"
	"syscall\n"
	".end __start\n");
#endif
