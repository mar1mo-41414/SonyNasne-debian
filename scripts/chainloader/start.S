/* チェーンローダーの入口。
 * 入り方は 2 通り: ①4 段目ブート(cold)が KSEG1 の 0xB0040000 へ jalr(a0=argc、a1=argv、a2=envp、a3=prom、0xBFFF2820 に 0x55aabeef)
 *                  ②開発の kexec(6.12 の kexec)が KSEG0 の 0x90040000 付近へ飛ぶ
 *
 * フェーズ1 の変更: リンクアドレスを物理 0x1e040000(KSEG0 0x9e040000)に移し、
 * 入口でまず「自分のイメージを実行位置から 0x1e040000 へ複写して飛び直す」
 * プロローグを置いた。カーネルを物理 0x10000000 へ置くと元の配置場所
 * (0x10040000〜)が上書きされるため、その前に退避する必要がある。
 * プロローグは bal で自分の実行アドレスを求めるだけで、絶対参照を持たない。
 */
/* LED 計装(段階の点灯を、カメラで読める長さ保持する固定回数スピン)。着地問題の診断用で、解決後は不要。
 * 5 か所で約 2 分かかり、電源投入から IP Reset 判定までを長くしていた(2026-12-18)。診断で使うときだけ 1 にする */
#ifndef XCL_INSTR_DWELL
#define XCL_INSTR_DWELL 0
#endif
#define zero $0
#define a0 $4
#define a1 $5
#define a2 $6
#define a3 $7
#define t0 $8
#define t1 $9
#define t2 $10
#define t3 $11
#define s0 $16
#define s1 $17
#define s2 $18
#define s3 $19
#define t9 $25
#define sp $29
	.set	noreorder
	.set	noat
	.section .text.start, "ax"
	.globl	_start
_start:
	/* 割り込みを止める(IE=0) */
	mfc0	t0, $12
	li	t1, ~1
	and	t0, t0, t1
	mtc0	t0, $12
	ehb

	/* 段階1(計装): 入口到達。GPIO port10 を生 MMIO で A 点灯・B 消灯。
	 * ここではまだ C の仕組み(xcl_led)が使えないため直接書く。
	 * EN=0xBFFFFC68 / OUT=0xBFFFFC64、LED_A=0x100 / LED_B=0x200。
	 * t0-t2 はこの後の bal 段が全て再設定するので壊してよい。
	 * a0-a3 には触らない */
	li	t0, 0xbffffc68		/* XC_GPIO_PORT10_EN */
	lw	t1, 0(t0)
	ori	t1, t1, 0x0300
	sw	t1, 0(t0)
	li	t0, 0xbffffc64		/* XC_GPIO_PORT10_OUT */
	lw	t1, 0(t0)
	li	t2, 0xfffffcff		/* ~(LED_A|LED_B) */
	and	t1, t1, t2
	ori	t1, t1, 0x0100		/* LED_A のみ点灯 */
	sw	t1, 0(t0)
	sync

	/* CP1(計装2): 段階1の A 点灯をカメラで読める長さ保持する */
#if XCL_INSTR_DWELL
	/* 固定回数スピン (CP0 Count にも C の機構にも依存しないドウェル) */
	li	t0, 0x08000000
9:	addiu	t0, t0, -1
	bnez	t0, 9b
	nop
#endif

	/* 自分の実行アドレスを得る(bal の戻り = 次の命令の実行時アドレス) */
	bal	1f
	nop
1:
	move	t0, $31			/* t0 = ラベル1の実行時アドレス */
	/* イメージ先頭までの距離 (ラベル1 - _start) は手書き定数にせず、
	 * シンボル差でアセンブラに計算させる。プロローグへ計装等を挿入
	 * してもずれない (旧: -8 の手書きのままで計装挿入後に +0x58 ずれた) */
	addiu	t0, t0, (_start - 1b)	/* t0 = 自分のイメージ先頭の実行時アドレス */
	la	t1, __image_start	/* リンク時の先頭(複写先 KSEG0) */
	la	t2, __image_end
	subu	t3, t2, t1		/* イメージのバイト数 */
	li	t2, 0xbe040000		/* 複写先(KSEG1 の物理 0x1e040000) */
	move	t1, t0			/* 複写元 */
2:					/* ワード単位コピー(サイズは4の倍数前提) */
	lw	t0, 0(t1)
	sw	t0, 0(t2)
	addiu	t1, t1, 4
	addiu	t2, t2, 4
	addiu	t3, t3, -4
	bgtz	t3, 2b
	nop
	sync
	/* 複写先の _start_main へ飛ぶ(リンクアドレス = 複写先アドレス) */
	la	t9, _start_main
	jr	t9
	nop

	.globl	_start_main
_start_main:
	/* 段階2(計装): 自己複写完了、複写先で実行中。A 消灯・B 点灯。
	 * EN の A|B ビットは段階1で設定済み(同一ブート内)。t0-t2 は
	 * 直後のキャッシュ掃除が再設定する。a0-a3 には触らない */
	li	t0, 0xbffffc64		/* XC_GPIO_PORT10_OUT */
	lw	t1, 0(t0)
	li	t2, 0xfffffcff
	and	t1, t1, t2
	ori	t1, t1, 0x0200		/* LED_B のみ点灯 */
	sw	t1, 0(t0)
	sync

	/* CP2(計装2): 段階2の B 点灯を保持する */
