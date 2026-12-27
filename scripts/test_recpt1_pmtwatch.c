/* nasne-recpt1 の PMT 解析(parse_pmt)と、受信中の PMT 監視(pmt_watch_feed)の単体試験。
 * 本体(packaging/nasne-recpt1/nasne_recpt1.c)の該当部分を test_recpt1_pmtwatch.sh が抜き出して、この main と一緒に
 * mipsel(実機と同じ 32 ビット)でビルドし、qemu-user で動かす。判定は標準出力の "FAIL" 行の有無と終了コード。 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "recpt1_extract.h"		/* 本体から抜き出した: MAX_AUDIO, struct svc, parse_pmt, crc32_mpeg, pmt_watch_*, opened_* */

static int fails, checks;
#define CHECK(c, msg) do { checks++; if (!(c)) { fails++; printf("FAIL: %s (line %d)\n", msg, __LINE__); } } while (0)

/* ---- 合成 PMT ---- */
struct es { unsigned st, pid; int extra_desc; };
/* PMT セクションを buf に作り、長さを返す。ecm=0 なら CA 記述子なし */
static unsigned build_pmt(unsigned char *b, unsigned pn, unsigned ver, unsigned cur, unsigned pcr, unsigned ecm, const struct es *es, int n) {
    unsigned o = 0, i, pil = ecm ? 6 : 0, len, crc;
    b[o++] = 0x02; b[o++] = 0xb0; b[o++] = 0;				/* section_length は後で */
    b[o++] = pn >> 8; b[o++] = pn & 0xff;
    b[o++] = 0xc0 | ((ver & 0x1f) << 1) | (cur & 1); b[o++] = 0; b[o++] = 0;
    b[o++] = 0xe0 | (pcr >> 8); b[o++] = pcr & 0xff;
    b[o++] = 0xf0 | (pil >> 8); b[o++] = pil & 0xff;
    if (ecm) { b[o++] = 9; b[o++] = 4; b[o++] = 0; b[o++] = 5; b[o++] = 0xe0 | (ecm >> 8); b[o++] = ecm & 0xff; }
    for (i = 0; i < (unsigned)n; i++) {
        unsigned il = es[i].extra_desc ? es[i].extra_desc + 2 : 0, k;
        b[o++] = es[i].st; b[o++] = 0xe0 | (es[i].pid >> 8); b[o++] = es[i].pid & 0xff;
        b[o++] = 0xf0 | (il >> 8); b[o++] = il & 0xff;
        if (il) { b[o++] = 0xc0; b[o++] = es[i].extra_desc; for (k = 0; k < (unsigned)es[i].extra_desc; k++) b[o++] = (unsigned char)k; }	/* ダミーの記述子(長くする用) */
    }
    len = o + 4 - 3;
    b[1] = 0xb0 | ((len >> 8) & 0xf); b[2] = len & 0xff;
    crc = (unsigned)crc32_mpeg(b, o);
    b[o++] = crc >> 24; b[o++] = crc >> 16; b[o++] = crc >> 8; b[o++] = crc;
    return o;
}
/* セクションを TS パケット列にする。戻り値: パケット数(最大 npk)。1 パケット目は payload_unit_start、pointer_field=0 */
static int packetize(const unsigned char *sec, unsigned slen, unsigned pid, unsigned char *cc, unsigned char pk[][188], int npk) {
    unsigned off = 0; int n = 0;
    while (off < slen && n < npk) {
        unsigned char *q = pk[n]; unsigned room = n == 0 ? 183 : 184, cp = slen - off < room ? slen - off : room;
        memset(q, 0xff, 188);
        q[0] = 0x47; q[1] = (n == 0 ? 0x40 : 0) | (pid >> 8); q[2] = pid & 0xff; q[3] = 0x10 | ((*cc)++ & 0xf);
        if (n == 0) { q[4] = 0; memcpy(q + 5, sec + off, cp); } else memcpy(q + 4, sec + off, cp);
        off += cp; n++;
    }
    return n;
}

