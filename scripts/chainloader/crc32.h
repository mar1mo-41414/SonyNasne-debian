/* 標準 CRC-32(zlib 互換、セグメントヘッダの照合用) */
#ifndef NASNE_CRC32_H
#define NASNE_CRC32_H

typedef unsigned int crc32_u32;
/* crc は前回値(初期 0)を渡す zlib 方式 */
crc32_u32 nasne_crc32(crc32_u32 crc, const unsigned char *data,
		      unsigned long len);

#endif
