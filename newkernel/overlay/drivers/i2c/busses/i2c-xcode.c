// SPDX-License-Identifier: GPL-2.0
/*
 * ViXS XCode 4210(Sony nasne)のハードウェア I2C マスタ(ブロック0/1)。
 *
 * MCU(電源・LED・ウォッチドッグ)はブロック0の 8ビットアドレス 0x20(7ビット 0x10)にいる。
 * レジスタ手順は、SIE 公開のメディアエンジンドライバ(drv/i2c.c の i2c_submit_command)と、ベンダーの reset.c
 * (MCU へ直接再起動コマンドを書いている)に基づく。
 *   - ARC ファームと共有するハードウェア・ミューテックス MIPS_INTERLOCK1(ID4)を取ってから触る
 *   - GPIO_I_CTRL のビット(29-ブロック)を落として I2C マスタモードにする
 *   - 速度: CONFIG のクロック分周 = 27MHz/(4*分周)。MCU は低速(10kHz = 分周 675)が前提。
 *     以前 100kHz(分周 67)で直叩きしたら MCU 側の I2C が固まった(電源サイクルが必要になった)ので、既定は 10kHz。
 *
 * 2026-12-22: ハードウェア・ミューテックスの排他を直した(Issue #30 の報告とパッチ案に基づく)。
 *   - xcode4drv(XC_SOC_BUILD)も ID4 に 9 を使うので、同じ ID だと、相手が掴んでいても「自分が取れた」と誤判定していた。
 *     ID を 0xB に分けた(ARC ファームは 0x2、xcode4drv は 0x9 / 0xA)。
 *   - 取れないあいだは割り込みを有効にして待ち(trylock)、取れたときだけ割り込み禁止で短く(通常 約6.5ms)完走させて即解放する。
 *     xcode4drv は非同期完了までミューテックスを持ち続け、新規投入は割り込み禁止下で無限に待つので、
 *     ロックを持ったままスリープすると 1 CPU では双方向のデッドロックになる(単一 CPU 前提)。
 *   - 自ブロックの残留ラッチを送信前に W1C で消す。
 *   MCU の再起動指令([0x04,0x02])が、二重利用モードの再起動のあと取りこぼされる不具合(不応答)の対策。
 *   実機での実測: 修正前は 4 回中 2 回、最初の指令が無視された(+8〜11 秒遅れ)。修正後は 7 回すべて初回で効いた。
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/i2c.h>
#include <linux/delay.h>
#include <linux/of.h>
#include <linux/jiffies.h>
#include <asm/mach-xcode/xcode-soc.h>

#define SOC_CG_RESET_REG	0x0000
#define  PPC_RESET		0x00000200
#define SOC_INTERLOCK1		0x0444
#define  ID4_SHIFT		16
#define  DRV_ID			0xB	/* xcode4drv(XC_SOC_BUILD=9) と衝突しない空き ID4 */
#define SOC_PPC_CLOCK_CTRL	0x10a0
#define SOC_PPC_INT_STATUS	0x1094
#define SOC_PPC_MIPS_INT_MASK	0x109c
#define SOC_GPIO_I_CTRL		0xfc8c

#define CMD_ERROR		0x80000000
#define CMD_START		0x00000100
#define CMD_STOP		0x00000200
#define CMD_WRITE		0x00001000

struct xi2c {
	struct i2c_adapter adap;
	int block;
	unsigned int off_config, off_load, off_read, off_cmd;
	u32 m_done, m_arb, m_busy;
	u32 period, timeout;
};

static bool xi2c_trylock_hw(void)
{
	if (((xcode_soc_read(SOC_INTERLOCK1) >> ID4_SHIFT) & 0xf) != 0)
		return false;
	xcode_soc_write(SOC_INTERLOCK1, (DRV_ID & 0xf) << ID4_SHIFT);
	return ((xcode_soc_read(SOC_INTERLOCK1) >> ID4_SHIFT) & 0xf) == DRV_ID;
}

static void xi2c_unlock_hw(void)
{
	if (((xcode_soc_read(SOC_INTERLOCK1) >> ID4_SHIFT) & 0xf) == DRV_ID) {
		xcode_soc_write(SOC_INTERLOCK1, (DRV_ID & 0xf) << ID4_SHIFT);
		(void)xcode_soc_read(SOC_INTERLOCK1);
	}
}

static int xi2c_msg_atomic(struct xi2c *x, struct i2c_msg *m)
{
	bool wr = !(m->flags & I2C_M_RD);
	u32 owned = x->m_done | x->m_arb | x->m_busy;
	u32 st = 0, cmd;
	int i, k, err, poll;

	if (m->len < 1 || m->len > 60)
		return -EINVAL;

	/* I2C マスタモードにする(GPIO_I_CTRL のビット(29-ブロック)を落とす) */
	if (xcode_soc_read(SOC_GPIO_I_CTRL) & (1u << (29 - x->block)))
		xcode_soc_rmw(SOC_GPIO_I_CTRL, 1u << (29 - x->block), 0);

	if (wr) {
		for (i = 0; i < m->len; i += 4) {
			u32 w = 0;

			for (k = 0; k < 4 && i + k < m->len; k++)
				w |= (u32)m->buf[i + k] << (8 * k);
			xcode_soc_write(x->off_load, w);
		}
	}
	/* 前回転送の残留ラッチを自ブロック分だけ事前クリアし、誤完了判定を防ぐ。 */
	xcode_soc_write(SOC_PPC_INT_STATUS, owned);
	xcode_soc_write(x->off_config, (x->timeout << 16) | x->period);
	cmd = ((u32)m->addr << 16) | (wr ? CMD_WRITE : 0) | CMD_START | CMD_STOP | m->len;
	xcode_soc_write(x->off_cmd, cmd);

	/* ロック保持中にスリープすると 1 CPU 環境で xcode4drv の HW_MUTEX 待ちとデッドロックするため、
	 * 割り込み禁止下でも動作する udelay ポーリングで最大 100ms 以内に完走させる(通常 6B 読出は約 6.5ms)。 */
	err = -ETIMEDOUT;
	for (poll = 0; poll < 1000; poll++) {
		st = xcode_soc_read(SOC_PPC_INT_STATUS);
		if (st & (x->m_arb | x->m_busy)) {
			err = -EIO;
			break;
		}
		if (st & x->m_done) {
			err = (xcode_soc_read(x->off_cmd) & CMD_ERROR) ? -ENXIO : 0;
			break;
		}
		udelay(100);
	}
	xcode_soc_write(SOC_PPC_INT_STATUS, st & owned);	/* 自ブロックの観測済みラッチだけ W1C */

	if (!wr && !err) {
		for (i = 0; i < m->len; i += 4) {
			u32 w = xcode_soc_read(x->off_read);

			for (k = 0; k < 4 && i + k < m->len; k++)
				m->buf[i + k] = w >> (8 * k);
		}
	}
	return err;
}

