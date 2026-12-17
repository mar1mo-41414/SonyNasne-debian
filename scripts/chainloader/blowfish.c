/* nasne 固有 Blowfish 変種。仕様は blowfish.h と dlm_crypto.py を参照。
 * dlm_crypto.py(NasneBlowfish)とバイト単位で一致することを、
 * miniroot の selftest と PC 側の相互検証で確認する。 */
#include "blowfish.h"

static const bf_u32 P_INIT[18] = {
	0x243f6a88, 0x85a308d3, 0x13198a2e, 0x03707344, 0xa4093822, 0x299f31d0,
	0x082efa98, 0xec4e6c89, 0x452821e6, 0x38d01377, 0xbe5466cf, 0x34e90c6c,
	0xc0ac29b7, 0xc97c50dd, 0x3f84d5b5, 0xb5470917, 0x9216d5d9, 0x8979fb1b,
};
/* 縮退した初期状態: S[box][*] = S_FILL[box](= 標準 S-box0 の先頭4語) */
static const bf_u32 S_FILL[4] = { 0xd1310ba6, 0x98dfb5ac, 0x2ffd72db, 0xd01adfb7 };
static const bf_u8 NASNE_KEY[16] = {
	0xf8, 0x55, 0xb6, 0xe8, 0xdf, 0x0e, 0xd0, 0xaf,
	0xd8, 0xfd, 0xcb, 0x49, 0x75, 0x1f, 0x5c, 0x99,
};

static bf_u32 bf_F(const struct nasne_bf *bf, bf_u32 x)
{
	return ((bf->S[0][(x >> 24) & 0xff] + bf->S[1][(x >> 16) & 0xff])
		^ bf->S[2][(x >> 8) & 0xff]) + bf->S[3][x & 0xff];
}

void nasne_bf_encrypt_block(struct nasne_bf *bf, bf_u32 *L, bf_u32 *R)
{
	bf_u32 l = *L, r = *R;
	int i;
	for (i = 0; i < 16; i++) {
		l ^= bf->P[i];
		r ^= bf_F(bf, l);
		bf_u32 t = l; l = r; r = t;
	}
	{ bf_u32 t = l; l = r; r = t; }
	r ^= bf->P[16];
	l ^= bf->P[17];
	*L = l; *R = r;
}

void nasne_bf_decrypt_block(struct nasne_bf *bf, bf_u32 *L, bf_u32 *R)
{
	bf_u32 l = *L, r = *R;
	int i;
	for (i = 17; i > 1; i--) {
		l ^= bf->P[i];
		r ^= bf_F(bf, l);
		bf_u32 t = l; l = r; r = t;
	}
	{ bf_u32 t = l; l = r; r = t; }
	r ^= bf->P[1];
	l ^= bf->P[0];
	*L = l; *R = r;
}

void nasne_bf_init(struct nasne_bf *bf)
{
	int i, box, ki = 0;
	bf_u32 L = 0, R = 0;
	for (i = 0; i < 18; i++)
		bf->P[i] = P_INIT[i];
	for (box = 0; box < 4; box++)
		for (i = 0; i < 256; i++)
			bf->S[box][i] = S_FILL[box];
	for (i = 0; i < 18; i++) {
		bf_u32 word = 0;
		int j;
		for (j = 0; j < 4; j++) {
			/* lb 相当: 鍵バイトを符号拡張してから OR する */
			bf_u32 b = (bf_u32)(long)(signed char)NASNE_KEY[ki];
			word = (word << 8) | b;
			ki++;
			if (ki >= 16)
				ki = 0;
		}
		bf->P[i] ^= word;
	}
	for (i = 0; i < 18; i += 2) {
		nasne_bf_encrypt_block(bf, &L, &R);
		bf->P[i] = L; bf->P[i + 1] = R;
	}
	for (box = 0; box < 4; box++)
		for (i = 0; i < 256; i += 2) {
			nasne_bf_encrypt_block(bf, &L, &R);
			bf->S[box][i] = L; bf->S[box][i + 1] = R;
		}
}

static bf_u32 rd_le(const bf_u8 *p)
{
	return (bf_u32)p[0] | ((bf_u32)p[1] << 8) | ((bf_u32)p[2] << 16) |
	       ((bf_u32)p[3] << 24);
}
static void wr_le(bf_u8 *p, bf_u32 v)
{
	p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}

void nasne_bf_chain_decrypt(struct nasne_bf *bf, bf_u8 *data, bf_u32 len)
{
	bf_u32 pl = 0, pr = 0, i;
	for (i = 0; i + 8 <= len; i += 8) {
		bf_u32 L = rd_le(data + i), R = rd_le(data + i + 4);
		bf_u32 sl = L, sr = R;
		nasne_bf_decrypt_block(bf, &L, &R);
		L ^= pl; R ^= pr;
		wr_le(data + i, L); wr_le(data + i + 4, R);
		pl = sl; pr = sr;
	}
}

void nasne_bf_chain_encrypt(struct nasne_bf *bf, const bf_u8 *in, bf_u8 *out,
			    bf_u32 len)
{
	bf_u32 pl = 0, pr = 0, i;
	for (i = 0; i + 8 <= len; i += 8) {
		bf_u32 L = rd_le(in + i) ^ pl, R = rd_le(in + i + 4) ^ pr;
		nasne_bf_encrypt_block(bf, &L, &R);
		wr_le(out + i, L); wr_le(out + i + 4, R);
		pl = L; pr = R;
	}
}