#define PMT_PID 0x1000
#define SVC_PN  0x0400
static struct svc S;
static void set_opened(const unsigned *a, int n) { int i; opened_na = n; for (i = 0; i < n; i++) opened_apid[i] = a[i]; }
/* section を投入して、pmt_watch_feed の結果(最後のパケットの値。途中は 0 のはず)を返す */
static int feed_section(const unsigned char *sec, unsigned slen, unsigned pid, unsigned char *cc) {
    unsigned char pk[8][188]; int n = packetize(sec, slen, pid, cc, pk, 8), i, r = 0, early = 0;
    for (i = 0; i < n; i++) { r = pmt_watch_feed(pk[i], &S); if (i < n - 1 && r) early = 1; }
    if (early) { printf("FAIL: 完成前に反応した\n"); fails++; }
    return r;
}

/* ---- 以前(切り出し前)の discover の PMT 解析をそのまま写したもの。parse_pmt が同じ結果を返すことの照合用 ---- */
static void old_parse(const unsigned char *s, unsigned long ln, struct svc *o) {
    unsigned long pil, e;
    o->pcr = ((s[8] & 0x1f) << 8) | s[9]; pil = ((s[10] & 0xf) << 8) | s[11]; o->ecm = 0; o->vpid = 0; o->nes = 0;
    o->num_audio = 0;
    for (e = 12; e + 2 <= 12 + pil; e += 2 + s[e + 1]) if (s[e] == 9 && ((s[e + 2] << 8) | s[e + 3]) == 5) o->ecm = ((s[e + 4] & 0x1f) << 8) | s[e + 5];
    for (e = 12 + pil; e + 5 <= ln - 4; e += 5 + (((s[e + 3] & 0xf) << 8) | s[e + 4])) {
        unsigned long st = s[e], ep = ((s[e + 1] & 0x1f) << 8) | s[e + 2];
        if (o->nes < 16) o->es[o->nes++] = ep;
        if ((st == 0x02 || st == 0x1b) && !o->vpid) { o->vpid = ep; o->vst = st; }
        if ((st == 0x0f || st == 0x11) && o->num_audio < MAX_AUDIO) {
            o->apid[o->num_audio] = ep;
            o->ast[o->num_audio] = st;
            o->num_audio++;
        }
    }
}

