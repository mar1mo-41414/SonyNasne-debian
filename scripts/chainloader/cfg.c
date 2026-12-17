/* 設定ブロックの実体。配布形はマジックのみで中身はゼロ。
 * push 時に stamp.py が NSNCNFG1 を探して 256 バイトを書き換える。
 * レイアウトは cfg.h / stamp.py と対。 */
#include "cfg.h"

const unsigned char xcl_cfg_block[XCL_CFG_LEN]
	__attribute__((aligned(8), used, section(".rodata"))) = {
		'N', 'S', 'N', 'C', 'N', 'F', 'G', '1',
		/* 残りは全部ゼロ(= 未スタンプ) */
	};
