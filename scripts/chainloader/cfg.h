/* ローダー設定ブロック(256バイト固定、ローダーイメージ内に配置)。
 *
 * 配布形ではゼロ(マジックのみ)で、push 時に stamp.py が書き込む。
 * レイアウトは scripts/fromscratch/stamp.py と対で管理すること。
 *
 *   +0    8B   マジック "NSNCNFG1"
 *   +8    1B   形式の版 = 1
 *   +9    1B   フラグ: bit0 静的IPあり / bit1 /boot より先にネット取得 /
 *                bit2 カーネルの SHA-256 あり
 *   +10   2B   base URL の長さ(BE)
 *   +12  64B   base URL(ASCII、NUL 詰め)。例 "http://192.168.1.10:18080/"
 *   +76   4B   カーネル(vmlinux.bin)のサイズ(BE)
 *   +80  32B   カーネルの SHA-256
 *   +112  4B   静的IP(BE) / +116 ネットマスク / +120 ゲートウェイ /
 *   +124  4B   静的サーバIP
 *   +128 128B  予約(ゼロ)
 */
#ifndef XCL_CFG_H
#define XCL_CFG_H

#define XCL_CFG_LEN 256
#define XCL_CFG_FLAG_STATIC 0x01
#define XCL_CFG_FLAG_PREFER_NET 0x02
#define XCL_CFG_FLAG_KERNEL_SHA 0x04

#ifndef __ASSEMBLER__
#include "soc.h"
/* イメージ内の設定ブロック(マジックで始まることだけが契約) */
extern const unsigned char xcl_cfg_block[XCL_CFG_LEN];
#endif

#endif
