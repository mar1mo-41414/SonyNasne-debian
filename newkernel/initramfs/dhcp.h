/* dhcp.h — 最小 DHCPv4 クライアントのパケット組み立て/解析 (純粋なバッファ操作のみ)。
 * init_rescue.c (実機 initramfs) と、ホスト側テスト (-DDHCP_TEST_MAIN) で共用する。
 * ソケット I/O は呼び出し側の責務。フレームは Ethernet フレーム全体 (dst/src MAC 込み) を扱う。
 */
#ifndef NASNE_DHCP_H
#define NASNE_DHCP_H

struct dhcp_lease {
	unsigned int yiaddr;	/* 割り当てられた IP (ホストバイトオーダ) */
	unsigned int mask;	/* option 1。無ければ 0 */
	unsigned int router;	/* option 3 の先頭。無ければ 0 */
	unsigned int server;	/* option 54。無ければ応答元 siaddr */
	unsigned int lease_s;	/* option 51。無ければ 0 */
};

/* DISCOVER フレームを buf に組み立てる。戻り値はフレーム長 (失敗時は -1)。
 * buf は 1514 バイト以上あること。xid はトランザクション ID (ホストバイトオーダ)。 */
int dhcp_build_discover(unsigned char *buf, const unsigned char mac[6], unsigned int xid);

/* REQUEST フレーム (req_ip/server はホストバイトオーダ)。 */
int dhcp_build_request(unsigned char *buf, const unsigned char mac[6], unsigned int xid,
		       unsigned int req_ip, unsigned int server);

/* 受信フレームを検証してリース情報を取り出す。
 * 戻り値: DHCP メッセージ種別 (5=ACK, 6=NAK)。対象外/不正なら 0。
 * lease は ACK のときだけ有効 (OFFER の場合は yiaddr のみ暫定で入る)。 */
int dhcp_parse(const unsigned char *buf, int len, unsigned int xid,
	       const unsigned char mac[6], struct dhcp_lease *lease);

#endif
