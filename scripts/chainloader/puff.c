/* DEFLATE 展開。puff(Mark Adler)の古典的な構成法(長さ別カウントによる
 * canonical Huffman 復号)を、自前コードとして書き直したもの。
 * ビット順・テーブルは RFC 1951 に従う。 */
#include "puff.h"

#define WINBITS 15
#define WINSIZE 32768UL

struct puff_state {
	const unsigned char *in;
	unsigned long inlen;
	unsigned long inpos;
	unsigned int bitbuf;
	int bitcnt;
	puff_out_fn out;
	void *ctx;
	unsigned long produced;		/* 総出力バイト数 */
	unsigned long flushed;		/* コールバック済みバイト数 */
	unsigned char win[WINSIZE];	/* 履歴窓(距離参照用) */
	int err;
};

static int puff_getbit(struct puff_state *s)
{
	int b;
	if (s->bitcnt == 0) {
		if (s->inpos >= s->inlen) {
			s->err = -1;	/* 入力不足 */
			return 0;
		}
		s->bitbuf = s->in[s->inpos++];
		s->bitcnt = 8;
	}
	b = s->bitbuf & 1;
	s->bitbuf >>= 1;
	s->bitcnt--;
	return b;
}

static unsigned int puff_getbits(struct puff_state *s, int need)
{
	unsigned int v = 0;
	int i;
	for (i = 0; i < need; i++)
		v |= (unsigned int)puff_getbit(s) << i;
	return v;
}

static int puff_flush_to(struct puff_state *s, unsigned long upto)
{
	while (s->flushed < upto && !s->err) {
		unsigned long idx = s->flushed % WINSIZE;
		unsigned long chunk = WINSIZE - idx;
		if (chunk > upto - s->flushed)
			chunk = upto - s->flushed;
		if (s->out && s->out(s->ctx, s->win + idx, chunk))
			s->err = -2;	/* 出力側エラー */
		s->flushed += chunk;
	}
	return s->err;
}

static void puff_putbyte(struct puff_state *s, unsigned char b)
{
	s->win[s->produced % WINSIZE] = b;
	s->produced++;
	/* 窓が一周して未フラッシュ分を潰す前に 4KB 単位で流す */
	if (s->produced - s->flushed >= WINSIZE - 4096)
		puff_flush_to(s, s->flushed + 4096);
}

struct puff_huff {
	short counts[16];
	short symbols[288 + 32];
};

static int puff_build(struct puff_huff *h, const unsigned char *lengths, int n)
{
	int len, sym, left = 1, offs[16];
	for (len = 0; len < 16; len++)
		h->counts[len] = 0;
	for (sym = 0; sym < n; sym++)
		h->counts[lengths[sym]]++;
	if (h->counts[0] == n)
		return 0;	/* 符号なし */
	/* 過剰/不足の検査(1つだけの符号は許す) */
	for (len = 1; len < 16; len++) {
		left <<= 1;
		left -= h->counts[len];
		if (left < 0)
			return -3;	/* 過剰な符号 */
	}
	offs[1] = 0;
	for (len = 1; len < 15; len++)
		offs[len + 1] = offs[len] + h->counts[len];
	for (sym = 0; sym < n; sym++)
		if (lengths[sym])
			h->symbols[offs[lengths[sym]]++] = (short)sym;
	return left > 0 ? -4 : 0;	/* 不完全な符号 */
}

static int puff_decode(struct puff_state *s, const struct puff_huff *h)
{
	int len, code = 0, first = 0, index = 0;
	for (len = 1; len < 16; len++) {
		code |= puff_getbit(s);
		if (s->err)
			return -1;
		if (code - h->counts[len] < first)
			return h->symbols[index + (code - first)];
		index += h->counts[len];
		first = (first + h->counts[len]) << 1;
		code <<= 1;
	}
	return -5;	/* 不正な符号 */
}

static const short LEXT[29] = {
	0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
	3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0,
};
static const short LBASE[29] = {
	3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
	35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258,
};
static const short DEXT[30] = {
	0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
	7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13,
};
static const short DBASE[30] = {
	1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
	257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193,
	12289, 16385, 24577,
};

static int puff_codes(struct puff_state *s, const struct puff_huff *lit,
		      const struct puff_huff *dist)
{
	int sym;
	for (;;) {
		sym = puff_decode(s, lit);
		if (s->err || sym < 0)
			return -6;
		if (sym < 256) {
			puff_putbyte(s, (unsigned char)sym);
			if (s->err)
				return s->err;
		} else if (sym == 256) {
			return 0;	/* ブロック終端 */
		} else {
			int len, distsym;
			unsigned int distance, i;
			sym -= 257;
			if (sym >= 29)
				return -6;
			len = LBASE[sym] + (int)puff_getbits(s, LEXT[sym]);
			distsym = puff_decode(s, dist);
			if (s->err || distsym < 0 || distsym >= 30)
				return -6;
			distance = DBASE[distsym] + puff_getbits(s, DEXT[distsym]);
			if (distance > s->produced)
				return -7;	/* 履歴より前を指す */
			for (i = 0; i < (unsigned int)len; i++) {
				unsigned char b =
					s->win[(s->produced - distance) % WINSIZE];
				puff_putbyte(s, b);
				if (s->err)
					return s->err;
			}
		}
	}
}

