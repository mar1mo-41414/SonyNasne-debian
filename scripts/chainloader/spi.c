/* SPI フラッシュ読み出し(BKNL フォールバック用)。
 * コントローラの扱いは newkernel/overlay/drivers/spi/spi-xcode.c と同じ:
 *  - INTERLOCK2 のミューテックス(ID4=11)を取る
 *  - PADU_CTRL の FLASH 選択ビットを BOARD_ID の bit0 に合わせる
 *  - 転送は最大4バイト単位、CFG にサイズと CAP_EDGE と HOLD を設定し
 *    WDAT へ書いて STATUS の BUSY が落ちるのを待つ
 * 読み出しコマンドは SPI NOR の READ(0x03)+24bit アドレス。
 */
#include "soc.h"

#define K1(x)		(((u32)(x) & 0x1fffffffu) | 0xa0000000u)

#define SOC_INTERLOCK2		0x0448
#define  SPI_MUTEX_ID		11
#define SOC_BOARD_ID		0x0478
#define SOC_PADU_CTRL		0x04a8
#define  PADU_FLASH_MASK	0x00000100u
#define SOC_PPC_CLOCK_CTRL	0x10a0
#define SOC_PPC_SFT_RSTN	0x10a4
#define  CCSPI_SFT_RSTN		0x00000002u
#define SOC_SPI_CFG		0x10ac
#define  CFG_HOLD		0x00000001u
#define  CFG_CAP_EDGE		0x00000008u
#define  CFG_RATE_MASK		0x00000030u
#define SOC_SPI_WDAT		0x10b0
#define SOC_SPI_RDAT		0x10b4
#define SOC_SPI_STATUS		0x10b8
#define  SPI_BUSY		0x00000001u

static int spi_ready;

static int spi_get_bus(void)
{
	int tries = 0;
	u32 reg, want;
	while (tries++ < 10000) {
		xc_wr(SPI_MUTEX_ID << 16, SOC_INTERLOCK2);
		if (((xc_rd(SOC_INTERLOCK2) >> 16) & 0xf) == SPI_MUTEX_ID)
			break;
		xcl_udelay(100);
	}
	if (tries >= 10000)
		return -1;
	reg = xc_rd(SOC_PADU_CTRL);
	want = xc_rd(SOC_BOARD_ID) & 1;
	if (want != ((reg & PADU_FLASH_MASK) >> 8))
		xc_wr(want ? (reg | PADU_FLASH_MASK) : (reg & ~PADU_FLASH_MASK),
		      SOC_PADU_CTRL);
	return 0;
}

static void spi_put_bus(void)
{
	if (((xc_rd(SOC_INTERLOCK2) >> 16) & 0xf) == SPI_MUTEX_ID)
		xc_wr(SPI_MUTEX_ID << 16, SOC_INTERLOCK2);
	(void)xc_rd(SOC_INTERLOCK2);
}

/* 1〜4バイトの転送。hold=1 なら CS を保持したまま終える */
static int spi_chunk(const u8 *tx, u8 *rx, u32 n, int hold)
{
	u32 wdat = 0, rdat;
	u32 i;
	long guard = 100000;
	if (tx)
		for (i = 0; i < n; i++)
			wdat |= (u32)tx[i] << ((3 - i) * 8);
	xc_wr(((n - 1) << 1) | CFG_CAP_EDGE | (hold ? CFG_HOLD : 0), SOC_SPI_CFG);
	xc_wr(wdat, SOC_SPI_WDAT);
	while ((xc_rd(SOC_SPI_STATUS) & SPI_BUSY) && --guard)
		;
	if (!guard)
		return -1;
	if (rx) {
		rdat = xc_rd(SOC_SPI_RDAT);
		for (i = 0; i < n; i++)
			rx[i] = (u8)(rdat >> ((n - 1 - i) * 8));
	}
	return 0;
}

int xcl_spi_init(void)
{
	if (spi_ready)
		return 0;
	/* PPC リセット解除と SPI ブロックのリセット(spi-xcode.c の probe と同じ) */
	xc_wr(xc_rd(XC_CG_RESET_REG) & ~0x200u, XC_CG_RESET_REG);	/* PPC_RESET */
	xc_wr(0x3c, SOC_PPC_CLOCK_CTRL);
	xc_wr(xc_rd(SOC_PPC_SFT_RSTN) & ~CCSPI_SFT_RSTN, SOC_PPC_SFT_RSTN);
	xc_wr(xc_rd(SOC_PPC_SFT_RSTN) | CCSPI_SFT_RSTN, SOC_PPC_SFT_RSTN);
	xc_wr(xc_rd(SOC_SPI_CFG) & ~CFG_RATE_MASK, SOC_SPI_CFG);	/* 27MHz/4 */
	spi_ready = 1;
	return 0;
}

/* SPI フラッシュの off から len バイトを物理 dst へ読む。成功 0 */
int xcl_spi_read(u32 off, u32 len, u32 dst_phys)
{
	u8 *dst = (u8 *)K1(dst_phys);
	u8 cmd[4];
	u32 done = 0;
	if (xcl_spi_init() != 0)
		return -1;
	if (spi_get_bus() != 0)
		return -1;
	cmd[0] = 0x03;
	cmd[1] = (off >> 16) & 0xff;
	cmd[2] = (off >> 8) & 0xff;
	cmd[3] = off & 0xff;
	if (spi_chunk(cmd, 0, 4, 1) != 0)
		goto ng;
	while (done < len) {
		u32 n = len - done;
		u8 tmp[4];
		int last;
		if (n > 4)
			n = 4;
		last = (done + n >= len);
		if (spi_chunk(0, tmp, n, !last) != 0)
			goto ng;
		{
			u32 i;
			for (i = 0; i < n; i++)
				dst[done + i] = tmp[i];
		}
		done += n;
	}
	spi_put_bus();
	return 0;
ng:
	spi_put_bus();
	return -1;
}
