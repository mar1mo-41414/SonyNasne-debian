/* CRC-32(反射型、poly 0xEDB88320)。表は初回に生成する。 */
#include "crc32.h"

static crc32_u32 table[256];
static int table_ready;

crc32_u32 nasne_crc32(crc32_u32 crc, const unsigned char *data,
		      unsigned long len)
{
	unsigned long i;
	if (!table_ready) {
		crc32_u32 n;
		int k;
		for (n = 0; n < 256; n++) {
			crc32_u32 c = n;
			for (k = 0; k < 8; k++)
				c = (c & 1) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
			table[n] = c;
		}
		table_ready = 1;
	}
	crc = ~crc;
	for (i = 0; i < len; i++)
		crc = table[(crc ^ data[i]) & 0xff] ^ (crc >> 8);
	return ~crc;
}
