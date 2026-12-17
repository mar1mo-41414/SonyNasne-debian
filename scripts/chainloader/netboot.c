/* netboot: ARP / DHCP / TFTP クライアント(設計 §3.2)。
 *
 * 変換ブートの主経路: 設定ブロックの base URL からサーバIPを引き、
 * DHCP(または静的フォールバック)で自分のIPを得て、TFTP で
 * vmlinux.bin を物理 0x10000000 へ直接ストリーム配置し、SHA-256 を
 * 検証する。TFTP ポートは 69 固定(push 側ツールに TFTP 応答器が要る。
 * フェーズ1記録の残件参照)。
 *
 * 未スタンプ(設定ブロックが空)時は、DHCP の siaddr をサーバとみなす
 * (設計 §3.2 のフォールバック)。
 */
#include "soc.h"
#include "cfg.h"
#include "sha256.h"

#define K1(x)		(((u32)(x) & 0x1fffffffu) | 0xa0000000u)
#define DST_KERNEL_PHYS	0x10000000u
#define MAX_KERNEL	0x800000u

int xcl_net_send_frame(const u8 *frame, u32 len);
int xcl_net_recv_frame(u8 *buf, u32 cap, u32 timeout_ms);
int xcl_net_ready(void);
void xcl_net_mac(u8 mac[6]);
void xcl_net_arp_set_ip(u32 ip);

struct xcl_netinfo {
	u32 ip, mask, gw, server;
	u16 tftp_port;
	u8 server_mac[6];
	int server_mac_ok;
};
static struct xcl_netinfo NI;
static u8 my_mac[6];
static u8 fbuf[1600];
static u8 rbuf[1600];
static u32 ip_id = 1;

