/* SHA-256 (FIPS 180-4)。ペイロードの真正性確認用。 */
#ifndef NASNE_SHA256_H
#define NASNE_SHA256_H

typedef unsigned char s256_u8;
typedef unsigned int s256_u32;
typedef unsigned long long s256_u64;

struct sha256 {
	s256_u32 h[8];
	s256_u64 total;		/* ここまでの入力バイト数 */
	s256_u8 buf[64];
	unsigned int buflen;
};

void sha256_init(struct sha256 *s);
void sha256_update(struct sha256 *s, const void *data, unsigned long len);
void sha256_final(struct sha256 *s, s256_u8 out[32]);

#endif
