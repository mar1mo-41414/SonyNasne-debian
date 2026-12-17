/* SHA-256 (FIPS 180-4) の素直な実装。 */
#include "sha256.h"

static const s256_u32 K[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
	0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
	0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
	0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
	0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
	0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
	0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
	0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
	0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

#define RR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_block(struct sha256 *s, const s256_u8 *p)
{
	s256_u32 w[64];
	int i;
	for (i = 0; i < 16; i++)
		w[i] = ((s256_u32)p[i * 4] << 24) | ((s256_u32)p[i * 4 + 1] << 16) |
		       ((s256_u32)p[i * 4 + 2] << 8) | (s256_u32)p[i * 4 + 3];
	for (i = 16; i < 64; i++) {
		s256_u32 s0 = RR(w[i - 15], 7) ^ RR(w[i - 15], 18) ^ (w[i - 15] >> 3);
		s256_u32 s1 = RR(w[i - 2], 17) ^ RR(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	{
		s256_u32 a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3];
		s256_u32 e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];
		for (i = 0; i < 64; i++) {
			s256_u32 S1 = RR(e, 6) ^ RR(e, 11) ^ RR(e, 25);
			s256_u32 ch = (e & f) ^ (~e & g);
			s256_u32 t1 = h + S1 + ch + K[i] + w[i];
			s256_u32 S0 = RR(a, 2) ^ RR(a, 13) ^ RR(a, 22);
			s256_u32 mj = (a & b) ^ (a & c) ^ (b & c);
			s256_u32 t2 = S0 + mj;
			h = g; g = f; f = e; e = d + t1;
			d = c; c = b; b = a; a = t1 + t2;
		}
		s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
		s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
	}
}

void sha256_init(struct sha256 *s)
{
	static const s256_u32 H0[8] = {
		0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
		0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
	};
	int i;
	for (i = 0; i < 8; i++)
		s->h[i] = H0[i];
	s->total = 0;
	s->buflen = 0;
}

void sha256_update(struct sha256 *s, const void *data, unsigned long len)
{
	const s256_u8 *p = (const s256_u8 *)data;
	s->total += len;
	while (len) {
		unsigned int take = 64 - s->buflen;
		if (take > len)
			take = (unsigned int)len;
		{
			unsigned int i;
			for (i = 0; i < take; i++)
				s->buf[s->buflen + i] = p[i];
		}
		s->buflen += take;
		p += take;
		len -= take;
		if (s->buflen == 64) {
			sha256_block(s, s->buf);
			s->buflen = 0;
		}
	}
}

void sha256_final(struct sha256 *s, s256_u8 out[32])
{
	s256_u64 bits = s->total * 8;
	unsigned int i = s->buflen;
	int j;
	s->buf[i++] = 0x80;
	if (i > 56) {
		while (i < 64)
			s->buf[i++] = 0;
		sha256_block(s, s->buf);
		i = 0;
	}
	while (i < 56)
		s->buf[i++] = 0;
	for (j = 7; j >= 0; j--)
		s->buf[i++] = (s256_u8)(bits >> (j * 8));
	sha256_block(s, s->buf);
	for (j = 0; j < 8; j++) {
		out[j * 4] = s->h[j] >> 24;
		out[j * 4 + 1] = s->h[j] >> 16;
		out[j * 4 + 2] = s->h[j] >> 8;
		out[j * 4 + 3] = s->h[j];
	}
}
