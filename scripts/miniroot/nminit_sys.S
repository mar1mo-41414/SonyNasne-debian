/* nminit の syscall トランポリン(C のレジスタ変数 asm は最適化で
 * 化けることが実測されたため、アセンブリで独立させた)。
 * o32 規約: C 関数の引数は $4-$7 + スタック。syscall は番号を $2、
 * 引数を $4-$7(+スタック)に載せ、エラー時は $7 が立ち $2 に errno。
 * 戻り値は通常の値、エラー時は -errno を返す。 */
	.set	noreorder
	.set	noat
	.text
	.globl	nm_sys3
nm_sys3:		/* (n, a, b, c) -> syscall(n, a, b, c) */
	move	$2, $4
	move	$4, $5
	move	$5, $6
	move	$6, $7
	li	$7, 0
	syscall
	beq	$7, $0, 1f
	nop
	negu	$2, $2
1:	jr	$31
	nop

	.globl	nm_sys4
nm_sys4:		/* (n, a, b, c, d) -> syscall(n, a, b, c, d)。d はスタック */
	move	$2, $4
	move	$4, $5
	move	$5, $6
	move	$6, $7
	lw	$7, 16($29)
	syscall
	beq	$7, $0, 1f
	nop
	negu	$2, $2
1:	jr	$31
	nop

	.globl	nm_sysmount
nm_sysmount:		/* (src, dst, type, flags, data): 引数の並びは
			 * syscall 4021 と同じで、第5引数は呼び出し側が
			 * 既に 16($sp) へ置いている */
	li	$2, 4021
	syscall
	beq	$7, $0, 1f
	nop
	negu	$2, $2
1:	jr	$31
	nop
