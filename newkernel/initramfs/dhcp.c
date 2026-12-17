/* dhcp.c — dhcp.h の実装。libc に依存しない (memcpy 等も自前)。
 * ビルド (実機用): init_rescue.c と一緒に -nostdlib でコンパイルする。
 * ビルド (検証用): gcc -DDHCP_TEST_MAIN dhcp.c でホスト側テストになる。
 */
#include "dhcp.h"

static void *xmemcpy(void *d, const void *s, unsigned long n)
{
	unsigned char *dd = d;
	const unsigned char *ss = s;
	while (n--)
		*dd++ = *ss++;
	return d;
}

static void *xmemset(void *d, int c, unsigned long n)
{
	unsigned char *dd = d;
	while (n--)
		*dd++ = (unsigned char)c;
	return d;
}

static int xmemcmp(const void *a, const void *b, unsigned long n)
{
	const unsigned char *aa = a, *bb = b;
	while (n--) {
		if (*aa != *bb)
			return (int)*aa - (int)*bb;
		aa++;
		bb++;
	}
	return 0;
}

static void put16(unsigned char *p, unsigned int v)
{
	p[0] = (unsigned char)(v >> 8);
	p[1] = (unsigned char)v;
}

static void put32(unsigned char *p, unsigned int v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

static unsigned int get32(const unsigned char *p)
{
	return ((unsigned int)p[0] << 24) | ((unsigned int)p[1] << 16) |
	       ((unsigned int)p[2] << 8) | (unsigned int)p[3];
}

static unsigned short ip_checksum(const unsigned char *p, int len)
{
	unsigned int sum = 0;
	while (len > 1) {
		sum += (unsigned int)((p[0] << 8) | p[1]);
		p += 2;
		len -= 2;
	}
	if (len)
		sum += (unsigned int)(p[0] << 8);
	while (sum >> 16)
		sum = (sum & 0xffff) + (sum >> 16);
	return (unsigned short)~sum;
}

#define ETH_LEN   14
#define IP_LEN    20
#define UDP_LEN   8
#define BOOTP_LEN 236
#define COOKIE_OFF (ETH_LEN + IP_LEN + UDP_LEN + BOOTP_LEN)	/* 278 */
#define OPT_OFF   (COOKIE_OFF + 4)				/* 282 */
#define FRAME_MAX 1514

/* BOOTP 本体 + 固定オプションを書き、Ethernet/IP/UDP ヘッダを付ける。
 * msgtype: 1=DISCOVER, 3=REQUEST。req_ip/server は REQUEST のときだけ使う。 */
static int build(unsigned char *buf, const unsigned char mac[6], unsigned int xid,
		 int msgtype, unsigned int req_ip, unsigned int server)
{
	unsigned char *b = buf + ETH_LEN + IP_LEN + UDP_LEN;	/* BOOTP 先頭 */
	unsigned char *o;
	int bootp_total, ip_total, frame_len, i;

	xmemset(buf, 0, FRAME_MAX);
	/* Ethernet: 宛先ブロードキャスト、送信元 = 自分 */
	xmemset(buf, 0xff, 6);
	xmemcpy(buf + 6, mac, 6);
	put16(buf + 12, 0x0800);

	/* BOOTP */
	b[0] = 1;		/* op: BOOTREQUEST */
	b[1] = 1;		/* htype: Ethernet */
	b[2] = 6;		/* hlen */
	b[3] = 0;		/* hops */
	put32(b + 4, xid);
	/* secs (8..9) = 0 */
	put16(b + 10, 0x8000);	/* flags: broadcast 応答を要求 (IP 未設定のため) */
	/* ciaddr..giaddr (12..27) = 0 */
	xmemcpy(b + 28, mac, 6);	/* chaddr */
	/* sname (44..107), file (108..235) = 0 */
	put32(b + BOOTP_LEN, 0x63825363);	/* magic cookie */
	o = b + BOOTP_LEN + 4;
	*o++ = 53; *o++ = 1; *o++ = (unsigned char)msgtype;
	if (msgtype == 3) {
		*o++ = 50; *o++ = 4; put32(o, req_ip); o += 4;
		*o++ = 54; *o++ = 4; put32(o, server); o += 4;
	}
	/* 要求パラメータ: subnet-mask(1), router(3), dns(6), lease(51), server(54) */
	*o++ = 55; *o++ = 5; *o++ = 1; *o++ = 3; *o++ = 6; *o++ = 51; *o++ = 54;
	*o++ = 57; *o++ = 2; put16(o, 1500); o += 2;	/* 最大メッセージ長 */
	*o++ = 255;		/* end */
	bootp_total = (int)(o - b);
	/* BOOTP は最小 300 バイト (cookie 込み) に詰める慣行に合わせる */
	if (bootp_total < 240 + 64) {
		xmemset(o, 0, (240 + 64) - bootp_total);
		bootp_total = 240 + 64;
		/* end オプションは詰め物の前に置いたまま (受信側は 255 で止まる) */
	}
	ip_total = IP_LEN + UDP_LEN + bootp_total;
	frame_len = ETH_LEN + ip_total;

	/* UDP ヘッダ */
	put16(buf + ETH_LEN + IP_LEN + 0, 68);
	put16(buf + ETH_LEN + IP_LEN + 2, 67);
	put16(buf + ETH_LEN + IP_LEN + 4, UDP_LEN + bootp_total);
	put16(buf + ETH_LEN + IP_LEN + 6, 0);	/* チェックサム 0 (IPv4 では任意) */

	/* IP ヘッダ */
	buf[ETH_LEN + 0] = 0x45;
	buf[ETH_LEN + 1] = 0;
	put16(buf + ETH_LEN + 2, ip_total);
	put16(buf + ETH_LEN + 4, 0);		/* ID */
	put16(buf + ETH_LEN + 6, 0);		/* flags/fragment */
	buf[ETH_LEN + 8] = 64;			/* TTL */
	buf[ETH_LEN + 9] = 17;			/* UDP */
	/* src (12..15) = 0.0.0.0、dst (16..19) = 255.255.255.255 */
	for (i = 0; i < 4; i++)
		buf[ETH_LEN + 16 + i] = 0xff;
	put16(buf + ETH_LEN + 10, 0);
	put16(buf + ETH_LEN + 10, ip_checksum(buf + ETH_LEN, IP_LEN));
	return frame_len;
}

int dhcp_build_discover(unsigned char *buf, const unsigned char mac[6], unsigned int xid)
{
	return build(buf, mac, xid, 1, 0, 0);
}

int dhcp_build_request(unsigned char *buf, const unsigned char mac[6], unsigned int xid,
		       unsigned int req_ip, unsigned int server)
{
	return build(buf, mac, xid, 3, req_ip, server);
}

int dhcp_parse(const unsigned char *buf, int len, unsigned int xid,
	       const unsigned char mac[6], struct dhcp_lease *lease)
{
	const unsigned char *ip, *udp, *b, *o, *end;
	int ihl, msgtype = 0;

	if (len < OPT_OFF + 3)
		return 0;
	if (buf[12] != 0x08 || buf[13] != 0x00)
		return 0;	/* IPv4 ではない */
	ip = buf + ETH_LEN;
	ihl = (ip[0] & 0x0f) * 4;
	if (ihl < 20 || ip[9] != 17)
		return 0;	/* UDP ではない */
	udp = ip + ihl;
	if (udp[0] != 0 || udp[1] != 67 || udp[2] != 0 || udp[3] != 68)
		return 0;	/* 67 -> 68 ではない */
	b = udp + UDP_LEN;
	if (len < (int)(b - buf) + BOOTP_LEN + 4)
		return 0;
	if (b[0] != 2)
		return 0;	/* BOOTREPLY ではない */
	if (get32(b + 4) != xid)
		return 0;
	if (xmemcmp(b + 28, mac, 6) != 0)
		return 0;	/* 自分宛ではない */
	if (get32(b + BOOTP_LEN) != 0x63825363)
		return 0;

	lease->yiaddr = get32(b + 16);
	lease->mask = 0;
	lease->router = 0;
	lease->server = get32(b + 20);	/* siaddr を既定にする */
	lease->lease_s = 0;

	o = b + BOOTP_LEN + 4;
	end = buf + len;
	while (o < end) {
		int code = *o++;
		int l;
		if (code == 0)
			continue;	/* pad */
		if (code == 255 || o >= end)
			break;		/* end */
		l = *o++;
		if (o + l > end)
			break;
		switch (code) {
		case 53:
			if (l >= 1)
				msgtype = o[0];
			break;
		case 1:
			if (l >= 4)
				lease->mask = get32(o);
			break;
		case 3:
			if (l >= 4)
				lease->router = get32(o);
			break;
		case 54:
			if (l >= 4)
				lease->server = get32(o);
			break;
		case 51:
			if (l >= 4)
				lease->lease_s = get32(o);
			break;
		}
		o += l;
	}
	if (msgtype != 2 && msgtype != 5 && msgtype != 6)
		return 0;	/* OFFER/ACK/NAK 以外は対象外 */
	return msgtype;
}

#ifdef DHCP_TEST_MAIN
#include <stdio.h>
#include <string.h>

/* 検証用の疑似サーバ応答 (OFFER/ACK) を組み立てる */
static int build_reply(unsigned char *buf, const unsigned char mac[6], unsigned int xid,
		       int msgtype, unsigned int yiaddr, unsigned int mask,
		       unsigned int router, unsigned int server, unsigned int lease_s)
{
	unsigned char *b, *o;
	int total;
	memset(buf, 0, FRAME_MAX);
	memset(buf, 0xff, 6);
	memcpy(buf + 6, mac, 6);
	buf[12] = 0x08; buf[13] = 0x00;
	b = buf + ETH_LEN + IP_LEN + UDP_LEN;
	b[0] = 2;
	b[1] = 1;
	b[2] = 6;
	put32(b + 4, xid);
	put32(b + 16, yiaddr);		/* yiaddr */
	put32(b + 20, server);		/* siaddr */
	memcpy(b + 28, mac, 6);
	put32(b + BOOTP_LEN, 0x63825363);
	o = b + BOOTP_LEN + 4;
	*o++ = 53; *o++ = 1; *o++ = (unsigned char)msgtype;
	*o++ = 54; *o++ = 4; put32(o, server); o += 4;
	*o++ = 51; *o++ = 4; put32(o, lease_s); o += 4;
	*o++ = 1; *o++ = 4; put32(o, mask); o += 4;
	*o++ = 3; *o++ = 4; put32(o, router); o += 4;
	*o++ = 255;
	total = (int)(o - buf);
	buf[ETH_LEN] = 0x45;
	put16(buf + ETH_LEN + 2, total - ETH_LEN);
	buf[ETH_LEN + 9] = 17;
	put16(buf + ETH_LEN + IP_LEN + 0, 67);
	put16(buf + ETH_LEN + IP_LEN + 2, 68);
	put16(buf + ETH_LEN + IP_LEN + 4, total - ETH_LEN - IP_LEN);
	put16(buf + ETH_LEN + 10, 0);
	put16(buf + ETH_LEN + 10, ip_checksum(buf + ETH_LEN, IP_LEN));
	return total;
}

static void fmt_ip(unsigned int ip, char *out)
{
	sprintf(out, "%u.%u.%u.%u", (ip >> 24) & 255, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
}

int main(void)
{
	static const unsigned char mac[6] = { 0x00, 0x25, 0xdc, 0x58, 0xda, 0xf0 };
	static unsigned char pkt[FRAME_MAX], rep[FRAME_MAX];
	struct dhcp_lease lease;
	char a[16], b[16], c[16], d[16];
	int n, t, fails = 0;

	n = dhcp_build_discover(pkt, mac, 0x11223344);
	if (n <= 0) { printf("FAIL discover build\n"); return 1; }
	/* DISCOVER の最低限の検証: ブロードキャスト宛、BOOTP op=1、cookie、option53=1 */
	if (!(pkt[0] == 0xff && pkt[12] == 0x08 && pkt[13] == 0x00)) { printf("FAIL discover eth\n"); fails++; }
	if (!(pkt[OPT_OFF - BOOTP_LEN - 4 + ETH_LEN + IP_LEN + UDP_LEN] == 1)) { /* op は下で直接見る */ }
	if (!(pkt[42] == 1 && pkt[42 + BOOTP_LEN] == 0x63 && pkt[OPT_OFF] == 53 && pkt[OPT_OFF + 2] == 1)) {
		printf("FAIL discover bootp (op=%d cookie=%02x opt=%d/%d)\n",
		       pkt[42], pkt[42 + BOOTP_LEN], pkt[OPT_OFF], pkt[OPT_OFF + 2]);
		fails++;
	}
	if (ip_checksum(pkt + ETH_LEN, IP_LEN) != 0) { printf("FAIL discover ip checksum\n"); fails++; }

	/* OFFER を作って parse する */
	n = build_reply(rep, mac, 0x11223344, 2, 0xc0a80164 /*192.168.1.100*/,
			0xffffff00, 0xc0a80101, 0xc0a80101, 86400);
	t = dhcp_parse(rep, n, 0x11223344, mac, &lease);
	if (t != 2) { printf("FAIL parse offer type=%d\n", t); fails++; }
	fmt_ip(lease.yiaddr, a); fmt_ip(lease.mask, b); fmt_ip(lease.router, c); fmt_ip(lease.server, d);
	printf("OFFER: ip=%s mask=%s router=%s server=%s lease=%u\n", a, b, c, d, lease.lease_s);
	if (lease.yiaddr != 0xc0a80164 || lease.mask != 0xffffff00 || lease.router != 0xc0a80101) {
		printf("FAIL offer fields\n"); fails++;
	}

	/* xid が違う応答は捨てる */
	t = dhcp_parse(rep, n, 0x99999999, mac, &lease);
	if (t != 0) { printf("FAIL xid mismatch accepted\n"); fails++; }

	/* REQUEST を組み立て、ACK を parse する */
	n = dhcp_build_request(pkt, mac, 0x11223344, 0xc0a80164, 0xc0a80101);
	if (n <= 0 || pkt[OPT_OFF] != 53 || pkt[OPT_OFF + 2] != 3) { printf("FAIL request build\n"); fails++; }
	n = build_reply(rep, mac, 0x11223344, 5, 0xc0a80164, 0xffffff00, 0xc0a80101, 0xc0a80101, 86400);
	t = dhcp_parse(rep, n, 0x11223344, mac, &lease);
	if (t != 5 || lease.yiaddr != 0xc0a80164) { printf("FAIL ack parse type=%d\n", t); fails++; }

	/* NAK */
	n = build_reply(rep, mac, 0x11223344, 6, 0, 0xffffff00, 0xc0a80101, 0xc0a80101, 0);
	t = dhcp_parse(rep, n, 0x11223344, mac, &lease);
	if (t != 6) { printf("FAIL nak parse type=%d\n", t); fails++; }

	if (fails == 0)
		printf("DHCP TEST ALL PASS\n");
	return fails ? 1 : 0;
}
#endif