static int puff_block(struct puff_state *s)
{
	int last = puff_getbit(s);
	int type = (int)puff_getbits(s, 2);
	if (s->err)
		return -1;
	if (type == 0) {
		unsigned int len;
		/* バイト境界へ寄せて LEN/NLEN */
		s->bitcnt = 0;
		if (s->inpos + 4 > s->inlen)
			return -1;
		len = s->in[s->inpos] | ((unsigned int)s->in[s->inpos + 1] << 8);
		s->inpos += 4;
		if (s->inpos + len > s->inlen)
			return -1;
		while (len--) {
			puff_putbyte(s, s->in[s->inpos++]);
			if (s->err)
				return s->err;
		}
	} else if (type == 1 || type == 2) {
		struct puff_huff lit, dist;
		unsigned char lengths[288 + 32];
		int i, r;
		if (type == 1) {
			for (i = 0; i < 144; i++) lengths[i] = 8;
			for (; i < 256; i++) lengths[i] = 9;
			for (; i < 280; i++) lengths[i] = 7;
			for (; i < 288; i++) lengths[i] = 8;
			r = puff_build(&lit, lengths, 288);
			if (r)
				return r;
			for (i = 0; i < 32; i++) lengths[i] = 5;	/* 固定距離符号は32符号で完全(30/31は不使用) */
			r = puff_build(&dist, lengths, 32);
			if (r)
				return r;
		} else {
			static const unsigned char order[19] = {
				16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12,
				3, 13, 2, 14, 1, 15,
			};
			struct puff_huff cl;
			unsigned char clen[19];
			int nlit = (int)puff_getbits(s, 5) + 257;
			int ndist = (int)puff_getbits(s, 5) + 1;
			int ncode = (int)puff_getbits(s, 4) + 4;
			if (s->err || nlit > 288 || ndist > 32)
				return -8;
			for (i = 0; i < 19; i++)
				clen[i] = 0;
			for (i = 0; i < ncode; i++)
				clen[order[i]] = (unsigned char)puff_getbits(s, 3);
			r = puff_build(&cl, clen, 19);
			if (r)
				return r;
			for (i = 0; i < nlit + ndist;) {
				int sym = puff_decode(s, &cl);
				if (s->err || sym < 0)
					return -8;
				if (sym < 16) {
					lengths[i++] = (unsigned char)sym;
				} else if (sym == 16) {
					unsigned char prev;
					int rep;
					if (i == 0)
						return -8;
					prev = lengths[i - 1];
					rep = 3 + (int)puff_getbits(s, 2);
					while (rep-- && i < nlit + ndist)
						lengths[i++] = prev;
				} else if (sym == 17) {
					int rep = 3 + (int)puff_getbits(s, 3);
					while (rep-- && i < nlit + ndist)
						lengths[i++] = 0;
				} else {
					int rep = 11 + (int)puff_getbits(s, 7);
					while (rep-- && i < nlit + ndist)
						lengths[i++] = 0;
				}
			}
			if (i != nlit + ndist)
				return -8;
			r = puff_build(&lit, lengths, nlit);
			if (r)
				return r;
			r = puff_build(&dist, lengths + nlit, ndist);
			if (r)
				return r;
		}
		r = puff_codes(s, &lit, &dist);
		if (r)
			return r;
	} else {
		return -9;	/* 予約タイプ */
	}
	return last ? 1 : 0;
}

int puff_inflate(const unsigned char *in, unsigned long inlen,
		 puff_out_fn out, void *ctx, unsigned long *produced)
{
	static struct puff_state s;	/* 再入しない前提(ローダ/init 専用) */
	int r;
	s.in = in; s.inlen = inlen; s.inpos = 0;
	s.bitbuf = 0; s.bitcnt = 0;
	s.out = out; s.ctx = ctx;
	s.produced = 0; s.flushed = 0; s.err = 0;
	for (;;) {
		r = puff_block(&s);
		if (r < 0)
			return r;
		if (r == 1)
			break;
	}
	if (puff_flush_to(&s, s.produced))
		return s.err;
	if (produced)
		*produced = s.produced;
	return 0;
}

int puff_gunzip(const unsigned char *in, unsigned long inlen,
		puff_out_fn out, void *ctx, unsigned long *produced)
{
	unsigned long pos = 10;
	unsigned int flg;
	if (inlen < 18 || in[0] != 0x1f || in[1] != 0x8b || in[2] != 8)
		return -10;
	flg = in[3];
	if (flg & 4) {	/* FEXTRA */
		unsigned int xlen;
		if (pos + 2 > inlen)
			return -10;
		xlen = in[pos] | ((unsigned int)in[pos + 1] << 8);
		pos += 2 + xlen;
	}
	if (flg & 8) {	/* FNAME(NUL 終端を読み飛ばす) */
		while (pos < inlen && in[pos])
			pos++;
		pos++;
	}
	if (flg & 16) {	/* FCOMMENT */
		while (pos < inlen && in[pos])
			pos++;
		pos++;
	}
	if (flg & 2)	/* FHCRC */
		pos += 2;
	if (pos > inlen)
		return -10;
	return puff_inflate(in + pos, inlen - pos, out, ctx, produced);
}
