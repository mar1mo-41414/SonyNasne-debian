/* チェーンローダー(xcloader)のリンクスクリプト。
 * 4 段目ブートは KNL スロットのイメージを物理 0x10000000 へ展開し、物理 0x10040000(KSEG1 の 0xB0040000)へ飛ぶ。
 * イメージ先頭の 0x40000 バイトはゼロ埋め(build.sh が付ける)。
 * フェーズ1: リンクアドレスを「複写先」の物理 0x1e040000(KSEG0 0x9e040000)に変更。
 * 入口(start.S)が実行位置からここへイメージを複写して飛び直すので、カーネルを
 * 物理 0x10000000 へ置くときに自分が潰れない。 */
OUTPUT_FORMAT("elf32-tradlittlemips")
OUTPUT_ARCH(mips)
ENTRY(_start)
SECTIONS
{
	. = 0x9e040000;
	__image_start = .;
	.text : { *(.text.start) *(.text .text.*) }
	.rodata : { *(.rodata .rodata.*) }
	.data : { *(.data .data.*) *(.sdata .sdata.*) }
	. = ALIGN(16);
	__bss_start = .;
	.bss : { *(.sbss .sbss.*) *(.bss .bss.*) *(COMMON) }
	. = ALIGN(16);
	__bss_end = .;
	__image_end = .;
	/DISCARD/ : { *(.reginfo) *(.MIPS.abiflags) *(.comment) *(.note*) *(.mdebug*) *(.pdr) *(.gnu*) }
}
