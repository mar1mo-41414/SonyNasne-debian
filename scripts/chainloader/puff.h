/* DEFLATE(RFC 1951)展開。gzip ラッパ(RFC 1952)のヘッダ読み飛ばし付き。
 *
 * 出力はコールバック経由(メモリ展開にも、ファイルへのストリーミングにも
 * 使える)。履歴窓(32KB)は内部に保持し、距離参照は窓から解決する。
 * gzip のトレーラ(CRC/ISIZE)は検証しない(4段目ブートと同じ寛容さ。
 * 完全性は呼び出し側が SHA-256 等で別に担保する)。
 */
#ifndef NASNE_PUFF_H
#define NASNE_PUFF_H

typedef int (*puff_out_fn)(void *ctx, const unsigned char *data,
			   unsigned long len);

/* 生 deflate を展開する。成功で 0、失敗で負値。produced に総出力長。 */
int puff_inflate(const unsigned char *in, unsigned long inlen,
		 puff_out_fn out, void *ctx, unsigned long *produced);

/* gzip 形式(ヘッダを読み飛ばし、deflate 本体を展開)。同上。 */
int puff_gunzip(const unsigned char *in, unsigned long inlen,
		puff_out_fn out, void *ctx, unsigned long *produced);

#endif