int main(void) {
    unsigned char sec[1100]; unsigned slen, cc = 0; int r, it;
    struct es v1a[] = { { 0x1b, 0x100, 0 }, { 0x0f, 0x110, 0 }, { 0x06, 0x130, 0 } };
    struct es v1a2[] = { { 0x1b, 0x100, 0 }, { 0x0f, 0x110, 0 }, { 0x0f, 0x111, 0 }, { 0x06, 0x130, 0 } };
    struct es v5a[] = { { 0x02, 0x200, 0 }, { 0x0f, 0x210, 0 }, { 0x0f, 0x211, 0 }, { 0x11, 0x212, 0 }, { 0x0f, 0x213, 0 }, { 0x0f, 0x214, 0 } };
    unsigned open1[] = { 0x110 }, open2[] = { 0x110, 0x111 };
    struct svc P;

    /* 1. parse_pmt */
    memset(&P, 0, sizeof P);
    slen = build_pmt(sec, SVC_PN, 0, 1, 0x100, 0x1fff & 0x600, v1a2, 4);
    parse_pmt(sec, slen, &P);
    CHECK(P.vpid == 0x100 && P.vst == 0x1b, "映像 PID・種別");
    CHECK(P.num_audio == 2 && P.apid[0] == 0x110 && P.apid[1] == 0x111 && P.ast[0] == 0x0f, "音声 2 本");
    CHECK(P.pcr == 0x100 && P.ecm == 0x600, "PCR・ECM");
    CHECK(P.nes == 4, "ES の数");
    memset(&P, 0, sizeof P);
    slen = build_pmt(sec, SVC_PN, 0, 1, 0x200, 0x601, v5a, 6);
    parse_pmt(sec, slen, &P);
    CHECK(P.vpid == 0x200 && P.vst == 0x02, "MPEG-2 映像");
    CHECK(P.num_audio == MAX_AUDIO && P.apid[3] == 0x213 && P.ast[2] == 0x11, "音声は MAX_AUDIO まで・stream_type 0x11 も音声");
    /* 壊れたセクション(program_info_length が長さを超える)は音声 0 本 */
    memset(&P, 0, sizeof P);
    slen = build_pmt(sec, SVC_PN, 0, 1, 0x100, 0x600, v1a, 3);
    sec[10] = 0xff; sec[11] = 0xff;
    parse_pmt(sec, slen, &P);
    CHECK(P.num_audio == 0 && P.vpid == 0, "壊れた PMT は音声 0 本");

    /* 2. 以前の解析との同一性(ランダムな PMT 2000 個) */
    srand(1);
    for (it = 0; it < 2000; it++) {
        struct es e[12]; int n = 1 + rand() % 12, k; unsigned ecm = rand() % 3 ? 0x600 + rand() % 16 : 0; struct svc a, b;
        static const unsigned stt[] = { 0x02, 0x1b, 0x0f, 0x11, 0x06, 0x0d, 0x0f, 0x0f };
        for (k = 0; k < n; k++) { e[k].st = stt[rand() % 8]; e[k].pid = 0x100 + rand() % 0x1000; e[k].extra_desc = rand() % 3 ? 0 : rand() % 40; }
        slen = build_pmt(sec, SVC_PN, it & 31, 1, 0x100, ecm, e, n);
        memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
        parse_pmt(sec, slen, &a); old_parse(sec, slen, &b);
        if (a.num_audio != b.num_audio || a.vpid != b.vpid || a.ecm != b.ecm || a.pcr != b.pcr || a.nes != b.nes || (b.vpid && a.vst != b.vst)
            || memcmp(a.apid, b.apid, sizeof(unsigned long) * b.num_audio) || memcmp(a.ast, b.ast, sizeof(unsigned long) * b.num_audio) || memcmp(a.es, b.es, sizeof(unsigned long) * b.nes)) {
            fails++; printf("FAIL: 以前の解析と違う it=%d\n", it); break;
        }
        checks++;
    }

    /* 3. pmt_watch_feed */
    memset(&S, 0, sizeof S); S.pn = SVC_PN; S.pmt = PMT_PID;
    pmt_watch_reset();
    set_opened(open1, 1);
    slen = build_pmt(sec, SVC_PN, 0, 1, 0x100, 0x600, v1a, 3);
    r = feed_section(sec, slen, PMT_PID, (unsigned char *)&cc);
    CHECK(r == 0, "音声が開いている組のままなら反応しない");
    r = feed_section(sec, slen, PMT_PID, (unsigned char *)&cc);
    CHECK(r == 0, "同じ PMT の繰り返しでは反応しない");
    slen = build_pmt(sec, SVC_PN, 1, 1, 0x100, 0x600, v1a2, 4);
    r = feed_section(sec, slen, PMT_PID, (unsigned char *)&cc);
    CHECK(r == 1, "音声が 1 本 → 2 本に増えたら反応する");
    CHECK(pw_new.num_audio == 2 && pw_new.apid[0] == 0x110 && pw_new.apid[1] == 0x111 && pw_new.vpid == 0x100 && pw_new.ecm == 0x600, "pw_new の内容");
    r = feed_section(sec, slen, PMT_PID, (unsigned char *)&cc);
    CHECK(r == 0, "同じ PMT は 1 度しか知らせない(開き直したあとの繰り返し)");
    set_opened(open2, 2);						/* 開き直した */
    slen = build_pmt(sec, SVC_PN, 2, 1, 0x100, 0x600, v1a, 3);
    r = feed_section(sec, slen, PMT_PID, (unsigned char *)&cc);
    CHECK(r == 0, "音声が 2 本 → 1 本に減っても反応しない");
    slen = build_pmt(sec, SVC_PN, 3, 1, 0x100, 0x600, v1a2, 4);
    r = feed_section(sec, slen, PMT_PID, (unsigned char *)&cc);
    CHECK(r == 0, "また 2 本になっても、開いている組に含まれるので反応しない");
    set_opened(open1, 1);
    /* 長いセクション(複数パケット)で増える */
    {
        struct es big[8] = { { 0x1b, 0x100, 120 }, { 0x0f, 0x110, 100 }, { 0x0f, 0x111, 100 }, { 0x06, 0x130, 80 }, { 0x06, 0x138, 60 }, { 0, 0, 0 } };
        slen = build_pmt(sec, SVC_PN, 4, 1, 0x100, 0x600, big, 5);
        CHECK(slen > 184, "複数パケットになる長さ");
        pmt_watch_reset();
        r = feed_section(sec, slen, PMT_PID, (unsigned char *)&cc);
        CHECK(r == 1 && pw_new.num_audio == 2, "複数パケットの PMT でも読める");
    }
    /* 無視すべきもの */
    pmt_watch_reset(); set_opened(open1, 1);
    slen = build_pmt(sec, SVC_PN, 5, 1, 0x100, 0x600, v1a2, 4);
    r = feed_section(sec, slen, PMT_PID + 1, (unsigned char *)&cc);
    CHECK(r == 0, "別の PID は無視");
    slen = build_pmt(sec, SVC_PN + 1, 5, 1, 0x100, 0x600, v1a2, 4);
    r = feed_section(sec, slen, PMT_PID, (unsigned char *)&cc);
    CHECK(r == 0, "別のサービス番号は無視");
    slen = build_pmt(sec, SVC_PN, 5, 0, 0x100, 0x600, v1a2, 4);
    r = feed_section(sec, slen, PMT_PID, (unsigned char *)&cc);
    CHECK(r == 0, "current_next=0 は無視");
    slen = build_pmt(sec, SVC_PN, 5, 1, 0x100, 0x600, v1a2, 4);
    sec[slen - 1] ^= 0x55;
    r = feed_section(sec, slen, PMT_PID, (unsigned char *)&cc);
    CHECK(r == 0, "CRC が合わない PMT は無視");
    {
        unsigned char pk[2][188]; int n;
        slen = build_pmt(sec, SVC_PN, 6, 1, 0x100, 0x600, v1a2, 4);
        n = packetize(sec, slen, PMT_PID, (unsigned char *)&cc, pk, 2);
        pk[0][1] |= 0x80;				/* TEI */
        CHECK(n == 1 && pmt_watch_feed(pk[0], &S) == 0, "TEI のパケットは無視");
        pk[0][1] &= 0x7f; pk[0][3] |= 0x80;		/* スクランブル */
        CHECK(pmt_watch_feed(pk[0], &S) == 0, "スクランブルのパケットは無視");
        pk[0][3] &= 0x3f;
        CHECK(pmt_watch_feed(pk[0], &S) == 1, "正常に戻せば反応する");
    }
    /* 途中から始まる(先頭を取り逃した)続きのパケットだけでは何も起きない */
    pmt_watch_reset(); set_opened(open1, 1);
    {
        unsigned char pk[4][188]; int n;
        struct es big[8] = { { 0x1b, 0x100, 120 }, { 0x0f, 0x110, 100 }, { 0x0f, 0x111, 100 }, { 0x06, 0x130, 80 }, { 0x06, 0x138, 60 } };
        slen = build_pmt(sec, SVC_PN, 7, 1, 0x100, 0x600, big, 5);
        n = packetize(sec, slen, PMT_PID, (unsigned char *)&cc, pk, 4);
        CHECK(n == 3 && pmt_watch_feed(pk[1], &S) == 0, "先頭が無い続きだけでは反応しない");
        CHECK(pmt_watch_feed(pk[2], &S) == 0, "先頭が無い続きだけでは反応しない(2)");
        CHECK(pmt_watch_feed(pk[0], &S) == 0, "先頭だけでは反応しない");
        CHECK(pmt_watch_feed(pk[1], &S) == 0, "先頭と続き 1 つでは反応しない");
        CHECK(pmt_watch_feed(pk[2], &S) == 1, "続きが揃えば反応する");
    }
    /* セッションをまたぐ: reset で前回の CRC を忘れる */
    pmt_watch_reset(); set_opened(open1, 1);
    slen = build_pmt(sec, SVC_PN, 8, 1, 0x100, 0x600, v1a2, 4);
    r = feed_section(sec, slen, PMT_PID, (unsigned char *)&cc);
    CHECK(r == 1, "新しいセッションの最初の PMT で音声が増えていれば反応");

    printf("%s: %d 項目中 %d 失敗\n", fails ? "FAIL" : "OK", checks, fails);
    return fails ? 1 : 0;
}