#if XCL_INSTR_DWELL
	/* 固定回数スピン (CP0 Count にも C の機構にも依存しないドウェル) */
	li	t0, 0x08000000
9:	addiu	t0, t0, -1
	bnez	t0, 9b
	nop
#endif

	move	s0, a0
	move	s1, a1
	move	s2, a2
	move	s3, a3

	/* キャッシュの掃除(74Kc: 64KB・4-way・ライン 32B。index 操作) */
	li	t0, 0x80000000
	li	t1, 0x80010000
1:	cache	0x01, 0(t0)		/* Index_Writeback_Inv_D */
	cache	0x00, 0(t0)		/* Index_Invalidate_I */
	addiu	t0, t0, 32
	bne	t0, t1, 1b
	nop
	sync

	/* CP3(計装2): キャッシュ掃除#1 を通過。A+B 点灯 (生 MMIO・遅延なし) */
	li	t0, 0xbffffc64		/* XC_GPIO_PORT10_OUT */
	lw	t1, 0(t0)
	li	t2, 0xfffffcff
	and	t1, t1, t2
	ori	t1, t1, 0x0300
	sw	t1, 0(t0)
	sync
#if XCL_INSTR_DWELL
	/* 固定回数スピン (CP0 Count にも C の機構にも依存しないドウェル) */
	li	t0, 0x08000000
9:	addiu	t0, t0, -1
	bnez	t0, 9b
	nop
#endif

	/* PFB(先読みバッファ)の全無効化(PROC5_PFB_INVALID_ALL = 0xBFFFB5B0) */
	li	t0, 0xbfffb5b0
	li	t1, 0x10052006
	sw	t1, 0(t0)
	lw	t1, 0(t0)
	sync

	/* CP4(計装2): PFB 無効化+読み戻しを通過。A のみ点灯 (生 MMIO・遅延なし) */
	li	t0, 0xbffffc64		/* XC_GPIO_PORT10_OUT */
	lw	t1, 0(t0)
	li	t2, 0xfffffcff
	and	t1, t1, t2
	ori	t1, t1, 0x0100
	sw	t1, 0(t0)
	sync
#if XCL_INSTR_DWELL
	/* 固定回数スピン (CP0 Count にも C の機構にも依存しないドウェル) */
	li	t0, 0x08000000
9:	addiu	t0, t0, -1
	bnez	t0, 9b
	nop
#endif

	/* スタック: 物理 0x1f000000 の直前(KSEG0) */
	lui	sp, 0x9f00
	addiu	sp, sp, -32

	/* BSS クリア */
	la	t0, __bss_start
	la	t1, __bss_end
2:	beq	t0, t1, 3f
	nop
	sw	zero, 0(t0)
	b	2b
	addiu	t0, t0, 4
3:
	/* BSS のゼロ書き込み(KSEG0、キャッシュ上で dirty)を押し出す */
	li	t0, 0x80000000
	li	t1, 0x80010000
5:	cache	0x01, 0(t0)
	addiu	t0, t0, 32
	bne	t0, t1, 5b
	nop
	sync

	/* CP5(計装2): スタック設定・BSS クリア・掃除#2 を通過。B のみ点灯 (生 MMIO・遅延なし) */
	li	t0, 0xbffffc64		/* XC_GPIO_PORT10_OUT */
	lw	t1, 0(t0)
	li	t2, 0xfffffcff
	and	t1, t1, t2
	ori	t1, t1, 0x0200
	sw	t1, 0(t0)
	sync
#if XCL_INSTR_DWELL
	/* 固定回数スピン (CP0 Count にも C の機構にも依存しないドウェル) */
	li	t0, 0x08000000
9:	addiu	t0, t0, -1
	bnez	t0, 9b
	nop
#endif
	move	a0, s0
	move	a1, s1
	move	a2, s2
	move	a3, s3
	la	t9, main
	jalr	t9
	nop
4:	b	4b
	nop

/* カーネルへのジャンプ(main.c の xcl_jump_kernel から呼ばれる。戻らない)。
 * 引数: a0=argc、a1=argv、a2=envp、a3=prom。そのままカーネルへ引き継ぎ、
 * 0xBFFF2820 へ 0x55aabeef を書いて、物理 0x10040000(KSEG1)へ飛ぶ。
 * 飛ぶ前にキャッシュを掃除する(D は writeback+invalidate、I は invalidate、
 * PFB も無効化)。 */
	.globl	xcl_launch
xcl_launch:
	/* 割り込みを止める */
	mfc0	t0, $12
	li	t1, ~1
	and	t0, t0, t1
	mtc0	t0, $12
	ehb
	/* キャッシュ掃除 */
	li	t0, 0x80000000
	li	t1, 0x80010000
1:	cache	0x01, 0(t0)
	cache	0x00, 0(t0)
	addiu	t0, t0, 32
	bne	t0, t1, 1b
	nop
	sync
	li	t0, 0xbfffb5b0
	li	t1, 0x10052006
	sw	t1, 0(t0)
	lw	t1, 0(t0)
	sync
	/* 4 段目の印 */
	li	t0, 0xbfff2820
	li	t1, 0x55aabeef
	sw	t1, 0(t0)
	/* 物理 0x10040000 へ(KSEG1) */
	li	t9, 0xb0040000
	jr	t9
	nop
