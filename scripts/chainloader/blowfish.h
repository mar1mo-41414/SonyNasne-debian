/* nasne 固有 Blowfish 変種(scripts/dlm_crypto.py の C 移植)。
 * 標準 Blowfish との相違(実機 init の静的解析で確定した相互運用事実):
 *  - 鍵スケジュールで鍵バイトを符号付き(lb)として読み、0x80 以上は
 *    符号拡張してから P 配列へ XOR する
 *  - S-box の初期状態が縮退している: S[box][*] は全て S_INIT[0][box] で
 *    埋められ、その後の自己微分(ゼロブロックの反復暗号化)で全域が決まる
 *  - チェインは CBC 風で、ワードはリトルエンディアン、IV=(0,0)
 * 定数は Blowfish の公開定数(π 16進数列)。鍵は init バイナリの
 * .data に埋め込まれた固定値で、相互運用のための事実として保持する。
 */
#ifndef NASNE_BLOWFISH_H
#define NASNE_BLOWFISH_H

typedef unsigned char bf_u8;
typedef unsigned int bf_u32;

struct nasne_bf {
	bf_u32 P[18];
	bf_u32 S[4][256];
};

/* 固定鍵で鍵スケジュールを実行する(521 回のブロック暗号化を含む) */
void nasne_bf_init(struct nasne_bf *bf);
/* CBC 風チェイン復号/暗号化。len は8の倍数。iv は常に (0,0) でよい */
void nasne_bf_chain_decrypt(struct nasne_bf *bf, bf_u8 *data, bf_u32 len);
void nasne_bf_chain_encrypt(struct nasne_bf *bf, const bf_u8 *in, bf_u8 *out, bf_u32 len);
/* 単一ブロック(ECB 相当、チェイン内部用と自己検証用) */
void nasne_bf_encrypt_block(struct nasne_bf *bf, bf_u32 *L, bf_u32 *R);
void nasne_bf_decrypt_block(struct nasne_bf *bf, bf_u32 *L, bf_u32 *R);

#endif
