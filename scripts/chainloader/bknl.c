/* BKNL 起動(設計 §3.2 の保険経路。IP Reset 押下での救援起動にも使う、docs/claude/2026-12-18-bknl-rescue-replacement-plan.md)。
 *
 * 主経路(/boot・ネット取得)が失敗したら、SPI の BKNL スロット
 * (0x380000)にある公式カーネルセグメントを読み、4段目ブートと同じ
 * 手順(ヘッダ復号→CRC 照合→本体復号→gunzip)で物理 0x10000000 へ
 * 展開する。ジャンプ自体は main.c の xcl_jump_kernel が Sony 方式の
 * argv(root=/dev/sda2 rw ethaddr=… rd_start=0x81400000 rd_size=…)で
 * 行う。公式カーネルが上がれば RFS スロットの自前 miniroot が
 * バンク処理とロールバック/インストーラ再実行を担う。
 */
#include "soc.h"
#include "blowfish.h"
#include "puff.h"
#include "crc32.h"

#define K1(x)		(((u32)(x) & 0x1fffffffu) | 0xa0000000u)
#define BKNL_SPI_OFF	0x380000u
#define SLOT_MAX	0x280000u
#define BODY_BUF_PHYS	0x1e500000u	/* 格納形ボディの一時置き(約2.6MB) */
#define KERN_PHYS	0x10000000u

int xcl_spi_read(u32 off, u32 len, u32 dst_phys);
void xcl_jump_kernel(int sony_argv, u32 rd_size);

static struct nasne_bf bf;
static u32 out_pos;

static int bknl_out(void *ctx, const unsigned char *data, unsigned long len)
{
	u8 *dst = (u8 *)K1(KERN_PHYS) + out_pos;
	unsigned long i;
	(void)ctx;
	if (out_pos + len > 0x800000u)
		return -1;
	for (i = 0; i < len; i++)
		dst[i] = data[i];
	out_pos += (u32)len;
	return 0;
}

static u32 be32(const u8 *p)
{
	return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}

/* 成功したら戻らない(ジャンプする)。失敗で -1 */
int xcl_bknl_boot(u32 rd_size)
{
	u8 *hdr = (u8 *)K1(BODY_BUF_PHYS);
	u32 size, stored_crc, calc;
	unsigned long produced = 0;
	int r;

	if (xcl_spi_read(BKNL_SPI_OFF, 64, BODY_BUF_PHYS) != 0)
		return -1;
	nasne_bf_init(&bf);
	nasne_bf_chain_decrypt(&bf, hdr, 64);
	if (hdr[0] != 'B' || hdr[1] != 'K' || hdr[2] != 'N' || hdr[3] != 'L')
		return -1;
	size = be32(hdr + 4);
	if (size < 64 || size > SLOT_MAX)
		return -1;
	if (hdr[14] != 1 || hdr[13] != 0x10)
		return -1;	/* 暗号化+gzip 形式のはず */
	stored_crc = be32(hdr + 60);
	/* 本体を読み、CRC を照合する(範囲は「CRCゼロの平文ヘッダ‖格納形本体」) */
	if (xcl_spi_read(BKNL_SPI_OFF + 64, size - 64, BODY_BUF_PHYS + 64) != 0)
		return -1;
	{
		u8 zeroed[64];
		int i;
		for (i = 0; i < 64; i++)
			zeroed[i] = hdr[i];
		zeroed[60] = zeroed[61] = zeroed[62] = zeroed[63] = 0;
		calc = nasne_crc32(0, zeroed, 64);
		calc = nasne_crc32(calc, (const u8 *)K1(BODY_BUF_PHYS + 64),
				   size - 64);
	}
	if (calc != stored_crc)
		return -1;
	/* 本体を復号して gunzip(末尾の8バイト未満は切り捨て。ローダ仕様と同じ) */
	nasne_bf_chain_decrypt(&bf, (u8 *)K1(BODY_BUF_PHYS + 64),
			       (size - 64) & ~7u);
	out_pos = 0;
	r = puff_gunzip((const u8 *)K1(BODY_BUF_PHYS + 64), size - 64,
			bknl_out, 0, &produced);
	if (r != 0 || produced == 0)
		return -1;
	/* BKNL は 6.12 の救援カーネル(組込み initramfs で完結)。公式 2.6.29 のままの個体向けには XCL_BKNL_IS_RESCUE を 0 にする */
	xcl_jump_kernel(XCL_BKNL_IS_RESCUE ? 0 : 1, rd_size);
	return -1;	/* ここには来ない */
}