static int xi2c_xfer(struct i2c_adapter *adap, struct i2c_msg *msgs, int num)
{
	struct xi2c *x = i2c_get_adapdata(adap);
	u32 owned = x->m_done | x->m_arb | x->m_busy;
	u32 saved;
	unsigned long flags;
	bool locked = false;
	int i, tries, err = 0;

	/* xcode4drv は非同期完了まで INTERLOCK1=9 を保持し、新規投入は割り込み禁止下で無限スピンする。
	 * 双方向デッドロックを避けるため、待ち中は割り込みを有効に保ち、trylock 成功時のみ割り込み禁止で完走させる。 */
	for (tries = 0; tries < 200; tries++) {
		local_irq_save(flags);
		if (xi2c_trylock_hw()) {
			locked = true;
			break;
		}
		local_irq_restore(flags);
		if (irqs_disabled())
			udelay(1000);
		else
			usleep_range(500, 1000);
	}
	if (!locked)
		return -EBUSY;

	/* 自ブロックの完了・仲裁失敗・BUSY だけを退避し、他の割り込みはそのままにする。 */
	saved = xcode_soc_read(SOC_PPC_MIPS_INT_MASK) & owned;
	xcode_soc_rmw(SOC_PPC_MIPS_INT_MASK, owned, 0);
	for (i = 0; i < num && !err; i++)
		err = xi2c_msg_atomic(x, &msgs[i]);
	xcode_soc_rmw(SOC_PPC_MIPS_INT_MASK, owned, saved);
	xi2c_unlock_hw();
	local_irq_restore(flags);
	return err ? err : num;
}

static u32 xi2c_func(struct i2c_adapter *adap)
{
	return I2C_FUNC_I2C;
}

static const struct i2c_algorithm xi2c_algo = {
	.master_xfer	= xi2c_xfer,
	.functionality	= xi2c_func,
};

static int xi2c_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct xi2c *x;
	u32 block = 0, freq = 10000;

	x = devm_kzalloc(dev, sizeof(*x), GFP_KERNEL);
	if (!x)
		return -ENOMEM;
	of_property_read_u32(dev->of_node, "vixs,block", &block);
	of_property_read_u32(dev->of_node, "clock-frequency", &freq);
	x->block = block;
	if (block == 0) {
		x->off_config = 0x1000; x->off_load = 0x1004; x->off_read = 0x1008; x->off_cmd = 0x100c;
		x->m_done = 0x00000040; x->m_arb = 0x00100000; x->m_busy = 0x00200000;
	} else {
		x->off_config = 0x1010; x->off_load = 0x1014; x->off_read = 0x1018; x->off_cmd = 0x101c;
		x->m_done = 0x00000080; x->m_arb = 0x02000000; x->m_busy = 0x04000000;
	}
	x->period = 27000000 / (4 * freq);
	x->timeout = 0x0d2f;

	/*
	 * ドライバの i2c_init は PPC のリセット解除とクロック設定(PPC_CLOCK_CTRL=0x3c)をするが、ここでは触らない。
	 * この機体では I2C ブロックはすでに動いており、PPC 側を勝手に動かすと(新カーネルでは)ユーザー空間が
	 * でたらめに落ちる現象と時期が重なったため。必要になったら dt の属性で有効にする。
	 */
	if (of_property_read_bool(dev->of_node, "vixs,init-ppc")) {
		xcode_soc_rmw(SOC_CG_RESET_REG, PPC_RESET, 0);
		xcode_soc_write(SOC_PPC_CLOCK_CTRL, 0x3c);
		udelay(100);
	}

	x->adap.owner = THIS_MODULE;
	x->adap.algo = &xi2c_algo;
	x->adap.dev.parent = dev;
	x->adap.dev.of_node = dev->of_node;
	x->adap.nr = block;
	snprintf(x->adap.name, sizeof(x->adap.name), "xcode-i2c%u", block);
	i2c_set_adapdata(&x->adap, x);
	return i2c_add_numbered_adapter(&x->adap);
}

static const struct of_device_id xi2c_of_match[] = {
	{ .compatible = "vixs,xcode-i2c" },
	{ }
};
MODULE_DEVICE_TABLE(of, xi2c_of_match);

static struct platform_driver xi2c_driver = {
	.probe = xi2c_probe,
	.driver = {
		.name = "xcode-i2c",
		.of_match_table = xi2c_of_match,
	},
};
module_platform_driver(xi2c_driver);

MODULE_DESCRIPTION("ViXS XCode 4210 I2C master");
MODULE_LICENSE("GPL");