static void mc(void *d, const void *s, u32 n) { u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; }
static void ms(void *d, int c, u32 n) { u8 *a = d; while (n--) *a++ = c; }
static int mcmp(const void *a, const void *b, u32 n)
{
	const u8 *x = a, *y = b;
	while (n--) if (*x++ != *y++) return 1;
	return 0;
}
static u16 csum16(const u8 *p, int len)
{
	u32 sum = 0;
	int i;
	for (i = 0; i + 1 < len; i += 2)
		sum += (p[i] << 8) | p[i + 1];
	if (len & 1)
		sum += (u32)p[len - 1] << 8;
	while (sum >> 16)
		sum = (sum & 0xffff) + (sum >> 16);
	return ~sum;
}
static u32 ip4(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static void put_ip(u8 *p, u32 v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

/* ---- 設定ブロック解釈 ---- */
static int cfg_present;
static u8 cfg_flags;
static char cfg_url[65];
static u32 cfg_kernel_size;
static u8 cfg_kernel_sha[32];
static u32 cfg_static_ip, cfg_static_mask, cfg_static_gw, cfg_static_srv;

static u32 be32(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }

void xcl_cfg_load(void)
{
	const u8 *b = xcl_cfg_block;
	int i;
	cfg_present = 0;
	/* マジック照合はバイト単位で行う(文字列リテラルを置くと stamp.py の
	 * ブロック探索で二重にヒットしてしまうため) */
	if (b[0] != 'N' || b[1] != 'S' || b[2] != 'N' || b[3] != 'C' ||
	    b[4] != 'N' || b[5] != 'F' || b[6] != 'G' || b[7] != '1')
		return;
	/* マジック以外が全部ゼロなら未スタンプ扱い */
	for (i = 9; i < XCL_CFG_LEN; i++)
		if (b[i])
			break;
	if (i == XCL_CFG_LEN)
		return;
	cfg_present = 1;
	cfg_flags = b[9];
	{
		u32 n = ((u32)b[10] << 8) | b[11];
		if (n > 64)
			n = 64;
		mc(cfg_url, b + 12, n);
		cfg_url[n] = 0;
	}
	cfg_kernel_size = be32(b + 76);
	mc(cfg_kernel_sha, b + 80, 32);
	cfg_static_ip = be32(b + 112);
	cfg_static_mask = be32(b + 116);
	cfg_static_gw = be32(b + 120);
	cfg_static_srv = be32(b + 124);
}
int xcl_cfg_prefer_net(void) { return cfg_present && (cfg_flags & XCL_CFG_FLAG_PREFER_NET); }

/* "http://A.B.C.D[:port]/path" から IP を引く(名前引きはしない) */
static int url_server_ip(const char *url, u32 *out)
{
	const char *p = url;
	u32 v = 0;
	int i, part = 0, digits = 0;
	if (p[0] == 'h' && p[1] == 't' && p[2] == 't' && p[3] == 'p') {
		while (*p && *p != '/')
			p++;
		if (p[0] == '/' && p[1] == '/')
			p += 2;
		else
			return -1;
	} else {
		return -1;
	}
	for (i = 0; i < 4; i++) {
		part = 0; digits = 0;
		while (*p >= '0' && *p <= '9') {
			part = part * 10 + (*p - '0');
			p++; digits++;
		}
		if (!digits || part > 255)
			return -1;
		v = (v << 8) | part;
		if (i < 3) {
			if (*p != '.')
				return -1;
			p++;
		}
	}
	*out = v;
	return 0;
}

/* ---- フレーム送受信の土台 ---- */
static int send_udp(const u8 *dst_mac, u32 src_ip, u32 dst_ip, u16 sport,
		    u16 dport, const u8 *payload, u32 plen)
{
	u8 *f = fbuf;
	u32 ip_len = 20 + 8 + plen, len = 14 + ip_len;
	u16 c;
	if (len > sizeof(fbuf))
		return -1;
	mc(f, dst_mac, 6);
	mc(f + 6, my_mac, 6);
	f[12] = 0x08; f[13] = 0x00;
	f[14] = 0x45; f[15] = 0;
	f[16] = ip_len >> 8; f[17] = ip_len;
	f[18] = ip_id >> 8; f[19] = ip_id++;
	f[20] = 0; f[21] = 0; f[22] = 64; f[23] = 17;
	f[24] = f[25] = 0;
	put_ip(f + 26, src_ip);
	put_ip(f + 30, dst_ip);
	c = csum16(f + 14, 20);
	f[24] = c >> 8; f[25] = c;
	f[34] = sport >> 8; f[35] = sport;
	f[36] = dport >> 8; f[37] = dport;
	f[38] = (8 + plen) >> 8; f[39] = 8 + plen;
	f[40] = f[41] = 0;
	mc(f + 42, payload, plen);
	return xcl_net_send_frame(f, len);
}

/* 受信フレームの分類: 0=その他 / 1=ARP(自分宛の要求への応答は
 * 受信プリミティブ側で処理済、§20) / 2=UDP(指定ポート宛)。
 * UDP の場合 *payload/*plen を返す */
static u8 udp_payload[1472];
static int recv_classify(u32 timeout_ms, u16 want_dport, const u8 **payload,
			 u32 *plen, u32 *src_ip_out, u16 *src_port_out)
{
	int n = xcl_net_recv_frame(rbuf, sizeof(rbuf), timeout_ms);
	if (n < 14)
		return (n < 0) ? -1 : 0;
	if (rbuf[12] == 0x08 && rbuf[13] == 0x06) {	/* ARP */
		u16 op = (rbuf[20] << 8) | rbuf[21];
		/* 自分への ARP 要求への応答は受信プリミティブ側 (net.c の
		 * ARP responder、§20) が消費と同時に行う。フェーズ1 から
		 * ここにあった応答ブロックは、実測で線路に出なかったため
		 * 撤去した (§19/§20)。ここでは応答の学習だけを行う */
		if (op == 2) {	/* 応答: サーバ/ゲートウェイの MAC を拾う */
			u32 spa = ip4(rbuf + 28);
			if (!NI.server_mac_ok &&
			    (spa == NI.server || (NI.gw && spa == NI.gw))) {
				mc(NI.server_mac, rbuf + 22, 6);
				NI.server_mac_ok = 1;
			}
		}
		return 1;
	}
	if (rbuf[12] == 0x08 && rbuf[13] == 0x00 && rbuf[23] == 17) {
		u32 ihl = (rbuf[14] & 0x0f) * 4;
		u16 sport = (rbuf[14 + ihl] << 8) | rbuf[14 + ihl + 1];
		u16 dport = (rbuf[14 + ihl + 2] << 8) | rbuf[14 + ihl + 3];
		u32 ulen = (rbuf[14 + ihl + 4] << 8) | rbuf[14 + ihl + 5];
		if (dport != want_dport || ulen < 8)
			return 0;
		ulen -= 8;
		if (ulen > sizeof(udp_payload))
			ulen = sizeof(udp_payload);
		if (14 + ihl + 8 + ulen > (u32)n)
			ulen = n - (14 + ihl + 8);
		mc(udp_payload, rbuf + 14 + ihl + 8, ulen);
		*payload = udp_payload;
		*plen = ulen;
		*src_ip_out = ip4(rbuf + 26);
		*src_port_out = sport;
		return 2;
	}
	return 0;
}

/* ---- ARP 解決 ---- */
static int arp_resolve(u32 target)
{
	u8 bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	int tries;
	xcl_mark(21);	/* 観測専用 (§16): arp_resolve 入口 */
	if (NI.server_mac_ok)
		return 0;
	for (tries = 0; tries < 5; tries++) {
		u8 *f = fbuf;
		u32 waited = 0;
		mc(f, bcast, 6);
		mc(f + 6, my_mac, 6);
		f[12] = 0x08; f[13] = 0x06;
		f[14] = 0; f[15] = 1; f[16] = 0x08; f[17] = 0;
		f[18] = 6; f[19] = 4; f[20] = 0; f[21] = 1;
		mc(f + 22, my_mac, 6);
		put_ip(f + 28, NI.ip);
		ms(f + 32, 0, 6);
		put_ip(f + 38, target);
		xcl_net_send_frame(f, 42);
		while (waited < 1000) {
			const u8 *pl; u32 ln; u32 si; u16 sp;
			int r = recv_classify(200, 0, &pl, &ln, &si, &sp);
			if (r == 1 && NI.server_mac_ok) {
				xcl_mark(22);	/* 観測専用 (§16): ARP 解決成功 */
				return 0;
			}
			waited += 200;
		}
	}
	return -1;
}

/* ---- DHCP ---- */
static u32 dhcp_xid;

static int dhcp_build(u8 *pkt, u8 msgtype, u32 req_ip, u32 srv_id)
{
	u8 *o;
	ms(pkt, 0, 240);
	pkt[0] = 1; pkt[1] = 1; pkt[2] = 6; pkt[3] = 0;
	pkt[4] = dhcp_xid >> 24; pkt[5] = dhcp_xid >> 16;
	pkt[6] = dhcp_xid >> 8; pkt[7] = dhcp_xid;
	pkt[10] = 0x80;	/* broadcast flag */
	mc(pkt + 28, my_mac, 6);
	pkt[236] = 0x63; pkt[237] = 0x82; pkt[238] = 0x53; pkt[239] = 0x63;
	o = pkt + 240;
	*o++ = 53; *o++ = 1; *o++ = msgtype;
	if (msgtype == 3) {
		*o++ = 50; *o++ = 4; put_ip(o, req_ip); o += 4;
		if (srv_id) {
			*o++ = 54; *o++ = 4; put_ip(o, srv_id); o += 4;
		}
	}
	*o++ = 55; *o++ = 3; *o++ = 1; *o++ = 3; *o++ = 54;
	*o++ = 255;
	return (int)(o - pkt);
}

static const u8 *dhcp_opt(const u8 *p, u32 len, u8 code)
{
	u32 i = 240;
	while (i < len) {
		u8 c = p[i];
		if (c == 255)
			return 0;
		if (c == 0) { i++; continue; }
		if (i + 2 > len)
			return 0;
		if (c == code)
			return p + i + 2;
		i += 2 + p[i + 1];
	}
	return 0;
}

static int dhcp_run(void)
{
	u8 pkt[576];
	u8 bcast_mac[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	int round;
	dhcp_xid = MFC0(9, 0) ^ 0x4e534e43;
	xcl_mark(19);	/* 観測専用 (§16): dhcp_run 入口 */
	for (round = 0; round < 5; round++) {
		int n = dhcp_build(pkt, 1, 0, 0);
		u32 waited = 0;
		send_udp(bcast_mac, 0, 0xffffffff, 68, 67, pkt, n);
		while (waited < 2000) {
			const u8 *pl; u32 ln; u32 si; u16 sp;
			int r = recv_classify(250, 68, &pl, &ln, &si, &sp);
			const u8 *t;
			if (r != 2 || ln < 240)
				{ waited += 250; continue; }
			if (pl[0] != 2 || be32(pl + 4) != dhcp_xid)
				{ waited += 250; continue; }
			t = dhcp_opt(pl, ln, 53);
			if (!t || *t != 2)	/* OFFER */
				{ waited += 250; continue; }
			{
				u32 yiaddr = be32(pl + 16);
				u32 siaddr = be32(pl + 20);
				u32 srvid = 0;
				const u8 *o;
				o = dhcp_opt(pl, ln, 54);
				if (o) srvid = be32(o);
				/* REQUEST */
				n = dhcp_build(pkt, 3, yiaddr, srvid ? srvid : siaddr);
				send_udp(bcast_mac, 0, 0xffffffff, 68, 67, pkt, n);
				waited = 0;
				while (waited < 2000) {
					r = recv_classify(250, 68, &pl, &ln, &si, &sp);
					if (r != 2 || ln < 240)
						{ waited += 250; continue; }
					if (pl[0] != 2 || be32(pl + 4) != dhcp_xid)
						{ waited += 250; continue; }
					t = dhcp_opt(pl, ln, 53);
					if (!t || *t != 5)	/* ACK */
						{ waited += 250; continue; }
					NI.ip = be32(pl + 16);
					NI.server = be32(pl + 20);
					o = dhcp_opt(pl, ln, 1);
					NI.mask = o ? be32(o) : 0xffffff00;
					o = dhcp_opt(pl, ln, 3);
					NI.gw = o ? be32(o) : 0;
					if (!NI.server) {
						o = dhcp_opt(pl, ln, 54);
						NI.server = o ? be32(o) : si;
					}
					return 0;
				}
			}
			waited += 250;
		}
	}
	return -1;
}

/* ネットワーク設定を確定する。成功 0 */
int xcl_netboot_configure(void)
{
	xcl_mark(18);	/* 観測専用 (§16): configure 入口 */
	xcl_net_mac(my_mac);
	ms(&NI, 0, sizeof(NI));
	xcl_net_arp_set_ip(0);	/* 設定が確定するまで ARP には答えない (§20) */
	NI.tftp_port = 69;
	if (cfg_present && (cfg_flags & XCL_CFG_FLAG_STATIC) &&
	    dhcp_run() != 0) {
		NI.ip = cfg_static_ip;
		NI.mask = cfg_static_mask;
		NI.gw = cfg_static_gw;
		NI.server = cfg_static_srv;
		xcl_mark(20);	/* 観測専用 (§16): 静的フォールバック採用 */
	} else if (!cfg_present || !(cfg_flags & XCL_CFG_FLAG_STATIC)) {
		if (dhcp_run() != 0)
			return -1;
	}
	if (cfg_present) {
		u32 srv;
		if (url_server_ip(cfg_url, &srv) == 0)
			NI.server = srv;	/* URL のホストが正(スタンプ値) */
	}
	if (!NI.ip || !NI.server)
		return -1;
	xcl_net_arp_set_ip(NI.ip);	/* 以後の ARP 要求には実効 IP で答える (§20) */
	{
		u32 target = ((NI.server & NI.mask) == (NI.ip & NI.mask) || !NI.gw)
			     ? NI.server : NI.gw;
		u32 saved = NI.server;
		/* arp_resolve は NI.server / NI.gw 宛の応答で server_mac を拾う */
		if (target == NI.gw) {
			/* ゲートウェイの MAC が要る: 一時的に server として扱う */
			u32 sv = NI.server;
			NI.server = NI.gw;
			if (arp_resolve(target) != 0)
				return -1;
			NI.server = sv;
		} else {
			if (arp_resolve(target) != 0)
				return -1;
		}
		(void)saved;
	}
	return 0;
}

/* ---- TFTP 取得 ---- */
/* 成功 0。*out_size に受信バイト数、sha(任意)にハッシュが入る */
int xcl_tftp_fetch(const char *name, u32 dst_phys, u32 *out_size,
		   struct sha256 *sha)
{
	u8 req[128];
	u8 *dst = (u8 *)K1(dst_phys);
	u32 have = 0;
	u16 expect = 1, myport;
	u16 srv_port = 0;
	int tries, i;
	int idle = 0;		/* ACK 再送で粘る回数(受理ブロックでリセット) */
	int rrq_retries = 0;	/* DATA 第1ブロック前の RRQ 再送回数 (§20) */
	u32 reqn = 0;		/* RRQ の長さ(再送用、§20) */
	u32 iters = 0;		/* 主ループ全体の反復数(無界化の歯止め) */
	xcl_mark(23);	/* 観測専用 (§16): tftp_fetch 入口 */

	/* RRQ を組む */
	{
		u32 n = 0;
		const char *p = name;
		req[n++] = 0; req[n++] = 1;
		while (*p)
			req[n++] = *p++;
		req[n++] = 0;
		mc(req + n, "octet", 6);
		n += 6;
		reqn = n;
		myport = 40000 + (MFC0(9, 0) & 0x3ff);
		for (tries = 0; tries < 8; tries++) {
			if (send_udp(NI.server_mac, NI.ip, NI.server, myport,
				     NI.tftp_port, req, n) == 0) {
				xcl_mark(24);	/* 観測専用 (§16): RRQ 送信成功 */
				break;
			}
		}
	}
	for (;;) {
		const u8 *pl; u32 ln; u32 si; u16 sp;
		int r;
		u16 op, blk;
		/* 全体上限: 一致しないフレームが届き続けると recv がタイム
		 * アウトせず無限に回り得た(旧実装で唯一の無界ループ)。
		 * 正常な 5.8MB 転送は約1.1万ブロック=約1.1万反復で終わる
		 * ため、20万回は十分な余裕。それでも終わらなければ段階15
		 * のバーストを出して -4(全体タイムアウト)で失敗させる */
		if (++iters > 200000) {
			xcl_stage_burst(15);	/* 段階15: TFTP 全体タイムアウト */
			return -4;
		}
		r = recv_classify(2000, myport, &pl, &ln, &si, &sp);
		if (r < 0) {
			/* タイムアウト */
			if (!srv_port && ++rrq_retries <= 8) {
				/* DATA 第1ブロック前 (§20): RRQ を再送して粘る。
				 * サーバは DATA 送信前に近隣再確認 (ARP) を行う
				 * ことがあり、その間は DATA が来ない (§19 で分離)。
				 * ARP 応答は受信プリミティブ側が担うので、ポーリ
				 * ングを続ければ再確認が完了し DATA が流れ始める。
				 * 旧実装は最初のタイムアウトで即失敗していた */
				send_udp(NI.server_mac, NI.ip, NI.server, myport,
					 NI.tftp_port, req, reqn);
				continue;
			}
			/* 最後の ACK を再送して数回粘る */
			if (srv_port && ++idle <= 10) {
				u8 ack[4] = { 0, 4, (u8)((expect - 1) >> 8), (u8)(expect - 1) };
				send_udp(NI.server_mac, NI.ip, NI.server, myport,
					 srv_port, ack, 4);
				continue;
			}
			return -1;
		}
		if (r != 2 || ln < 4)
			continue;
		op = (pl[0] << 8) | pl[1];
		blk = (pl[2] << 8) | pl[3];
		if (op == 5)
			return -2;	/* ERROR */
		if (op != 3)
			continue;
		if (si != NI.server)
			continue;
		if (!srv_port)
			srv_port = sp;	/* TID を学習 */
		if (sp != srv_port)
			continue;
		if (blk == expect) {
			u32 dlen = ln - 4;
			if (have + dlen > MAX_KERNEL)
				return -3;
			mc(dst + have, pl + 4, dlen);
			if (sha)
				sha256_update(sha, pl + 4, dlen);
			have += dlen;
			{
				u8 ack[4] = { 0, 4, pl[2], pl[3] };
				send_udp(NI.server_mac, NI.ip, NI.server, myport,
					 srv_port, ack, 4);
			}
			expect++;
			idle = 0;	/* 進展があったので粘り回数を戻す */
			if (dlen < 512)
				break;	/* 最終ブロック */
		} else if (blk == (u16)(expect - 1)) {
			/* 重複: ACK だけ再送 */
			u8 ack[4] = { 0, 4, pl[2], pl[3] };
			send_udp(NI.server_mac, NI.ip, NI.server, myport,
				 srv_port, ack, 4);
		}
	}
	*out_size = have;
	return 0;
	(void)i;
}

/* 設定ブロックの期待値でカーネルを検証する(サイズ+SHA-256) */
int xcl_cfg_kernel_expect(u32 *size, const u8 **sha)
{
	if (cfg_present && (cfg_flags & XCL_CFG_FLAG_KERNEL_SHA)) {
		*size = cfg_kernel_size;
		*sha = cfg_kernel_sha;
		return 1;
	}
	return 0;
}
