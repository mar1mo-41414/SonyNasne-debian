/* nasne-recpt1 — nasne(Debian直起動)の地デジチューナーを、recpt1 互換のコマンドラインで使うためのネイティブツール。libc不使用(静的)。
 *
 *   nasne-recpt1 [--sid <サービスID>] [-v] <UHFチャンネル(13〜62)|--freq MHz> <秒数|-> <出力ファイル|->
 *
 *   秒数 "-" は無期限(SIGTERM/SIGINT/出力側の切断で終了)、出力 "-" は標準出力。
 *   録画ソフト(Mirakurun / tvheadend / EPGStation 等)のチューナーコマンドとして使える。
 *   --b25 / --strip / --device / --lnb など recpt1 のオプションは受け付けて無視する(復号は nasne のファームがB-CASカードで行う)。
 *
 * 動作:
 *   1. ファームの稼働を確認(停止していれば /usr/local/sbin/rc.xcode4 でドライバを再読込)。
 *   2. 復調IC・チューナーを I2C(公式ドライバ経由)で選局し、ロックを待つ。
 *   3. TSパススルー(PSI)ストリームを開き、PAT/PMT から映像・音声・PCR・ECM のPIDを得る(--sid 指定がなければ最初の映像+音声サービス)。
 *   4. B-CASストリームを開いて活性化し、純正と同じ OPEN_SECUREDTS(映像パススルー=元のMPEG-2のまま、B-CASで復号)を開く。
 *   5. 復号済みTS(元画質)を出力。PSIストリームから PAT(元のもの。NITのPIDを含む)と NIT/SDT/EIT/TOT 等のSI(PID 0x10-0x14,0x23,0x24,0x26-0x28)を混ぜる(番組表用)。
 *   6. 終了時(秒数経過・シグナル・出力切断)に必ずストリームをCLOSEしてから終了する(開いたまま終わるとnasneが固まることがある)。
 * SIGKILL への耐性(1.6〜): コマンドライン実行では、起動したプロセスは見張り役になり、実際の受信は子(作業役)が行う。見張り役が SIGKILL で
 *   止められても、作業役は SIGTERM(prctl の PDEATHSIG)を受けて、自分でストリームを閉じて終わる(mirakc が SIGKILL でチューナーのコマンドを
 *   止めても詰まらない)。それでも作業役まで殺されて残ったストリームは、ジャーナル(/tmp/nasne-recpt1-streams-*)を元に、次の起動が閉じる。
 *   --no-supervise で、従来どおり 1 プロセスで動く(ジャーナルは残る)。詳しくは main_c の supervise と jn_sync / jn_recover の説明。
 * 排他: 既定は /tmp/nasne-recpt1.lock を flock(チューナーは1系統のみ。地デジも衛星も同じロック)。
 *   --bs-power: 衛星の初期化で、アンテナ(LNB)給電(約15V)を ON にする。既定は何もしない(CATV・ブースター・分配器には使わない)。OFF は書かない。
 *   --dual-tuner(試験的): 地デジ用 /tmp/nasne-recpt1-T.lock と衛星用 -S.lock に分け、地デジと衛星を同時に使えるようにする。
 *   このとき、使用中のセッションは従来のロック(/tmp/nasne-recpt1.lock)を共有ロック(LOCK_SH)で持つので、
 *   nasne-ledd・nasne-waked・/status が「どれかが使用中」を従来どおり排他ロックの失敗で検知できる。
 * 終了コード: 0=正常、1=エラー(ロック失敗/ストリームが開けない等)、2=使い方、3=チューナー使用中(コマンドライン実行では、CLI_BUSY_WAIT_MS まで待ってから)。
 *
 * ビルド: mipsel-linux-gcc -nostdlib -static -fno-pic -mno-abicalls -mips32r2 -O2 -e __start -o nasne-recpt1 nasne_recpt1.c
 */
#include "jis0208_utf16.inc"      /* gen_jis_table.py で生成。ARIB文字列(サービス名)のUTF-8化に使う */

#define SYS_exit   4001
#define SYS_write  4004
#define SYS_open   4005
#define SYS_close  4006
#define SYS_ioctl  4054
#define SYS_read   4003
#define SYS_nanosleep 4166
#define SYS_creat  4008
#define SYS_lseek  4019
#define SYS_fork   4002
#define SYS_waitpid 4007
#define SYS_execve 4011
#define SYS_chdir  4012
#define SYS_gettimeofday 4078
#define SYS_clock_gettime 4263
#define SYS_flock  4143
#define SYS_rt_sigaction 4194
#define SYS_rename 4038
#define SYS_mkdir  4039
#define SYS_sendmsg 4179
#define SYS_recvmsg 4177
#define SYS_socketpair 4184
#define SYS_kill   4037
#define SYS_getpid 4020
#define SYS_unlink 4010
#define SYS_poll   4188
#define SYS_recv   4175
#define SYS_prctl  4192
#define SYS_getppid 4064

static long sys6(long n, long a, long b, long c, long d, long e, long f) {
    register long v0 __asm__("$2") = n;
    register long a0 __asm__("$4") = a;
    register long a1 __asm__("$5") = b;
    register long a2 __asm__("$6") = c;
    register long a3 __asm__("$7") = d;
    __asm__ volatile(
        ".set push\n.set noat\n"
        "subu $29,$29,32\n"
        "sw %5,16($29)\n"
        "sw %6,20($29)\n"
        "syscall\n"
        "addu $29,$29,32\n"
        ".set pop\n"
        : "+r"(v0), "+r"(a3)
        : "r"(a0), "r"(a1), "r"(a2), "r"(e), "r"(f)
        : "memory", "$1", "$3", "$8", "$9", "$10", "$11", "$12", "$13", "$14", "$15", "$24", "$25", "hi", "lo");
    return a3 ? -v0 : v0;
}
#define sys3(n, a, b, c) sys6(n, a, b, c, 0, 0, 0)

static unsigned long slen(const char *s) { unsigned long n = 0; while (s[n]) n++; return n; }
static void ws(const char *s) { sys3(SYS_write, 1, (long)s, slen(s)); }
static void hex8(unsigned long v) { char b[9]; int i; for (i = 0; i < 8; i++) { int n = (v >> ((7 - i) * 4)) & 0xf; b[i] = n < 10 ? '0' + n : 'a' + n - 10; } b[8] = 0; ws(b); }
static void hex2(unsigned long v) { char b[3]; int n = (v >> 4) & 0xf; b[0] = n < 10 ? '0' + n : 'a' + n - 10; n = v & 0xf; b[1] = n < 10 ? '0' + n : 'a' + n - 10; b[2] = 0; ws(b); }

#define CMD_SDEV_SEND          0x13
#define CMD_SDEV_RECV          0x14
#define CMD_SDEV_OPEN_GENERIC  0x2e
#define CMD_SDEV_CLOSE_GENERIC 0x2f
#define GENERIC_MODE_BCAS      0x400
#define BCAS_CMD_CARD_ID_ACQUIRE 0x4
#define BCAS_CMD_CARDSTATUS    0x20


static unsigned long parse_hex(const char *s) { unsigned long v = 0; for (; *s; s++) { int n = *s >= '0' && *s <= '9' ? *s - '0' : (*s | 32) - 'a' + 10; v = v * 16 + n; } return v; }
static int streq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

#define SIGINT_ 2
#define SIGPIPE_ 13
#define SIGTERM_ 15

static long fd;
static int owner_mode;			/* 1 のとき、このプロセスは系統の担当プロセス (担当プロセス方式) */
static int owner_keep_g;		/* 段階2: 担当が自系統の GENERIC を保持して使い回す */
static int owner_has_g;			/* 担当が GENERIC を保持している (h_g0/h_g1 が有効) */
static volatile int stop_flag;
static volatile int term_flag;		/* SIGINT/SIGTERM を受けた(クライアントの切断=SIGPIPE・書き込みエラーでは立たない) */
static int verbose;
static unsigned long ob_pt[0x484 / 4 + 4], ob_sec[0x9ec / 4 + 4], ob_g[0x208 / 4 + 4], rb[0x230 / 4 + 4], tb[0x1d0 / 4 + 4], ib[0x110 / 4 + 4];
static unsigned char outbuf[0x20000];
static unsigned char dummy[0x1000];
static unsigned char psi[0x8000];
static unsigned long psi_len;

static void dec(unsigned long v) { char b[12]; int i = 11; b[i] = 0; do { b[--i] = '0' + v % 10; v /= 10; } while (v); ws(b + i); }
static void err(const char *m) { sys3(SYS_write, 2, (long)m, slen(m)); }
static void errhex(unsigned long v) { char b[9]; int i; for (i = 0; i < 8; i++) { int n = (v >> ((7 - i) * 4)) & 0xf; b[i] = n < 10 ? '0' + n : 'a' + n - 10; } b[8] = 0; err(b); }
static int logv;     /* --listen のときは常に1: 行程の節目をstderr(ログ)へ出す(固まった箇所の特定用) */
static void lgx(const char *m, unsigned long v);
static void msleep(unsigned long ms) { long ts[2]; ts[0] = ms / 1000; ts[1] = (ms % 1000) * 1000000; sys3(SYS_nanosleep, (long)ts, 0, 0); }
static unsigned long now_ms(void);
/* 経過時間を測る時計。時計合わせ(nasne-time-sync)で飛ばないよう、起動からの時間(CLOCK_MONOTONIC)を使う */
static unsigned long now_ms(void) { long ts[2]; sys3(SYS_clock_gettime, 1, (long)ts, 0); return ts[0] * 1000UL + ts[1] / 1000000; }
static unsigned long wall_ms(void) { long tv[2]; sys3(SYS_gettimeofday, (long)tv, 0, 0); return tv[0] * 1000UL + tv[1] / 1000; }	/* ログの時刻と、ほかのプロセスとファイルで共有する時刻だけ */

static void lgx(const char *m, unsigned long v) {
    if (!logv) return;
    { char b[12]; int i = 11; unsigned long t = wall_ms() % 100000000UL; b[i] = 0; do { b[--i] = '0' + t % 10; t /= 10; } while (t); err("["); err(b + i); err("] "); }
    err(m); err(" "); errhex(v); err("\n");
}
static volatile int last_sig;		/* 最後に受けたシグナル(終了の理由をログに残すため) */
static void on_sig(int s) { last_sig = s; stop_flag = 1; if (s != SIGPIPE_) term_flag = 1; }
static void set_sig(int sig) {
    /* MIPS o32 の kernel sigaction: { unsigned long sa_flags; void *sa_handler; unsigned long sa_mask[4]; } */
    unsigned long sa[6];
    sa[0] = 0; sa[1] = (unsigned long)on_sig; sa[2] = sa[3] = sa[4] = sa[5] = 0;
    sys6(SYS_rt_sigaction, sig, (long)sa, 0, 16, 0, 0);
}

/* ---- ioctl ---- */
static unsigned long ioc(unsigned long *b, unsigned long size, unsigned long cmd, unsigned long tmo) {
    b[0] = size; b[1] = cmd; b[3] = 2; b[0x94 / 4] = tmo;
    sys3(SYS_ioctl, fd, 0x17241724, (long)b);
    return b[3];
}
static void clr(unsigned long *b, unsigned long words) { unsigned long i; for (i = 0; i < words; i++) b[i] = 0; }

/* ---- I2C(ブロック1、公式ドライバ経由。i2cx.c と同じ) ---- */
static unsigned long xfer(unsigned long addr, int wr, unsigned char *d, int n, int stopbit) {
    int i; unsigned char *b = (unsigned char *)ib;
    clr(ib, sizeof(ib) / 4);
    if (wr) for (i = 0; i < n; i++) b[0xa4 + i] = d[i];
    ib[0xe4 / 4] = n; ib[0xe8 / 4] = wr; ib[0xec / 4] = addr; ib[0xf0 / 4] = 675; ib[0xf4 / 4] = 0; ib[0xf8 / 4] = 3375;
    ib[0xfc / 4] = 1; ib[0x100 / 4] = 1; ib[0x104 / 4] = stopbit;
    ioc(ib, 0x110, 0x1b, 2000);
    if (!wr) for (i = 0; i < n; i++) d[i] = b[0xa4 + i];
    return ib[3];
}
static unsigned long dem_w(unsigned char reg, unsigned char v) { unsigned char d[2]; d[0] = reg; d[1] = v; return xfer(0x20, 1, d, 2, 1); }
static unsigned long dem_r(unsigned char reg, unsigned char *out) { unsigned char d[2]; d[0] = reg; if (xfer(0x20, 1, d, 1, 0) != 1) return 0; return xfer(0x20, 0, out, 1, 1); }
static unsigned long tun_w(const unsigned char *bytes, int n) { unsigned char d[96]; int i; d[0] = 0xfe; d[1] = 0xc0; for (i = 0; i < n && i < 90; i++) d[2 + i] = bytes[i]; return xfer(0x20, 1, d, 2 + n, 1); }

static const unsigned char TUNER_INIT[] = {
    0x00,0x02, 0x02,0x21, 0x05,0x00, 0x06,0x14, 0x07,0x0c, 0x0e,0x00, 0x0f,0x00, 0x21,0xa8, 0xc8,0x00, 0xaf,0xa2, 0x1d,0x4a, 0xca,0x05,
    0x2e,0x7e, 0x2d,0x44, 0x1b,0xac, 0xac,0x00, 0x2c,0x01, 0xae,0x03, 0x54,0xe3, 0x56,0x47, 0x55,0x12, 0x09,0x01, 0xa4,0x51, 0xa0,0x0c,
    0xb0,0xc2, 0x57,0x17, 0x6f,0x79, 0x70,0x00, 0x6f,0x78, 0x70,0x00, 0x6f,0x7b, 0x70,0x00, 0x6f,0x7c, 0x70,0x00, 0x6f,0x7a, 0x70,0x00,
    0x1a,0x0d, 0x01,0x01 };

static int fe_ok;
static void fe_init(void) {
    static const unsigned char ff[] = { 0xff }, a[] = { 0x01, 0x01, 0x13, 0x01 }, s1[] = { 0x13, 0x01 }, s2[] = { 0x01, 0x00, 0x13, 0x00 };
    tun_w(ff, 1); msleep(10);
    tun_w(TUNER_INIT, sizeof(TUNER_INIT));
    tun_w(a, 4);
    dem_w(0x01, 0x40); dem_w(0x0e, 0x07); dem_w(0x0f, 0x10); dem_w(0x23, 0x38); dem_w(0x4f, 0xe5);
    tun_w(s1, 2); msleep(30); tun_w(s2, 4); dem_w(0x03, 0xf0);
}
/* UHFチャンネルまたはHz周波数を選局し、ロックを待つ。戻り値 1=ロック */
static unsigned long lock_wait_ms = 4000;
static int fe_tune(unsigned long hz) {
    static const unsigned char on[] = { 0x01, 0x01 }, fin[] = { 0x1a, 0x0d };
    unsigned char pll[16]; unsigned long n, rem, div; int i; unsigned long t0;
    n = hz / 1000000; rem = hz % 1000000; div = 1000000;
    for (i = 0; i < 6; i++) { div >>= 1; n *= 2; if (div < rem) { rem -= div; n += 1; } }
    if (rem > 0x1e84) n++;
    pll[0] = 0x13; pll[1] = 0x00; pll[2] = 0x3b; pll[3] = 0xc0; pll[4] = 0x3b; pll[5] = 0x80; pll[6] = 0x10; pll[7] = 0x95;
    pll[8] = 0x1a; pll[9] = 0x05; pll[10] = 0x11; pll[11] = n & 0xff; pll[12] = 0x12; pll[13] = (n >> 8) & 0xff; pll[14] = 0x13; pll[15] = 0x01;
    tun_w(on, 2); dem_w(0x03, 0x00); dem_w(0x77, 0x03); dem_w(0x71, 0x30); dem_w(0x20, 0x00); dem_w(0x25, 0x00); dem_w(0x23, 0x39);
    tun_w(pll, 16); msleep(31); tun_w(fin, 2);
    dem_w(0x23, 0x38); dem_w(0x47, 0x40); dem_w(0x01, 0x40);
    t0 = now_ms();
    while (now_ms() - t0 < lock_wait_ms && !stop_flag) {
        unsigned char r = 0xff;
        msleep(100);
        if (dem_r(0x80, &r) && (r & 0x88) == 0) return 1;
    }
    return 0;
}

static int fe_tune_quick(unsigned long hz);
static int fe_tune_quick(unsigned long hz) { int r; lock_wait_ms = 1500; r = fe_tune(hz); lock_wait_ms = 4000; return r; }

/* ---- ISDB-S (衛星チューナー) 制御 ---- */
#define DEMOD_S 0x22
#define TUNER_S 0xc6
#define TUNER_S_B 0xc8
#define LO_KHZ 10678000UL
#define XTAL_HZ 16000000UL

static unsigned char shadow_s[8] = { 0x03, 0x13, 0xdc, 0x85, 0x12, 0x01, 0xe6, 0x1e };

static unsigned long dem_s_w(unsigned char reg, unsigned char v) {
    unsigned char d[2]; d[0] = reg; d[1] = v;
    return xfer(DEMOD_S, 1, d, 2, 1);
}

static unsigned long dem_s_r(unsigned char reg, unsigned char *out) {
    unsigned char d[2]; d[0] = reg;
    if (xfer(DEMOD_S, 1, d, 1, 0) != 1) return 0;
    return xfer(DEMOD_S, 0, out, 1, 1);
}

static unsigned long tun_s_w_bit(unsigned char reg, unsigned char mask, unsigned char val) {
    unsigned char new_v = ((~mask & shadow_s[reg]) | (val & mask)) & 0xff;
    shadow_s[reg] = new_v;
    unsigned char d[4];
    d[0] = 0xfe; d[1] = TUNER_S; d[2] = reg; d[3] = new_v;
    return xfer(DEMOD_S, 1, d, 4, 1);
}

static unsigned long tun_s_w_raw(const unsigned char *bytes, int n) {
    unsigned char d[32]; int i;
    d[0] = 0xfe; d[1] = TUNER_S;
    for (i = 0; i < n && i < 28; i++) d[2 + i] = bytes[i];
    return xfer(DEMOD_S, 1, d, 2 + n, 1);
}

/* --bs-power: 衛星の初期化で、アンテナ(LNB)給電を ON にする(既定は触らない)。
 * 純正 dtvtuner は、BS 給電の設定が ON のとき、衛星側の復調 IC(バス1・0x22)の reg 0x14 に 0x20 を書く(OFF は 0x00)。
 * 純正ファームの bsPowerSupplySet で、F 端子の電圧 約14.8V(ON)/0V(OFF)を実測済み(docs/23)。
 * OFF は書かない: BS と CS(dual 時は両方)が同じ LNB を共有し、片方の終了で切ると、もう一方の受信が止まるため。切るのは再起動(電源を入れ直し)。 */
static int bs_power;

static void fe_init_s(void) {
    if (bs_power) dem_s_w(0x14, 0x20);
    static const unsigned char init_tuner[9] = { 0x00, 0x03, 0x13, 0xdc, 0x85, 0x12, 0x01, 0xe6, 0x1e };
    unsigned char c8_init[4];
    c8_init[0] = 0xfe; c8_init[1] = TUNER_S_B; c8_init[2] = 0x02; c8_init[3] = 0x53;
    tun_s_w_raw(init_tuner, 9);
    tun_s_w_bit(1, 0xc0, 0x00);
    tun_s_w_bit(1, 0x0f, 0x03);

    dem_s_w(0x03, 0x01); dem_s_w(0x06, 0x40); dem_s_w(0x07, 0x01); dem_s_w(0x08, 0x00); dem_s_w(0x10, 0xb1);
    dem_s_w(0x11, 0x40); dem_s_w(0x85, 0x7a); dem_s_w(0x8e, 0x05); dem_s_w(0xa3, 0x33); dem_s_w(0xa5, 0xc0);

    xfer(DEMOD_S, 1, c8_init, 4, 1);

    tun_s_w_bit(0, 0x07, 0x00);
    dem_s_w(0x13, 0x80);
    dem_s_w(0x17, 0xff);
}

static void calc_s_pll(unsigned long if_khz, unsigned char *reg2, unsigned char *reg3) {
    unsigned long l28, l24, base, p, target;
    long s1 = 1000, s2 = 0;
    int s0;
    unsigned long n, t0;

    if (if_khz < 1022001UL) {
        l28 = 1; l24 = 0; base = 2;
    } else if (if_khz < 1324577UL) {
        l28 = 1; l24 = 1; base = 2;
    } else if (if_khz < 2046001UL) {
        l28 = 0; l24 = 0; base = 1;
    } else {
        l28 = 0; l24 = 1; base = 1;
    }
    p = 1UL << base;
    target = 10 * p;
    for (s0 = 1; s0 <= 4; s0++) {
        long v = 160 / (1 << s0);
        long diff = v > (long)target ? v - target : (long)target - v;
        long diff_s1 = s1 > (long)target ? s1 - target : (long)target - s1;
        if (diff < diff_s1) {
            s2 = s0 - 1;
            s1 = 160 / (1 << (s2 + 1));
        }
    }
    n = (unsigned long)((1UL << (s2 + 1)) * if_khz * p * 10 / (XTAL_HZ / 1000));
    t0 = n + 5;
    *reg2 = (unsigned char)((t0 / 10) & 0xff);
    *reg3 = (unsigned char)(((l24 << 5) | (l28 << 4) | (s2 << 6) | (t0 / 2560)) & 0xff);
}

static int fe_tune_s(unsigned long if_khz, unsigned long ts_id) {
    unsigned char reg2 = 0, reg3 = 0;
    unsigned long t0;
    calc_s_pll(if_khz, &reg2, &reg3);

    tun_s_w_bit(0, 0x07, 0x03);
    dem_s_w(0x13, 0x00);
    dem_s_w(0x17, 0x00);
    dem_s_w(0xa5, 0x80);
    dem_s_w(0x07, 0x01);
    dem_s_w(0xa6, 0x04);
    dem_s_w(0x03, 0x01);
    dem_s_w(0x0a, 0x00);
    dem_s_w(0x11, 0x00);
    dem_s_w(0x03, 0x01);

    tun_s_w_bit(0, 0xf8, 0x00);
    tun_s_w_bit(3, 0xff, reg3);
    tun_s_w_bit(2, 0xff, reg2);
    tun_s_w_bit(5, 0x04, 0x04);

    msleep(20);
    dem_s_w(0x0a, 0xff);
    dem_s_w(0x11, 0x40);
    dem_s_w(0x03, 0x01);

    if (ts_id) {
        dem_s_w(0x8f, (ts_id >> 8) & 0xff);
        dem_s_w(0x90, ts_id & 0xff);
    }

    t0 = now_ms();
    while (now_ms() - t0 < lock_wait_ms && !stop_flag) {
        unsigned char c3 = 0xff, ea = 0x00;
        msleep(50);
        if (dem_s_r(0xc3, &c3) && dem_s_r(0xea, &ea)) {
            if ((c3 & 0x10) == 0 && (ea & 0x80) != 0) {
                if (ts_id) {
                    dem_s_w(0x8f, (ts_id >> 8) & 0xff);
                    dem_s_w(0x90, ts_id & 0xff);
                    msleep(20);
                }
                return 1;
            }
        }
    }
    return 0;
}
/* ---- ファーム確認・ドライバ再読込 ---- */
/* 異常終了で残ったストリームの後始末のジャーナル(本体は jn_sync / jn_recover。説明もそこ) */
#define JN_MAGIC	0x4e4a4c31UL
#define JN_L		"/tmp/nasne-recpt1-streams-L"
#define JN_T		"/tmp/nasne-recpt1-streams-T"
#define JN_S		"/tmp/nasne-recpt1-streams-S"
static const char *jn_file;			/* いまロックを持っている系統のジャーナル(ロックを持っていなければ 0) */
/* ---- ファーム確認・ドライバ再読込 ---- */
static int fw_alive(void) {
    clr(tb, 0xb0 / 4 + 2);
    if (ioc(tb, 0xb0, 0x103, 2000) != 1) return 0;
    return tb[0xa4 / 4] == 0;
}
static void reload_driver(void) {
    long pid;
    err("nasne-recpt1: ドライバを再読込します\n");
    sys3(SYS_unlink, (long)JN_L, 0, 0); sys3(SYS_unlink, (long)JN_T, 0, 0); sys3(SYS_unlink, (long)JN_S, 0, 0);		/* ドライバを入れ直すと、残っていたストリームも消える。古いハンドルを閉じに行かない */
    if (fd >= 0) sys3(SYS_close, fd, 0, 0);
    pid = sys3(SYS_fork, 0, 0, 0);
    if (pid == 0) {
        char *argv[4]; char *envp[2];
        argv[0] = "sh"; argv[1] = "-c"; argv[2] = "cd /usr/local/sbin && ./rc.xcode4 >/dev/null 2>&1"; argv[3] = 0; envp[0] = "PATH=/sbin:/usr/sbin:/bin:/usr/bin"; envp[1] = 0;
        sys3(SYS_execve, (long)"/bin/sh", (long)argv, (long)envp);
        sys3(SYS_exit, 127, 0, 0);
    }
    if (pid > 0) sys3(SYS_waitpid, pid, 0, 0);
    msleep(2000);
    fd = sys3(SYS_open, (long)"/dev/vixs/xcodedrv", 2, 0);
}

/* ---- ストリーム ---- */
static unsigned long h_pt0, h_pt1, h_sec0, h_sec1, h_g0, h_g1;
static unsigned long prev_pt = 0xff, prev_sec = 0xff;

static int recv_pt(unsigned long tmo, unsigned char **p, unsigned long *sz) {
    unsigned long rv, idx;
    clr(rb, 0x230 / 4);
    rb[0xa4 / 4] = h_pt0; rb[0xa8 / 4] = h_pt1; rb[0xac / 4] = 0x20000; rb[0xbc / 4] = 0x10000; rb[0x144 / 4] = prev_pt;
    rv = ioc(rb, 0x230, 0x14, tmo);
    if (rv != 1) return 0;
    idx = rb[0x13c / 4]; *sz = rb[0xbc / 4];
    if (idx >= 8 || *sz < 188) return 0;
    *p = (unsigned char *)ob_pt[0x1b8 / 4 + idx];
    prev_pt = idx;
    return *p != 0;
}

/* PATとPMTを集める。戻り値: 0=成功
 * BS/CSでは1トランスポンダ(PAT)内に8個以上のサービス(マルチ編成・データ・ES等を含む)が存在するため上限を32とする */
#define MAX_SEC 32
#define MAX_AUDIO 4
static unsigned char sec_buf[MAX_SEC][1100]; static unsigned long sec_have[MAX_SEC]; static unsigned long sec_pid[MAX_SEC], sec_nsec;
struct svc { unsigned long pn, pmt, pcr, ecm, vpid, vst; unsigned long apid[MAX_AUDIO], ast[MAX_AUDIO]; int num_audio; int ok, seg1; unsigned long es[16]; int nes; };      /* seg1: ワンセグ(PMTのPIDが0x1FC8〜0x1FCF)。スクランブルされておらず ECM も無い。SECUREDTS を開くと RECV が rv=0x2f で失敗する(旧ドライバでは固まった)ため、復号ストリームを使わず PSI ストリームから直接出す。es: PMT の全 ES の PID */
static struct svc svcs[MAX_SEC]; static int nsvc;

/* PMT(完全なセクション s、長さ ln = section_length + 3)から、PCR・ECM・映像・音声・全 ES の PID を o に取り出す。
 * discover(最初の選局)と、受信中の PMT 監視(pmt_watch_feed)で共通。壊れたセクション(長さの食い違い)は、音声 0 本として返す。 */
static void parse_pmt(const unsigned char *s, unsigned long ln, struct svc *o) {
    unsigned long pil, e;
    o->ecm = 0; o->vpid = 0; o->vst = 0; o->nes = 0; o->num_audio = 0;
    if (ln < 16) return;
    o->pcr = ((s[8] & 0x1f) << 8) | s[9]; pil = ((s[10] & 0xf) << 8) | s[11];
    if (12 + pil + 4 > ln) return;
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

static void feed(const unsigned char *q) {
    unsigned long pid = ((q[1] & 0x1f) << 8) | q[2], af = (q[3] >> 4) & 3, i; const unsigned char *pl; unsigned long pln;
    if (!(af & 1)) return;
    pl = q + 4; pln = 184;
    if (af & 2) { pl = q + 5 + q[4]; pln = 183 - q[4]; }
    for (i = 0; i < sec_nsec; i++) if (sec_pid[i] == pid) break;
    if (i == sec_nsec) return;
    if (q[1] & 0x40) {
        unsigned long ptr = pl[0], k;
        if (ptr + 1 > pln) return;
        pl += 1 + ptr; pln -= 1 + ptr;
        for (k = 0; k < pln && k < 1100; k++) sec_buf[i][k] = pl[k];
        sec_have[i] = pln < 1100 ? pln : 1100;
    } else if (sec_have[i] && sec_have[i] < 1100) {
        unsigned long k;
        for (k = 0; k < pln && sec_have[i] + k < 1100; k++) sec_buf[i][sec_have[i] + k] = pl[k];
        sec_have[i] += pln;
    }
}
static int sec_complete(unsigned long i) {
    unsigned long ln;
    if (sec_have[i] < 3) return 0;
    ln = (((sec_buf[i][1] & 0xf) << 8) | sec_buf[i][2]) + 3;
    return sec_have[i] >= ln;
}
static int discover(unsigned long want_sid, unsigned long tmo_ms) {
    unsigned long t0 = now_ms(), i, j;
    sec_nsec = 1; sec_pid[0] = 0; sec_have[0] = 0; nsvc = 0;
    int pat_done = 0;
    while (now_ms() - t0 < tmo_ms && !stop_flag) {
        unsigned char *p; unsigned long sz, k;
        if (!recv_pt(500, &p, &sz)) continue;
        for (k = 0; k + 188 <= sz; k += 188) if (p[k] == 0x47) feed(p + k);
        if (!pat_done && sec_complete(0)) {
            unsigned char *s = sec_buf[0]; unsigned long ln = (((s[1] & 0xf) << 8) | s[2]) + 3;
            for (j = 8; j + 4 <= ln - 4 && sec_nsec < MAX_SEC; j += 4) {
                unsigned long pn = (s[j] << 8) | s[j + 1], pid = ((s[j + 2] & 0x1f) << 8) | s[j + 3];
                if (!pn) continue;
                sec_pid[sec_nsec] = pid; sec_have[sec_nsec] = 0; svcs[nsvc].pn = pn; svcs[nsvc].pmt = pid; svcs[nsvc].ok = 0; svcs[nsvc].seg1 = (pid >= 0x1fc8 && pid <= 0x1fcf); nsvc++; sec_nsec++;
            }
            pat_done = 1;
        }
        if (pat_done) {
            int all = 1;
            for (i = 0; i < (unsigned long)nsvc; i++) {
                unsigned char *s; unsigned long ln;
                if (svcs[i].ok) continue;
                if (!sec_complete(i + 1)) { all = 0; continue; }
                s = sec_buf[i + 1]; ln = (((s[1] & 0xf) << 8) | s[2]) + 3;
                parse_pmt(s, ln, &svcs[i]);
                svcs[i].ok = 1;
                if (want_sid && svcs[i].pn == want_sid && svcs[i].vpid && svcs[i].num_audio) return (int)i;
            }
            if (all) {
                for (i = 0; i < (unsigned long)nsvc; i++) if (svcs[i].vpid && svcs[i].num_audio && (want_sid ? svcs[i].pn == want_sid : !svcs[i].seg1)) return (int)i;
                return -1;
            }
        }
    }
    /* 時間切れ: 取れた範囲で選ぶ */
    for (i = 0; i < (unsigned long)nsvc; i++) if (svcs[i].ok && svcs[i].vpid && svcs[i].num_audio && (want_sid ? svcs[i].pn == want_sid : !svcs[i].seg1)) return (int)i;
    return -1;
}

/* ---- 受信中の PMT 監視(開いたあとに音声が増える番組で、増えた音声を出し続ける) ----
 * 復号ストリーム(OPEN_SECUREDTS)は、開く時点の PMT から決めた音声 PID だけを通す。受信したまま番組の境目をまたいで音声が
 * 1 本 → 2 本(解説・副音声つき)に増えても、開き直さない限り、増えた音声は出ない(出力の PMT だけが 2 本に更新される)。
 * mirakc などは番組の開始より前にチューナーを開くので、前の番組が音声 1 本・録る番組が 2 本、という予約録画で必ず起きる(Issue #33)。
 * そこで、PSI ストリームから自分のサービスの PMT を読み続け、まだ開いていない音声 PID が現れたら、復号ストリームだけを開き直す
 * (GENERIC・B-CAS の ACTIVATE はそのまま)。音声が減る・同じ組のままの PMT では何もしない(存在しない PID を開いても支障は無い)。 */
static unsigned long crc32_mpeg(const unsigned char *d, unsigned long n);
static unsigned long opened_apid[MAX_AUDIO]; static int opened_na;		/* いま復号ストリームで開いている音声 PID */
static unsigned char pw_buf[1100]; static unsigned long pw_have, pw_crc; static int pw_have_crc;	/* PMT セクションの組み立て / 最後に評価した PMT の CRC */
static struct svc pw_new;								/* 最後に評価した PMT の内容 */
/* PMT n に、開いていない音声 PID があれば 1 */
static int pmt_audio_new(const struct svc *n) {
    int j, a;
    for (j = 0; j < n->num_audio; j++) {
        for (a = 0; a < opened_na; a++) if (opened_apid[a] == n->apid[j]) break;
        if (a == opened_na) return 1;
    }
    return 0;
}
static void pmt_watch_reset(void) { pw_have = 0; pw_have_crc = 0; }
/* PSI ストリームの TS パケット q(188 バイト)を渡す。自分のサービスの PMT が 1 つ完成し(CRC 一致)、前回と内容が違い、
 * 開いていない音声 PID があれば 1 を返す(内容は pw_new)。それ以外は 0。 */
static int pmt_watch_feed(const unsigned char *q, const struct svc *s) {
    unsigned long pid = ((q[1] & 0x1f) << 8) | q[2], af = (q[3] >> 4) & 3, pln, ln, crc, k; const unsigned char *pl;
    if (q[0] != 0x47 || pid != s->pmt || (q[1] & 0x80) || (q[3] & 0xc0) || !(af & 1)) return 0;
    pl = q + 4; pln = 184;
    if (af & 2) { if (q[4] > 183) return 0; pl = q + 5 + q[4]; pln = 183 - q[4]; }
    if (q[1] & 0x40) {									/* セクションの先頭 */
        unsigned long ptr = pl[0];
        if (pln < 1 || ptr + 1 > pln) { pw_have = 0; return 0; }
        pl += 1 + ptr; pln -= 1 + ptr;
        for (k = 0; k < pln; k++) pw_buf[k] = pl[k];
        pw_have = pln;
    } else if (pw_have && pw_have + pln <= sizeof(pw_buf)) {				/* 続き */
        for (k = 0; k < pln; k++) pw_buf[pw_have + k] = pl[k];
        pw_have += pln;
    } else return 0;
    if (pw_have < 3) return 0;
    ln = (((pw_buf[1] & 0xf) << 8) | pw_buf[2]) + 3;
    if (ln < 16 || ln > sizeof(pw_buf)) { pw_have = 0; return 0; }
    if (pw_have < ln) return 0;
    pw_have = 0;
    if (pw_buf[0] != 0x02 || !(pw_buf[5] & 1) || (((unsigned long)pw_buf[3] << 8) | pw_buf[4]) != s->pn) return 0;		/* PMT・現在有効・自分のサービス */
    crc = crc32_mpeg(pw_buf, ln - 4);
    if (crc != (((unsigned long)pw_buf[ln - 4] << 24) | ((unsigned long)pw_buf[ln - 3] << 16) | ((unsigned long)pw_buf[ln - 2] << 8) | pw_buf[ln - 1])) return 0;
    if (pw_have_crc && crc == pw_crc) return 0;						/* 前回と同じ PMT(PMT は繰り返し届く) */
    pw_crc = crc; pw_have_crc = 1;
    parse_pmt(pw_buf, ln, &pw_new);
    return pmt_audio_new(&pw_new);
}

static void set(unsigned long off, unsigned long v) { ob_sec[off / 4] = v; }
/* B-CAS カードは1枚で、ACTIVATE(カードの初期化)は系統をまたいで共有される。地デジと衛星を同時に開始すると、
 * ACTIVATE が失敗する(rv=2。Issue #12)ので、B-CAS ストリームを開く~OPEN_SECUREDTS までを、プロセス間で直列にする。
 * さらに、先に始めたセッションが最初の鍵(ECM→Ks)を得るまで(=最初の映像/音声のパケットが出るまで。最大 BCAS_HOLD_MS)は、ロックを持ち続ける。
 * 後のセッションが先に ACTIVATE すると、カードが忙しくて rv=2 で失敗し、その再試行が連続して、先着側の最初の ECM の応答まで
 * 遅らせて、両方の立ち上がりが遅れる(共倒れ。Issue #12 の monutetsu さんの解析)ため。 */
#define BCAS_HOLD_MS	4000
#define LOCK_BCAS	"/tmp/nasne-recpt1-bcas.lock"
static long bcas_lockfd = -1;
static void bcas_lock(void) {
    unsigned long w;
    bcas_lockfd = sys3(SYS_open, (long)LOCK_BCAS, 0x100 | 2, 0644);
    if (bcas_lockfd < 0) return;
    for (w = 0; w < 20000; w += 50) {                                 /* 最大20秒待つ(別の系統の開始処理は、通常1〜3秒) */
        if (sys3(SYS_flock, bcas_lockfd, 2 | 4, 0) >= 0) { if (w) lgx("bcas lock waited ms", w); return; }
        msleep(50);
    }
    lgx("bcas lock timeout", 0);
}
static void bcas_unlock(void) {
    if (bcas_lockfd >= 0) { sys3(SYS_close, bcas_lockfd, 0, 0); bcas_lockfd = -1; }
}
static int open_streams_inner(struct svc *s, int is_sat);
static int open_streams(struct svc *s, int is_sat) {
    int r;
    bcas_lock();
    r = open_streams_inner(s, is_sat);
    if (r < 0) bcas_unlock();      /* 成功時は、最初の映像/音声のパケットが出るまで(最大 BCAS_HOLD_MS)ロックを持ち続ける(session() で解放) */
    return r;
}
/* ---- GENERIC を 1 本にして両方の担当で共有する(試作) ----
 * もう一方の系統が受信している最中に ACTIVATE すると、SendStream の中で戻らなくなることがある(Issue #12 の課題①。docs/11)。
 * 系統ごとに GENERIC を持つと、片方の受信中にもう片方が ACTIVATE する場面が残るので、待ち受けの親が、まだ何も受信して
 * いないときに GENERIC を 1 本だけ開いて ACTIVATE し、閉じずに持ち続ける。担当は SG_FILE のハンドルで復号ストリームを
 * 開くだけで、ACTIVATE も GENERIC の開閉もしない(別のプロセス・別の fd から ACTIVATE 済みのハンドルで復号できることは
 * docs/11「GENERIC ストリームの使い回し」で確認済み)。親が持っていないとき(ドライバの準備がまだ、など)は、従来どおり
 * 担当が自分の GENERIC を使う。
 * 作り直し(fork の --shared-generic から移植): どれか 1 つの GENERIC を閉じるとカードの活性化が全体で失われ、その GENERIC は
 * ACTIVATE し直しても戻らない。担当は、SG_REACT_MS たっても映像・音声が出ない(または OPEN_SECUREDTS が失敗した)とき、
 * SG_BAD を作って親に SIGUSR1 を送る。親は GENERIC を閉じて開き直し、ACTIVATE して、世代を進めて SG_FILE を書き直す。
 * 担当は新しい世代を待って、復号ストリームを開き直す。ただし、もう一方の系統が同じ世代で今映っていれば、GENERIC は
 * 壊れていない(電波・契約・局の組み合わせなど別の原因)とみて作り直さない(作り直すと映っている他方まで止まるため)。
 * 親は、要求を担当へ渡す前にも点検し、ファームが止まっていれば fd を閉じる(担当がドライバを入れ直せるように)。 */
#define SIGUSR1_	16		/* MIPS */
#define SG_FILE		"/tmp/nasne-recpt1-sg"		/* ハンドル 2 つ・親の PID・世代(unsigned long × 4) */
#define SG_BAD		"/tmp/nasne-recpt1-sg.bad"	/* 担当 → 親: 作り直してほしい */
#define SG_AV_T		"/tmp/nasne-recpt1-sg-av-T"	/* 映像・音声が流れている間、1 秒おきに「時刻・世代」を書く */
#define SG_AV_S		"/tmp/nasne-recpt1-sg-av-S"
#define SG_REACT_MS	3000
static unsigned long sg_h0, sg_h1, sg_pid, sg_no;	/* 親: 自分が持つもの。担当: SG_FILE から読んだもの */
static long sg_fd = -1;					/* 親が GENERIC を開いた fd */
static volatile int sg_regen_flag;			/* 親: 担当から SIGUSR1 を受けた */
static int sg_using, sg_regen_tried;			/* 担当: このセッションは共有の GENERIC を使っている / 作り直しを頼んだ */
static unsigned long sg_av_ms;
static int other_band_busy(int is_sat);
static int dual_mode;
/* ---- 異常終了で残ったストリームの後始末(ジャーナル) ----
 * SIGKILL・OOM キラーなどで死んだプロセスは、開いていたストリーム(PSI・復号・自分で開いた GENERIC)を閉じられず、ファーム側に残る。
 * 残ると、次の PSI ストリームが開けず、全チャンネルが受信できなくなる(再起動でしか戻らない)。ハンドルは「開いたプロセスのユーザー空間の
 * 対応」と組なので、後から別のプロセスが閉じるのは本来の使い方ではないが、検証はデバイス全体で行われ、閉じ自体は通る(設計書 §3.5)。
 * そこで、ストリームを開く・閉じるたびに、いまのハンドルをジャーナルへ書く(系統のロックを持っている間だけ。1 系統につき 1 ファイル)。
 * 次に同じロックを取ったプロセスは、ジャーナルの書き手がもう生きていなければ、ほかのストリームを開く前に、残りを閉じる(jn_recover)。
 * 担当プロセスが保持し続ける GENERIC・親が持つ共有の GENERIC はジャーナルに入れない(それらは別の仕組みで扱う)。 */
static void jn_sync(void) {			/* いま持っているハンドルをジャーナルへ。何も持っていなければジャーナルを消す */
    unsigned long v[8]; long f; int own_g = !sg_using && !owner_keep_g && (h_g0 || h_g1);
    if (!jn_file) return;
    v[0] = JN_MAGIC; v[1] = (unsigned long)sys3(SYS_getpid, 0, 0, 0);
    v[2] = h_pt0; v[3] = h_pt1; v[4] = h_sec0; v[5] = h_sec1; v[6] = own_g ? h_g0 : 0; v[7] = own_g ? h_g1 : 0;
    if (!(v[2] || v[3] || v[4] || v[5] || v[6] || v[7])) { sys3(SYS_unlink, (long)jn_file, 0, 0); return; }
    f = sys3(SYS_open, (long)jn_file, 0x301, 0644);		/* MIPS の O_WRONLY|O_CREAT|O_TRUNC */
    if (f < 0) return;
    sys3(SYS_write, f, (long)v, sizeof(v)); sys3(SYS_close, f, 0, 0);
}
static void jn_recover(void) {			/* ロックを取った直後(ドライバの fd を開いてファームを確かめたあと、ほかのストリームを開く前)に呼ぶ */
    unsigned long v[8]; long f, n;
    if (!jn_file) return;
    f = sys3(SYS_open, (long)jn_file, 0, 0);
    if (f < 0) return;
    n = sys3(SYS_read, f, (long)v, sizeof(v)); sys3(SYS_close, f, 0, 0);
    if (n != sizeof(v) || v[0] != JN_MAGIC) { sys3(SYS_unlink, (long)jn_file, 0, 0); return; }
    if (v[1] == (unsigned long)sys3(SYS_getpid, 0, 0, 0) || sys3(SYS_kill, (long)v[1], 0, 0) >= 0) return;		/* 書き手は自分、または、まだ生きている */
    err("nasne-recpt1: 前回の異常終了で残ったストリームを閉じます\n");
    msleep(1000);		/* 殺された直後に次が始まると、閉じても受信が止まることがあった(実機。間隔なしの連続 SIGKILL で再現。1 秒空けると 8/8 回復)。終了処理が落ち着くのを待つ */
    lgx("recover: stale sec", v[4]); lgx("recover: stale pt", v[2]); lgx("recover: stale generic", v[6]);
    if (v[4] || v[5]) { clr(tb, 0xb4 / 4 + 2); tb[0xa4 / 4] = v[4]; tb[0xa8 / 4] = v[5]; ioc(tb, 0xb4, 0x11, 5000); }
    if (v[2] || v[3]) { clr(tb, 0xb4 / 4 + 2); tb[0xa4 / 4] = v[2]; tb[0xa8 / 4] = v[3]; ioc(tb, 0xb4, 0x11, 5000); }
    if (v[6] || v[7]) { clr(tb, 0xb4 / 4 + 2); tb[0xa4 / 4] = v[6]; tb[0xa8 / 4] = v[7]; tb[0xb0 / 4] = 0x400; ioc(tb, 0xb4, 0x2f, 5000); }
    sys3(SYS_unlink, (long)jn_file, 0, 0);
}
static void sg_file_write(void) {
    unsigned long v[4]; long f;
    v[0] = sg_h0; v[1] = sg_h1; v[2] = (unsigned long)sys3(SYS_getpid, 0, 0, 0); v[3] = sg_no;
    f = sys3(SYS_open, (long)SG_FILE ".tmp", 0x301, 0644);	/* MIPS の O_WRONLY|O_CREAT|O_TRUNC */
    if (f < 0) return;
    sys3(SYS_write, f, (long)v, sizeof(v)); sys3(SYS_close, f, 0, 0);
    sys3(SYS_rename, (long)SG_FILE ".tmp", (long)SG_FILE, 0);
}
static int sg_file_read(void) {		/* 親が生きていて共有の GENERIC を持っていれば、sg_h0/sg_h1/sg_pid/sg_no を更新して 1 */
    unsigned long v[4]; long f = sys3(SYS_open, (long)SG_FILE, 0, 0), n;
    if (f < 0) return 0;
    n = sys3(SYS_read, f, (long)v, sizeof(v)); sys3(SYS_close, f, 0, 0);
    if (n != sizeof(v) || !(v[0] || v[1]) || sys3(SYS_kill, (long)v[2], 0, 0) < 0) return 0;
    sg_h0 = v[0]; sg_h1 = v[1]; sg_pid = v[2]; sg_no = v[3];
    return 1;
}
static int sg_activate(void) {		/* 親: いまの fd で GENERIC を開いて ACTIVATE する。成功で 0 */
    unsigned long rv, i; int tries;
    clr(ob_g, 0x208 / 4 + 2); ob_g[0xac / 4] = 0x400; ob_g[0xb0 / 4] = 0x1000;
    rv = ioc(ob_g, 0x208, 0x2e, 2000);
    if (rv != 1) { lgx("single generic: open GENERIC rv", rv); return -1; }
    sg_h0 = ob_g[0xa4 / 4]; sg_h1 = ob_g[0xa8 / 4];
    for (tries = 0; tries < 5; tries++) {
        if (tries) msleep(500 * tries);
        clr(tb, 0x1d0 / 4 + 2);
        tb[0xa4 / 4] = sg_h0; tb[0xa8 / 4] = sg_h1; tb[0xac / 4] = 0; tb[0xb0 / 4] = 0x10; tb[0xc4 / 4] = (unsigned long)dummy; tb[0xcc / 4] = 0;
        tb[0xd4 / 4] = 0x400; tb[0xd8 / 4] = 1; tb[0xdc / 4] = 1;
        rv = ioc(tb, 0x1d0, 0x13, 2000);
        if (rv == 1) break;
        lgx("single generic: ACTIVATE rv", rv);
    }
    if (rv != 1) {
        clr(tb, 0xb4 / 4 + 2); tb[0xa4 / 4] = sg_h0; tb[0xa8 / 4] = sg_h1; tb[0xb0 / 4] = 0x400; ioc(tb, 0xb4, 0x2f, 5000);
        sg_h0 = sg_h1 = 0; return -1;
    }
    for (tries = 0, i = 0; tries < 6; tries++) {
        clr(rb, 0x230 / 4);
        rb[0xa4 / 4] = sg_h0; rb[0xa8 / 4] = sg_h1; rb[0xac / 4] = 0; rb[0xb0 / 4] = 0x10; rb[0xb4 / 4] = (unsigned long)dummy; rb[0xbc / 4] = sizeof(dummy);
        if (ioc(rb, 0x230, 0x14, 1000) == 1 && (rb[0x130 / 4] & 0x400)) { i = 1; break; }
        if (rb[0x130 / 4] & 0x400) { i = 1; break; }
    }
    if (!i) err("警告: B-CAS活性化イベントを確認できないまま続行\n");
    return 0;
}
/* もう一方の系統が受信している最中に ACTIVATE すると、SendStream の中で戻らなくなることがある。作り直し(閉じて開き直して ACTIVATE)は、
 * 頼んだ系統のほかに受信している系統が無いときだけ行う。頼んだ系統は自分のロックを持っているので、2 系統とも使用中なら断る
 * (担当は頼む前にも確かめるが、その後でもう一方が始まった場合の備え)。まだ共有の GENERIC が無いときに新しく作るのは、
 * どの系統も受信していないときだけ。(2026-11-19、nasne2 で、もう一方の系統が raw を受信中に作り直して、親が D 状態になった) */
static void sg_check(void) {		/* 親: 起動時・要求を担当へ渡す前・SIGUSR1 のあとに呼ぶ。共有の GENERIC が無いか壊れていれば(作り)直す */
    long b, save = fd; int rebuilding = 0;
    if (sg_fd >= 0) {
        fd = sg_fd;
        b = sys3(SYS_open, (long)SG_BAD, 0, 0);
        if (b < 0 && fw_alive()) { fd = save; return; }		/* 使える */
        if (b >= 0) {
            sys3(SYS_close, b, 0, 0);
            if (other_band_busy(0) && other_band_busy(1)) {     /* 2 系統とも受信中: 作り直さない */
                lgx("single generic: both bands busy, do not rebuild", sg_h0);
                sys3(SYS_unlink, (long)SG_BAD, 0, 0); fd = save; return;
            }
        }
        rebuilding = 1;
        lgx(b >= 0 ? "single generic: rebuild (requested by a session)" : "single generic: rebuild (fw not alive)", sg_h0);
        sys3(SYS_unlink, (long)SG_FILE, 0, 0);
        if (fw_alive()) { clr(tb, 0xb4 / 4 + 2); tb[0xa4 / 4] = sg_h0; tb[0xa8 / 4] = sg_h1; tb[0xb0 / 4] = 0x400; ioc(tb, 0xb4, 0x2f, 5000); }
        sys3(SYS_close, sg_fd, 0, 0); sg_fd = -1; sg_h0 = sg_h1 = 0;
    }
    sys3(SYS_unlink, (long)SG_BAD, 0, 0);
    if (!rebuilding && (other_band_busy(0) || other_band_busy(1))) { fd = save; return; }     /* 新しく作るのは、どの系統も受信していないときだけ。次の要求の前にまた試す */
    sg_fd = fd = sys3(SYS_open, (long)"/dev/vixs/xcodedrv", 2, 0);
    if (sg_fd < 0 || !fw_alive()) {		/* ファームが止まっていれば、fd を持たない(担当がドライバを入れ直せるように)。次の要求の前にまた試す */
        lgx("single generic: driver or fw not available, not sharing this time", 0);
        if (sg_fd >= 0) sys3(SYS_close, sg_fd, 0, 0);
        sg_fd = -1; fd = save; return;
    }
    bcas_lock();
    if (sg_activate() < 0) { bcas_unlock(); sys3(SYS_close, sg_fd, 0, 0); sg_fd = -1; fd = save; return; }
    bcas_unlock();
    sg_no++; sg_file_write();
    lgx("single generic: opened and activated by parent", sg_h0);
    lgx("single generic: generation", sg_no);
    fd = save;
}
static void on_sg_usr1(int s) { (void)s; sg_regen_flag = 1; }
static int sg_regen(const char *why) {	/* 担当: 親に作り直してもらい、新しい世代を待つ。変わったら 1 */
    unsigned long old = sg_no, w; long b;
    err("共有の GENERIC が使えない: "); err(why); err("。作り直してもらう\n");
    bcas_unlock();				/* 親が ACTIVATE するときに B-CAS のロックを取る */
    b = sys3(SYS_open, (long)SG_BAD, 0x100 | 1, 0644);
    if (b >= 0) sys3(SYS_close, b, 0, 0);
    if (sg_pid) sys3(SYS_kill, (long)sg_pid, SIGUSR1_, 0);
    for (w = 0; w < 5000 && !stop_flag; w += 100) { msleep(100); if (sg_file_read() && sg_no != old) { lgx("single generic: new handle", sg_h0); return 1; } }
    lgx("single generic: no new handle", 0);
    return 0;
}
static void sg_av_beat(int is_sat) {
    unsigned long v[2], t = wall_ms(); long f;
    if (!sg_using || (sg_av_ms && t - sg_av_ms < 1000)) return;
    sg_av_ms = t; v[0] = t; v[1] = sg_no;
    f = sys3(SYS_open, (long)(is_sat ? SG_AV_S : SG_AV_T), 0x301, 0644);
    if (f < 0) return;
    sys3(SYS_write, f, (long)v, sizeof(v)); sys3(SYS_close, f, 0, 0);
}
static int sg_other_av_ok(int is_sat) {	/* もう一方の系統が、同じ世代の共有の GENERIC で、2 秒以内に映像・音声を出していれば 1 */
    unsigned long v[2]; long f, n;
    if (!sg_using || !other_band_busy(is_sat)) return 0;
    f = sys3(SYS_open, (long)(is_sat ? SG_AV_T : SG_AV_S), 0, 0);
    if (f < 0) return 0;
    n = sys3(SYS_read, f, (long)v, sizeof(v)); sys3(SYS_close, f, 0, 0);
    return n == sizeof(v) && (long)(wall_ms() - v[0]) < 2000 && v[1] == sg_no;
}
static int open_secured(struct svc *s, int is_sat, int allow_regen);
static int h264_mode;		/* --h264: 本体の専用回路で H.264 に変換して出す(既定は放送の映像のまま) */
static int h264_prog;		/* --h264-progressive: プログレッシブにして、GOP ごとに IDR を入れる(既定は放送のインターレースのまま) */
static unsigned long h264_bps = 8000000;	/* --h264-bitrate: 映像の目標ビットレート(bit/s) */
#define H264_BPS_MIN 1000000UL
#define H264_BPS_MAX 10000000UL
/* URL の progressive= / bitrate= / size= で、受信ごとに変えられる画質。書かれなければ起動時の指定(h264_prog / h264_bps)と、放送のままの大きさ */
struct h264_q { unsigned long prog, bps, hd720; };
static int h264_720;		/* 1=1280x720 に縮める */
static unsigned long h264_port;	/* --h264-listen: このポートに来た要求だけ H.264 で返す(--listen のポートは放送の映像のまま) */
static int open_streams_inner(struct svc *s, int is_sat) {
    unsigned long rv, i; int tries;
    /* B-CAS ジェネリックストリーム */
    if (sg_file_read()) {     /* 親が持つ 1 本を使う。ACTIVATE も GENERIC の開閉もしない。担当に限らず、コマンドラインの起動なども
                                 * (自分の GENERIC を開いて閉じると、共有の 1 本の活性化まで失われるため。--shared-generic と同じ) */
        sg_using = 1; h_g0 = sg_h0; h_g1 = sg_h1; owner_has_g = 0;
        lgx("open_streams: single shared GENERIC (parent), skip ACTIVATE", h_g0);
        if (!logv) err("共有の GENERIC を使う(ACTIVATE しない)\n");
        return open_secured(s, is_sat, 1);
    }
    if (owner_keep_g && owner_has_g) {
        lgx("open_streams: GENERIC reuse by owner", h_g0);	/* 段階2: 開き直さず、保持中の GENERIC に対して ACTIVATE から入る */
    } else {
        clr(ob_g, 0x208 / 4 + 2); ob_g[0xac / 4] = 0x400; ob_g[0xb0 / 4] = 0x1000;
        rv = ioc(ob_g, 0x208, 0x2e, 2000);
        if (rv != 1) { err("B-CASストリームを開けない rv="); errhex(rv); err("\n"); return -1; }
        h_g0 = ob_g[0xa4 / 4]; h_g1 = ob_g[0xa8 / 4];
        jn_sync();
        if (owner_keep_g) { owner_has_g = 1; lgx("open_streams: GENERIC opened, owner keeps it", h_g0); }
    }
    clr(tb, 0x1d0 / 4 + 2);
    tb[0xa4 / 4] = h_g0; tb[0xa8 / 4] = h_g1; tb[0xac / 4] = 0; tb[0xb0 / 4] = 0x10; tb[0xc4 / 4] = (unsigned long)dummy; tb[0xcc / 4] = 0;
    tb[0xd4 / 4] = 0x400; tb[0xd8 / 4] = 1; tb[0xdc / 4] = 1;
    rv = ioc(tb, 0x1d0, 0x13, 2000);
    for (tries = 0; rv != 1 && tries < 4; tries++) {                  /* 失敗したら、少し待って再試行(最大3回) */
        err("B-CAS ACTIVATE失敗 rv="); errhex(rv); err("。再試行\n");
        msleep(500 * (tries + 1));                                  /* 再試行の間隔を広げる(500, 1000, 1500, 2000ms): カードへの連射が、先着側の ECM の応答を遅らせるため */
        clr(tb, 0x1d0 / 4 + 2);
        tb[0xa4 / 4] = h_g0; tb[0xa8 / 4] = h_g1; tb[0xac / 4] = 0; tb[0xb0 / 4] = 0x10; tb[0xc4 / 4] = (unsigned long)dummy; tb[0xcc / 4] = 0;
        tb[0xd4 / 4] = 0x400; tb[0xd8 / 4] = 1; tb[0xdc / 4] = 1;
        rv = ioc(tb, 0x1d0, 0x13, 2000);
    }
    if (rv != 1) { err("B-CAS ACTIVATE失敗 rv="); errhex(rv); err("\n"); return -1; }
    for (tries = 0, i = 0; tries < 6 && !stop_flag; tries++) {                 /* ACTIVATEDイベントを待つ */
        clr(rb, 0x230 / 4);
        rb[0xa4 / 4] = h_g0; rb[0xa8 / 4] = h_g1; rb[0xac / 4] = 0; rb[0xb0 / 4] = 0x10; rb[0xb4 / 4] = (unsigned long)dummy; rb[0xbc / 4] = sizeof(dummy);
        if (ioc(rb, 0x230, 0x14, 1000) == 1 && (rb[0x130 / 4] & 0x400)) { i = 1; break; }
        if (rb[0x130 / 4] & 0x400) { i = 1; break; }
    }
    if (!i) err("警告: B-CAS活性化イベントを確認できないまま続行\n");
    return open_secured(s, is_sat, 1);
}
/* 復号ストリーム(OPEN_SECUREDTS)だけを開く(GENERIC・ACTIVATE は済んでいる前提)。open_streams_inner の後半。
 * allow_regen=0: 失敗しても共有の GENERIC の作り直しを頼まない(受信中の音声の組の変更で開き直すとき。作り直すと他方の系統まで止まる) */
static int open_secured(struct svc *s, int is_sat, int allow_regen) {
    unsigned long rv;
    /* 復号ストリーム: 純正の既定値(映像パススルー設定)+番組ごとのPID */
    int na = s->num_audio > 0 ? s->num_audio : 1;
    int a;
    if (na > MAX_AUDIO) na = MAX_AUDIO;
    lgx("open_streams na", (unsigned long)na);
    for (a = 0; a < na; a++) {
        lgx("open_streams apid", s->apid[a]);
    }
    clr(ob_sec, 0x9ec / 4 + 2);
    set(0xb4, h_g0); set(0xb8, h_g1); set(0xbc, h_pt0); set(0xc0, h_pt1);
    set(0xac, 0x8204141); set(0xb0, 0x80006); set(0xcc, is_sat ? 1 : 0); set(0xd4, 1);
    set(0xd8, s->vpid); set(0xdc, s->vpid); set(0xe0, 0); set(0xe4, 0x1e8480); set(0xe8, 0x1e); set(0xec, 0x2d0); set(0xf0, 0x1e0);
    set(0xf4, na); set(0xf8, is_sat ? 1 : 0);
    for (a = 0; a < na; a++) {
        set(0x100 + a * 4, s->apid[a]);
        set(0x110 + a * 4, s->apid[a]);
    }
    set(0x120, 0x10000); set(0x12c, 0x2dc6c0);
    set(0x134, 0x300d8); set(0x138, 0x30); set(0x13c, s->pcr); set(0x140, 0x900000); set(0x144, 2); set(0x148, 3);
    set(0x160, s->pn); set(0x178, s->ecm); set(0x184, 1); set(0x194, s->pn); set(0x19c, 0x40);
    set(0x1a0, 1 + na); set(0x1a4, s->vpid); set(0x204, s->ecm); set(0x264, s->vst);
    for (a = 0; a < na; a++) {
        set(0x1a8 + a * 4, s->apid[a]);
        set(0x208 + a * 4, s->ecm);
        set(0x268 + a * 4, s->ast[a]);
    }
    set(0x608, 0x21); set(0x67c, 0x10000); set(0x698, 0x30000); set(0x894, 0xc); set(0x898, 0x5b8d80); set(0x8a8, 0x2ee00); set(0x8ac, 0xbb80);
    set(0x8b0, 2); set(0x8b4, 0x400); set(0x924, 2); set(0x940, 0xf03); set(0x950, 0x1e8480); set(0x954, 2); set(0x958, 3);
    set(0x964, 0x1e8480); set(0x968, 2); set(0x96c, 3); set(0x978, 1); set(0x980, 2);
    if (h264_mode) {		/* 純正の「ストリーム2」の値との差分(docs/12 §3、Issue #33)。H.264 8Mbps。解像度とインターレースは入力に従う */
        set(0xb0, 0x80002); set(0xe0, 9); set(0xe4, h264_bps); set(0xe8, 60); set(0x12c, h264_bps / 2 * 3);
        set(0x138, 0x10); set(0x140, 0xd00000); set(0x144, 3); set(0x148, 4);
        set(0x608, 0); set(0x67c, 0); set(0x898, 0); set(0x924, 0); set(0x940, 0x503); set(0x94c, 1);
        set(0x950, h264_bps); set(0x954, 3); set(0x958, 4); set(0x964, 3000000); set(0x968, 3); set(0x96c, 4);
        if (h264_720) { set(0xec, 1280); set(0xf0, 720); set(0x94c, 0); }	/* 0x94c: 0=上の大きさにする、1=入力の大きさのまま */
        if (h264_prog) { set(0x608, 1); set(0x924, 2); }	/* 0x608 bit0: GOP ごとに IDR(FORCEIDR)。0x924: プログレッシブ */
    }
    rv = ioc(ob_sec, 0x9ec, 0x30, 2000);
    lgx("open_streams SECUREDTS rv", rv);
    if (rv != 1) { err("復号ストリーム(OPEN_SECUREDTS)を開けない rv="); errhex(rv); err("\n");
        if (allow_regen && sg_using && !sg_regen_tried) { sg_regen_tried = 1;
            if (dual_mode && other_band_busy(is_sat)) err("もう一方の系統が受信中なので、共有の GENERIC を作り直さない\n");     /* 受信中の ACTIVATE を避ける */
            else if (sg_regen("OPEN_SECUREDTS")) return open_streams_inner(s, is_sat); }
        return -1;
    }
    h_sec0 = ob_sec[0xa4 / 4]; h_sec1 = ob_sec[0xa8 / 4];
    opened_na = na; for (a = 0; a < na; a++) opened_apid[a] = s->apid[a];		/* 受信中の PMT 監視(pmt_watch_feed)が、開いていない音声 PID を見分けるため */
    jn_sync();
    return 0;
}
static void close_streams_ex2(int keep_g) {
    bcas_unlock();
    lgx("close_streams: sec", h_sec0);
    clr(tb, 0xb4 / 4 + 2);
    if (h_sec0 || h_sec1) { clr(tb, 0xb4 / 4 + 2); tb[0xa4 / 4] = h_sec0; tb[0xa8 / 4] = h_sec1; ioc(tb, 0xb4, 0x11, 5000); h_sec0 = h_sec1 = 0; }
    lgx("close_streams: pt", h_pt0);
    if (h_pt0 || h_pt1) { clr(tb, 0xb4 / 4 + 2); tb[0xa4 / 4] = h_pt0; tb[0xa8 / 4] = h_pt1; ioc(tb, 0xb4, 0x11, 5000); h_pt0 = h_pt1 = 0; }
    lgx("close_streams: generic", h_g0);
    if (sg_using) { h_g0 = h_g1 = 0; return; }		/* 共有の GENERIC は親のもの。閉じない */
    if (!keep_g && (h_g0 || h_g1)) { clr(tb, 0xb4 / 4 + 2); tb[0xa4 / 4] = h_g0; tb[0xa8 / 4] = h_g1; tb[0xb0 / 4] = 0x400; ioc(tb, 0xb4, 0x2f, 5000); h_g0 = h_g1 = 0; }
}
static void close_streams_ex(int keep_g) { close_streams_ex2(keep_g); jn_sync(); }
static void close_streams(void) { close_streams_ex(0); }
/* セッション内の後始末用: 担当が GENERIC を保持する場合は GENERIC を閉じず、SECUREDTS/PSI だけ閉じる */
static void close_streams_session(void) { close_streams_ex(owner_keep_g ? 1 : 0); }

/* 地デジ・衛星ともに復号ストリーム(OPEN_SECUREDTS)に正規PMT(Version 0, CA記述子除去済み)が含まれるため、
 * PSIストリームから元PMTを混ぜると二重混入(CCエラーおよび未復号CA記述子による暗号化誤認)が生じる。
 * PMTはファームウェア(SoC)生成のもののみを通すため、cur_pmt_pidは使用しない。 */
static unsigned long session_want_sid = 0;
static int is_si_pid(unsigned long pid) {
    /* want_sid 指定時はファームウェア生成のシングルサービスPAT(PID 0)を出力するため、PSIの元PATは除外 */
    if (session_want_sid && pid == 0) return 0;
    if (pid == 0 || (pid >= 0x10 && pid <= 0x14) || pid == 0x23 || pid == 0x24 || (pid >= 0x26 && pid <= 0x29)) return 1;
    return 0;
}
static int out_fd = 1;
static unsigned long olen;
/* 出力先に書けなかった errno。相手が切っただけ(EPIPE=32 / ECONNRESET=104。mirakc などが受信を止めるときの普通の姿)は含めない。
 * 以前は ENOSPC(出力先が満杯)でも静かに rc 0 で終わり、「取得量 0 バイトで成功」に見えた(/tmp は 64MB の tmpfs で、約 14 回の受信で埋まる)。 */
static int out_fail;
static int flush_out(void) {
    unsigned long done = 0;
    while (done < olen) {
        long r = sys3(4004, out_fd, (long)(outbuf + done), olen - done);
        if (r <= 0) { if (r < 0 && r != -32 && r != -104 && !out_fail) out_fail = (int)-r; stop_flag = 1; olen = 0; return -1; }
        done += r;
    }
    olen = 0;
    return 0;
}
static void put_pkt(const unsigned char *q) {
    unsigned long i;
    if (olen + 188 > sizeof(outbuf)) flush_out();
    for (i = 0; i < 188; i++) outbuf[olen + i] = q[i];
    olen += 188;
}

/* ---- Issue #16: sid 指定時の単一サービス PAT の network_PID 修正 ----
 * ファームウェア生成の単一サービス PAT は program_number 0 (network_PID) が
 * 0x1f 固定になっており、実 NIT (PID 0x0010) を指さないため、Mirakurun 等が
 * PAT を辿って NIT を取得できずサービス検出に失敗する (Issue #16、第6節で実測)。
 * NIT の PID は ARIB / DVB とも 0x0010 固定であり、本プロジェクトの全実測
 * (地デジ9局・SI 経路・通常経路) でも実 NIT は常に 0x0010 だった。そのため
 * ストリーム中の NIT を動的検出するのではなく、標準で固定の 0x0010 へ
 * 書き換える方式とした (動的検出は PSI 側ストリームとの状態共有が必要になり、
 * PAT が NIT より先に届く場合の扱いも含めて複雑化する割に得るものがない)。
 * 対象は sid 経路で出力される PAT の program 0 エントリのみで、それ以外
 * (各プログラムの PMT PID、PMT、NIT 自体、映像・音声) には一切触らない。
 * 構造チェックを全て通過した場合だけ書き換え、少しでも想定と違えば
 * 元パケットをそのまま返す (fail-safe)。既に 0x0010 の場合は CRC にも
 * 触らないため、元々正しい PAT に対しては冪等 (無変更) である。 */
#define NIT_PID_FIXED 0x0010
static unsigned long crc32_mpeg(const unsigned char *d, unsigned long n) {
    /* MPEG-2 CRC32: poly 0x04C11DB7, init 0xFFFFFFFF, 非反射, 最終 XOR なし */
    unsigned long crc = 0xffffffffUL, i;
    int b;
    for (i = 0; i < n; i++) {
        crc ^= (unsigned long)d[i] << 24;
        for (b = 0; b < 8; b++) crc = (crc & 0x80000000UL) ? ((crc << 1) ^ 0x04c11db7UL) : (crc << 1);
    }
    return crc;
}
static unsigned char patfix_buf[188];
static const unsigned char *patfix_network_pid(const unsigned char *q) {
    unsigned long afc, off, ptr, soff, slen, total, j, i, crc;
    const unsigned char *sec;
    if (q[0] != 0x47) return q;
    if ((((q[1] & 0x1f) << 8) | q[2]) != 0) return q;   /* PID 0 (PAT) のみ */
    if (!(q[1] & 0x40)) return q;                        /* PUSI ありのみ (セクション先頭を含む) */
    afc = (q[3] >> 4) & 3;
    if (!(afc & 1)) return q;                            /* payload の無いパケットは触らない */
    off = 4;
    if (afc & 2) { off = 5 + q[4]; if (off >= 188) return q; }  /* adaptation field を飛ばす */
    ptr = q[off];
    soff = off + 1 + ptr;                                /* pointer_field を飛ばしたセクション先頭 */
    if (soff + 16 > 188) return q;                       /* 最小構成: ヘッダ8 + エントリ4 + CRC4 */
    sec = q + soff;
    if (sec[0] != 0x00) return q;                        /* table_id = 0 (PAT) のみ */
    slen = ((sec[1] & 0xf) << 8) | sec[2];
    total = slen + 3;                                    /* セクション全体 (CRC 含む) */
    if (total < 16 || soff + total > 188) return q;      /* 1パケットに収まらない PAT は触らない */
    for (j = 8; j + 4 <= total - 4; j += 4) {
        unsigned long pn = (sec[j] << 8) | sec[j + 1];
        unsigned long epid = ((sec[j + 2] & 0x1f) << 8) | sec[j + 3];
        if (pn != 0) continue;
        if (epid == NIT_PID_FIXED) return q;             /* 既に正しい: CRC にも触らず冪等 */
        for (i = 0; i < 188; i++) patfix_buf[i] = q[i];  /* 共有バッファ上の原パケットは書き換えず、コピー側で直す */
        {
            unsigned char *w = patfix_buf + soff;
            w[j + 2] = (w[j + 2] & 0xe0) | ((NIT_PID_FIXED >> 8) & 0x1f);  /* reserved (上位3bit) は保持 */
            w[j + 3] = NIT_PID_FIXED & 0xff;
            crc = crc32_mpeg(w, total - 4);
            w[total - 4] = (crc >> 24) & 0xff; w[total - 3] = (crc >> 16) & 0xff;
            w[total - 2] = (crc >> 8) & 0xff;  w[total - 1] = crc & 0xff;
        }
        return patfix_buf;
    }
    return q;   /* program 0 エントリの無い PAT は触らない */
}

static unsigned long parse_dec(const char *s) { unsigned long v = 0; for (; *s >= '0' && *s <= '9'; s++) v = v * 10 + (*s - '0'); return v; }
static int is_num(const char *s) { if (!*s) return 0; for (; *s; s++) if (*s < '0' || *s > '9') return 0; return 1; }
static unsigned long uhf_hz(unsigned long ch) { return 473142857UL + 6000000UL * (ch - 13); }
static unsigned long parse_mhz(const char *v) {
    unsigned long mhz = parse_dec(v), frac = 0, scale = 1; const char *d = v;
    while (*d && *d != '.') d++;
    if (*d == '.') { d++; while (*d >= '0' && *d <= '9' && scale < 1000000) { frac = frac * 10 + (*d - '0'); scale *= 10; d++; } }
    return mhz * 1000000 + frac * (1000000 / scale);
}

static int starts(const char *s, const char *pre) { while (*pre) { if (*s++ != *pre++) return 0; } return 1; }

static unsigned long get_bs_tsid(unsigned long ch, unsigned long slot) {
    switch (ch) {
        case 1:
            if (slot == 0) return 0x4010;
            if (slot == 1) return 0x4011;
            if (slot == 2) return 0x4012;
            break;
        case 3:
            if (slot == 0) return 0x4030;
            if (slot == 1) return 0x4631; /* 2024年10月BS帯域再編: BSアニマックス(TS1) */
            if (slot == 2) return 0x4032;
            break;
        case 5:
            if (slot == 0) return 0x4450;
            if (slot == 1) return 0x4451;
            break;
        case 7:
            if (slot == 0) return 0x4670;
            break;
        case 9:
            if (slot == 0) return 0x4090;
            if (slot == 1) return 0x4091;
            if (slot == 2) return 0x4092;
            break;
        case 11:
            if (slot == 0) return 0x46b0;
            if (slot == 1) return 0x46b1;
            if (slot == 2) return 0x46b2;
            if (slot == 3) return 0x46b3;
            break;
        case 13:
            if (slot == 0) return 0x40d0;
            if (slot == 1) return 0x40d1;
            if (slot == 2) return 0x46d2; /* 2024年11月BS帯域再編: 放送大学(TS2) */
            break;
        case 15:
            if (slot == 0 || slot == 1) return 0x40f1;
            if (slot == 2) return 0x40f2;
            break;
        case 19:
            if (slot == 0) return 0x4730;
            if (slot == 1) return 0x4731;
            if (slot == 2) return 0x4732;
            if (slot == 3) return 0x4733;
            break;
        case 21:
            if (slot == 0) return 0x4750;
            if (slot == 1) return 0x4751;
            if (slot == 2) return 0x4752;
            break;
        case 23:
            if (slot == 0) return 0x4772;
            if (slot == 1) return 0x4971;
            if (slot == 2) return 0x4972;
            if (slot == 3) return 0x4973;
            break;
    }
    return 0x4000 | (ch << 4) | (slot & 0x0f);
}

/* CSトランスポンダ(ND2〜ND24)ごとのTSIDを返す。
 * 東経110度CSデジタル放送(ARIB STD-B10)では1トランスポンダ=1TS構成となっており、
 * CS1ネットワーク(ND2, ND8, ND10)には0x6000番台、CS2ネットワーク(ND4, ND6, ND12〜ND24)には0x7000番台が割り当てられている。
 * スロット多重のBSとは異なり、各トランスポンダ番号から一意にTSIDが定まる。
 */
static unsigned long get_cs_tsid(unsigned long ch) {
    switch (ch) {
        case 2:  return 0x6020; /* ND2  (CS1) */
        case 4:  return 0x7040; /* ND4  (CS2) */
        case 6:  return 0x7060; /* ND6  (CS2) */
        case 8:  return 0x6080; /* ND8  (CS1) */
        case 10: return 0x60a0; /* ND10 (CS1) */
        case 12: return 0x70c0; /* ND12 (CS2) */
        case 14: return 0x70e0; /* ND14 (CS2) */
        case 16: return 0x7100; /* ND16 (CS2) */
        case 18: return 0x7120; /* ND18 (CS2) */
        case 20: return 0x7140; /* ND20 (CS2) */
        case 22: return 0x7160; /* ND22 (CS2) */
        case 24: return 0x7180; /* ND24 (CS2) */
        default: return 0;
    }
}

/* チャンネル判別:
 *   13〜62: 地デジ (is_sat = 0, val = uhf_hz(ch))
 *   BS1〜BS23, BS01_0〜BS23_3: BS放送 (is_sat = 1, val = if_khz)
 *   CS2〜CS24, CS02〜CS24: CS放送 (is_sat = 1, val = if_khz)
 *   戻り値: 1=正常パース、0=エラー
 */
static int parse_channel_str(const char *s, int *is_sat, unsigned long *val, unsigned long *ts_id) {
    if (!s || !*s) return 0;
    *ts_id = 0;
    if ((s[0] | 32) == 'b' && (s[1] | 32) == 's') {
        const char *p = s + 2;
        unsigned long ch = 0;
        unsigned long slot = 0;
        int has_slot = 0;
        while (*p == '0') p++;
        while (*p >= '0' && *p <= '9') { ch = ch * 10 + (*p - '0'); p++; }
        if (*p == '_') {
            p++;
            while (*p >= '0' && *p <= '9') { slot = slot * 10 + (*p - '0'); p++; has_slot = 1; }
        }
        if (ch >= 1 && ch <= 23 && (ch % 2 == 1)) {
            *is_sat = 1;
            *val = (11727480UL + ((ch - 1) / 2) * 38360UL) - LO_KHZ;
            if (has_slot) {
                *ts_id = get_bs_tsid(ch, slot);
            }
            return 1;
        }
        return 0;
    }
    if ((s[0] | 32) == 'c' && (s[1] | 32) == 's') {
        const char *p = s + 2;
        unsigned long ch = 0;
        unsigned long slot = 0;
        int has_slot = 0;
        while (*p == '0') p++;
        while (*p >= '0' && *p <= '9') { ch = ch * 10 + (*p - '0'); p++; }
        if (*p == '_') {
            p++;
            while (*p >= '0' && *p <= '9') { slot = slot * 10 + (*p - '0'); p++; has_slot = 1; }
        }
        if (ch >= 2 && ch <= 24 && (ch % 2 == 0)) {
            *is_sat = 1;
            *val = (12291000UL + ((ch - 2) / 2) * 40000UL) - LO_KHZ;
            *ts_id = get_cs_tsid(ch);
            (void)slot; (void)has_slot;
            return 1;
        }
        return 0;
    }
    {   /* 地デジ: 13〜62。`27_56360` のように、あとに `_<任意>` が付いてもよい(Mirakurun のチャンネル名を、サービスごとに一意にして、`?` を使わないため。接尾辞は無視する) */
        unsigned long ch = 0; const char *p = s; int nd = 0;
        while (*p >= '0' && *p <= '9') { ch = ch * 10 + (*p - '0'); p++; nd++; }
        if (nd && (*p == 0 || *p == '_') && ch >= 13 && ch <= 62) {
            *is_sat = 0;
            *val = uhf_hz(ch);
            *ts_id = 0;
            return 1;
        }
    }
    return 0;
}

#define BUSY_WAIT_MS 10000
/* コマンドライン実行(見張り役+作業役。main_c の supervise)のとき、チューナーが使用中なら、これだけ待ってから 3 を返す。
 * 呼び出し側(mirakc など)が SIGKILL で前のプロセスを止めた直後は、作業役が SIGTERM を受けてストリームを閉じ終わるまでの
 * 数百ミリ秒、ロックが残る。そこで次の起動がすぐ 3 で失敗しないように待つ。本当に別の受信が続いているときは、その分だけ失敗が遅れる */
#define CLI_BUSY_WAIT_MS 5000
static int cli_wait;			/* 1: コマンドライン実行。使用中のとき CLI_BUSY_WAIT_MS まで待つ */
/* PSI ストリームを読みに行く間隔。xcode4drv 1.2 以降、timeout=1 の読み取りは「即戻る」ではなく約 28ms 待つ(Insert_Ioctl_Into_Timer_Queue の
 * 判定変更でキューに入るため)。メインループ 1 周ごとに読むと、そのたびに 28ms 止まり、1 周で取り込める量(上限 64KB)で
 * 約 16.5Mbps が頭打ちになる(Issue #36。BS の 17〜18Mbps で映像が乱れる)。SI は毎秒数 KB なので、250ms 間隔で足りる(8 槽リング) */
#define PSI_POLL_MS 250
static long lockfd = -1;
#define LOCK_LEGACY	"/tmp/nasne-recpt1.lock"
#define LOCK_T		"/tmp/nasne-recpt1-T.lock"
#define LOCK_S		"/tmp/nasne-recpt1-S.lock"
static int dual_mode;			/* --dual-tuner: 地デジと衛星を別々のロックにして、同時に使えるようにする(試験的) */
static int legacyfd = -1;		/* dual_mode のとき、従来のロックを共有ロック(LOCK_SH)で持つ */
/* もう一方の系統が使用中か(dual_mode 用) */
static int other_band_busy(int is_sat) {
    long f = sys3(SYS_open, (long)(is_sat ? LOCK_T : LOCK_S), 0x100 | 2, 0644);
    int busy;
    if (f < 0) return 0;
    busy = sys3(SYS_flock, f, 2 | 4, 0) < 0;
    sys3(SYS_close, f, 0, 0);
    return busy;
}
static int acquire_tuner(int is_sat) {
    lockfd = sys3(SYS_open, (long)(dual_mode ? (is_sat ? LOCK_S : LOCK_T) : LOCK_LEGACY), 0x100 | 2, 0644);     /* O_CREAT(MIPSは0x100)|O_RDWR */
    if (sys3(SYS_flock, lockfd, 2 | 4, 0) < 0) { sys3(SYS_close, lockfd, 0, 0); lockfd = -1; return 3; }   /* LOCK_EX|LOCK_NB: 使用中 */
    if (dual_mode) {
        legacyfd = sys3(SYS_open, (long)LOCK_LEGACY, 0x100 | 2, 0644);
        if (legacyfd >= 0 && sys3(SYS_flock, legacyfd, 1 | 4, 0) < 0) {     /* 従来のロックを排他で持つ別プロセス(--dual-tuner なしの起動)がいる */
            sys3(SYS_close, legacyfd, 0, 0); legacyfd = -1; sys3(SYS_close, lockfd, 0, 0); lockfd = -1; return 3;
        }
    }
    jn_file = dual_mode ? (is_sat ? JN_S : JN_T) : JN_L;		/* ロックを持っている間だけ、この系統のジャーナルを使う */

    /* 前回のクローズ時刻からの経過時間を検証し、300ms 未満の連射時のみ差分だけ待機する動的クールダウン。
     * 通常視聴時は待機時間0msを保ちつつ、Mirakurun等のミリ秒単位の連続選局時にViXS SoC内部DMAや復調ICのセトリング時間を確保し、バスロック(D状態固まり)を確実に防止する。 */
    {
        unsigned long last_close = 0;
        sys3(SYS_lseek, lockfd, 0, 0);
        if (sys3(SYS_read, lockfd, (long)&last_close, sizeof(last_close)) == sizeof(last_close)) {
            unsigned long now = wall_ms();
            if (now >= last_close && (now - last_close) < 300) {
                msleep(300 - (now - last_close));
            }
        }
    }
    if (owner_keep_g && fd >= 0) {
        if (fw_alive()) { jn_recover(); if (is_sat) fe_init_s(); else fe_init(); return 0; }	/* 段階2: 担当が保持するドライバ fd を使い回す (GENERIC を開いた fd を閉じない。設計書 3.5) */
        lgx("acquire: owner fw not alive, drop kept GENERIC/fd", h_g0);	/* ファーム無応答: 保持中の GENERIC は使えないものとして追跡をやめ (残骸の可能性は設計書に記録)、通常経路へ */
        owner_has_g = 0; h_g0 = h_g1 = 0;
        sys3(SYS_close, fd, 0, 0); fd = -1;
    }
    fd = sys3(SYS_open, (long)"/dev/vixs/xcodedrv", 2, 0);
    if (fd < 0) { err("/dev/vixs/xcodedrv を開けない(ドライバ未ロード)\n"); reload_driver(); if (fd < 0) return 1; }
    if (!fw_alive()) {
        if (dual_mode && other_band_busy(is_sat)) {   /* ドライバを再読み込みすると、もう一方の系統の配信が切れる */
            err("ファームが動いていないが、もう一方のチューナーが使用中なので、ドライバを再読み込みしない\n");
            return 1;
        }
        reload_driver();
    }
    if (fd < 0 || !fw_alive()) { err("ファームが動いていない\n"); return 1; }
    jn_recover();		/* 前のプロセスが異常終了して残したストリームがあれば、ここで閉じる */
    if (is_sat) fe_init_s(); else fe_init();
    return 0;
}
static void release_tuner(void) {
    bcas_unlock();
    jn_file = 0;
    if (fd >= 0 && !owner_keep_g) sys3(SYS_close, fd, 0, 0);	/* 段階2: 担当はドライバ fd を保持し続ける */
    if (!owner_keep_g) fd = -1;
    if (legacyfd >= 0) { sys3(SYS_close, legacyfd, 0, 0); legacyfd = -1; }
    if (lockfd >= 0) {
        unsigned long t = wall_ms();
        sys3(SYS_lseek, lockfd, 0, 0);
        sys3(SYS_write, lockfd, (long)&t, sizeof(t)); /* 次のセッションのために終了時刻を記録 */
        sys3(SYS_close, lockfd, 0, 0);                 /* flock も解放される */
    }
    lockfd = -1;
}

/* ほかのセッション (従来プロセス・scan・別インスタンス等) が動いているかを、レガシー排他の
 * 取得可否で判定する。段階3以降は U3 の閉じ判定の補助ガードとして使う (閉じるのを止める
 * 方向にだけ働く)。
 *
 * 段階4で linger 経路 (linger_close_generic、LINGER_SLOTS 枠、200ms 待機ポーリング、
 * release_locks_keep_fd) を撤去した。linger は「片方のセッションが GENERIC ストリーム
 * (ioctl 0x2f) を閉じると、ファームが INPUT_DONE: Mips Failed を出して、動いている他方の
 * セッションの出力が止まる」(Issue #12。monutetsu さんのログ。3回中3回) への対策として、
 * 接続ごとの子プロセスが系統ロックと従来ロックだけ先に手放し、GENERIC を持ったまま
 * ほかのセッションがなくなるまで待つ仕組みだった。担当プロセス方式では、dual 時に
 * GENERIC をセッションをまたいで保持するのは各系統の担当だけになり、担当が閉じるのは
 * U3 の判定で「両系統とも無セッション」のときだけになったため、この危険は構造的に
 * 起きない。従来プロセス (担当が使えない場合のフォールバック、CLI、scan) は、非 dual 時と
 * 同様に自分の GENERIC をその場で閉じる。他系統で配信が走っているときにフォールバックの
 * 子が GENERIC を閉じると #12 の事象が再発し得るが、それは担当が両系統とも使えない
 * 異常時に限られる (通常の dual 運用では起きない)。 */
static int other_sessions_active(void) {
    long f = sys3(SYS_open, (long)LOCK_LEGACY, 0x100 | 2, 0644);
    int busy;
    if (f < 0) return 0;
    busy = sys3(SYS_flock, f, 2 | 4, 0) < 0;
    sys3(SYS_close, f, 0, 0);
    return busy;
}

static int cors;		/* --cors: 別のオリジン(ポート)のページの JavaScript が応答を読めるようにする。既定は付けない */
/* 応答ヘッダーの終わり(空行)。--cors のときは許可ヘッダーを足す */
static void http_end_headers(int sock) {
    const char *h = cors ? "Access-Control-Allow-Origin: *\r\n\r\n" : "\r\n";
    sys3(4004, sock, (long)h, slen(h));
}
static void http_status(int sock, const char *line, const char *body) {
    sys3(4004, sock, (long)line, slen(line));
    { const char *h2 = "\r\nContent-Type: text/plain; charset=utf-8\r\nConnection: close\r\n"; sys3(4004, sock, (long)h2, slen(h2)); http_end_headers(sock); }
    sys3(4004, sock, (long)body, slen(body));
}
static void send_headers(int sock) {
    const char *h = "HTTP/1.0 200 OK\r\nContent-Type: video/MP2T\r\nCache-Control: no-cache\r\nConnection: close\r\n";
    sys3(4004, sock, (long)h, slen(h)); http_end_headers(sock);
}

/* 受信中に PMT の音声の組が変わった(開いていない音声 PID が出た。pmt_watch_feed)とき、復号ストリームだけを閉じて、新しい PMT の
 * 内容で開き直す。GENERIC・ACTIVATE は触らない。閉じてから映像・音声が再開するまで(ECM → 鍵の取得待ち)は出力が途切れる。
 * 戻り値 0=成功、-1=開き直せなかった(受信を終える)。 */
static int reopen_audio(struct svc *s, int is_sat) {
    int j, tries;
    lgx("audio set changed: reopen secured stream, new num_audio", (unsigned long)pw_new.num_audio);
    for (j = 0; j < pw_new.num_audio; j++) lgx("audio set changed: apid", pw_new.apid[j]);
    for (j = 0; j < pw_new.num_audio; j++) { s->apid[j] = pw_new.apid[j]; s->ast[j] = pw_new.ast[j]; }
    s->num_audio = pw_new.num_audio;
    if (pw_new.vpid) { if (pw_new.vpid != s->vpid) lgx("audio set changed: video PID also changed", pw_new.vpid); s->vpid = pw_new.vpid; s->vst = pw_new.vst; s->pcr = pw_new.pcr; }
    if (pw_new.ecm) { if (pw_new.ecm != s->ecm) lgx("audio set changed: ECM PID also changed", pw_new.ecm); s->ecm = pw_new.ecm; }
    bcas_lock();			/* 最初に開くときと同じく、もう一方の系統の開始(ACTIVATE)と B-CAS カードを取り合わない。最初の映像・音声が戻るまで持つ */
    clr(tb, 0xb4 / 4 + 2); tb[0xa4 / 4] = h_sec0; tb[0xa8 / 4] = h_sec1; ioc(tb, 0xb4, 0x11, 5000);
    h_sec0 = h_sec1 = 0; prev_sec = 0xff; jn_sync();
    for (tries = 0; tries < 3 && !stop_flag; tries++) {
        if (open_secured(s, is_sat, 0) == 0) { lgx("audio set changed: reopened", h_sec0); return 0; }
        msleep(300);
    }
    bcas_unlock();
    err("音声の組が変わったあと、復号ストリームを開き直せなかった\n");
    return -1;
}

/* 1回の選局+受信セッション。http>0 のとき out_fd がソケットで、準備できた時点でHTTPヘッダを送る。戻り値は終了コード */
static int si_only;		/* HTTP の ?si=1: SI(PAT/NIT/SDT/EIT/TOT 等)だけを出す。B-CAS の ACTIVATE も復号ストリームも使わない(番組表の取得用。視聴中の別系統に影響しない) */
static int session_body(int is_sat, unsigned long freq_val, unsigned long ts_id, unsigned long want_sid, unsigned long dur_ms, int ofd, int http) {
    int rc, sel; struct svc *s; unsigned long t_start, nto = 0;
    out_fd = ofd; olen = 0; out_fail = 0; stop_flag = 0; term_flag = 0; prev_pt = prev_sec = 0xff; h_pt0 = h_pt1 = h_sec0 = h_sec1 = 0; sg_using = sg_regen_tried = 0; sg_av_ms = 0; pmt_watch_reset(); opened_na = 0;
    if (!owner_keep_g) h_g0 = h_g1 = 0;		/* 段階2: 担当が保持する GENERIC のハンドルはセッションをまたいで消さない */
    session_want_sid = si_only ? 0 : want_sid;      /* si_only のときは、PSI ストリームの元の PAT も通す */
    lgx("session start freq", freq_val);
    if (is_sat) lgx("session ts_id", ts_id);
    rc = acquire_tuner(is_sat);
    /* HTTPでは、直前のセッションの終了処理中(ロックがまだ残っている)にすぐ次の要求が来ることがある(tvheadend・VLCのプレイリストの次送り等)。
     * すぐ503を返さず、最大 BUSY_WAIT_MS だけ待って再試行する(本当に使用中なら、そのあと503) */
    if (rc == 3 && (http || cli_wait)) { unsigned long w, lim = http ? BUSY_WAIT_MS : CLI_BUSY_WAIT_MS; for (w = 0; w < lim && rc == 3; w += 100) { msleep(100); rc = acquire_tuner(is_sat); } }
    if (rc == 3) { err("チューナー使用中\n"); if (http) http_status(ofd, "HTTP/1.0 503 Service Unavailable", "tuner busy\n"); return 3; }
    if (rc) { if (http) http_status(ofd, "HTTP/1.0 500 Internal Server Error", "driver/firmware error\n"); release_tuner(); return 1; }
    lgx("tuner acquired", 0);
    if (is_sat) {
        if (!fe_tune_s(freq_val, ts_id)) { err("衛星ロックしなかった(信号なし)\n"); if (http) http_status(ofd, "HTTP/1.0 404 Not Found", "no signal\n"); release_tuner(); return 1; }
    } else {
        if (!fe_tune(freq_val)) { err("地上波ロックしなかった(信号なし)\n"); if (http) http_status(ofd, "HTTP/1.0 404 Not Found", "no signal\n"); release_tuner(); return 1; }
    }
    clr(ob_pt, 0x484 / 4 + 2);
    ob_pt[0xac / 4] = 0x800000; ob_pt[0xbc / 4] = is_sat ? 1 : 0; ob_pt[0xc8 / 4] = 0xffff; ob_pt[0xd0 / 4] = 0x10000;
    if (ioc(ob_pt, 0x484, 0x2d, 2000) != 1) { err("PSIストリームを開けない\n"); if (http) http_status(ofd, "HTTP/1.0 500 Internal Server Error", "psi stream\n"); release_tuner(); return 1; }
    h_pt0 = ob_pt[0xa4 / 4]; h_pt1 = ob_pt[0xa8 / 4]; jn_sync();
    lgx("psi stream opened", h_pt0);
    if (si_only) {      /* SI だけの配信(番組表の取得用)。discover も B-CAS も復号ストリームも使わない */
        unsigned long nt = 0;
        if (http) send_headers(ofd);
        t_start = now_ms();
        lgx("si-only streaming begin", 0);
        while (!stop_flag) {
            unsigned char *p; unsigned long psz, k;
            if (dur_ms && now_ms() - t_start >= dur_ms) break;
            if (recv_pt(200, &p, &psz)) {
                nt = 0;
                for (k = 0; k + 188 <= psz; k += 188)
                    if (p[k] == 0x47 && is_si_pid(((p[k + 1] & 0x1f) << 8) | p[k + 2])) put_pkt(p + k);
            } else if (++nt > 100) { err("出力が止まった\n"); break; }
            if (olen) flush_out();
        }
        if (olen) flush_out();
        session_want_sid = 0;
        close_streams_session();
        release_tuner();
        return 0;
    }
    sel = discover(want_sid, 8000);
    lgx("discover sel", (unsigned long)sel);
    if (sel < 0) { err("サービスが見つからない\n"); if (http) http_status(ofd, "HTTP/1.0 404 Not Found", "service not found\n"); close_streams_session(); release_tuner(); return 1; }
    s = &svcs[sel];
    lgx("discover found num_audio", (unsigned long)s->num_audio);
    if (verbose) {
        int a;
        err("サービス 0x"); errhex(s->pn); err(" video 0x"); errhex(s->vpid);
        for (a = 0; a < s->num_audio; a++) {
            err(" audio["); errhex(a); err("] 0x"); errhex(s->apid[a]);
        }
        err(" pcr 0x"); errhex(s->pcr); err(" ecm 0x"); errhex(s->ecm); err("\n");
    }
    if (s->seg1) {     /* ワンセグ: スクランブルなし・ECM なし。B-CAS も復号ストリームも使わず、PSI ストリーム(混合 TS 全体)から必要な PID だけを出す */
        unsigned char pat[188]; unsigned long crc, last_pat = 0, nt = 0, tsid = 0, cc = 0, k, j;
        if (sec_complete(0)) tsid = (sec_buf[0][3] << 8) | sec_buf[0][4];
        if (http) send_headers(ofd);
        t_start = now_ms();
        lgx("1seg clear streaming begin sid", s->pn);
        while (!stop_flag) {
            unsigned char *p; unsigned long psz;
            if (dur_ms && now_ms() - t_start >= dur_ms) break;
            if (!last_pat || now_ms() - last_pat >= 100) {      /* 単一サービスの PAT(program 0 → NIT 0x0010、サービス → PMT)を自前で作って 100ms ごとに出す */
                for (j = 0; j < 188; j++) pat[j] = 0xff;
                pat[0] = 0x47; pat[1] = 0x40; pat[2] = 0x00; pat[3] = 0x10 | (cc++ & 0xf); pat[4] = 0x00;
                pat[5] = 0x00; pat[6] = 0xb0; pat[7] = 0x11; pat[8] = tsid >> 8; pat[9] = tsid & 0xff; pat[10] = 0xc1; pat[11] = 0; pat[12] = 0;
                pat[13] = 0; pat[14] = 0; pat[15] = 0xe0; pat[16] = 0x10;
                pat[17] = s->pn >> 8; pat[18] = s->pn & 0xff; pat[19] = 0xe0 | ((s->pmt >> 8) & 0x1f); pat[20] = s->pmt & 0xff;
                crc = crc32_mpeg(pat + 5, 16);
                pat[21] = (crc >> 24) & 0xff; pat[22] = (crc >> 16) & 0xff; pat[23] = (crc >> 8) & 0xff; pat[24] = crc & 0xff;
                put_pkt(pat); last_pat = now_ms();
            }
            if (recv_pt(200, &p, &psz)) {
                nt = 0;
                for (k = 0; k + 188 <= psz; k += 188) {
                    unsigned long pid2 = ((p[k + 1] & 0x1f) << 8) | p[k + 2]; int want = 0, e;
                    if (p[k] != 0x47) continue;
                    if (pid2 == s->pmt || pid2 == s->pcr || is_si_pid(pid2)) want = 1;
                    for (e = 0; e < s->nes && !want; e++) if (pid2 == s->es[e]) want = 1;
                    if (want) put_pkt(p + k);
                }
            } else if (++nt > 100) { err("出力が止まった\n"); break; }
            if (olen) flush_out();
        }
        if (olen) flush_out();
        session_want_sid = 0;
        close_streams_session();
        release_tuner();
        return 0;
    }
    lgx("open_streams begin", 0);
    if (open_streams(s, is_sat) < 0) {
        if (http) http_status(ofd, "HTTP/1.0 500 Internal Server Error", "secured stream\n");
        if (http && dual_mode && !owner_mode) sys3(SYS_close, ofd, 0, 0);		/* 担当モードでは接続 fd は担当が閉じる (二重クローズの回避) */
        close_streams_session();		/* 段階4: 担当は GENERIC を保持し (実際の閉じは U3)、従来プロセスは自分の GENERIC をその場で閉じる (linger 撤去) */
        release_tuner();
        return 1;
    }
    lgx("streaming begin", 0);
    if (http) send_headers(ofd);
    t_start = now_ms();
    {   /* 診断: セッションの開始から、映像/音声の最初のパケットが出るまでの時間を記録する(Issue #12: 同時開始で BS の映像・音声が遅れる件) */
    int av_first = 0, psi_ready = 0, reopen_req = 0, reopen_wait = 0;
    unsigned long last_psi = 0, last_av_ms = 0, t_bcas = t_start;		/* t_bcas: B-CAS のロックを取った時刻(タイムアウトの起点。開き直しで更新) */
#ifdef NASNE_TEST_REOPEN_MS
    int test_done = 0;
#endif
    while (!stop_flag) {
        unsigned long rv, idx, sz, k;
        if (sg_using && !av_first && !sg_regen_tried && now_ms() - t_start >= SG_REACT_MS) {
            sg_regen_tried = 1;
            if (sg_other_av_ok(is_sat)) err("映像・音声が出ないが、もう一方の系統は同じ GENERIC で映っているので、作り直さない\n");
            else if (dual_mode && other_band_busy(is_sat)) err("映像・音声が出ないが、もう一方の系統が受信中なので、作り直さない\n");     /* raw・SI だけの受信でも、受信中の ACTIVATE を避ける */
            else if (sg_regen("映像・音声が出ない")) {
                clr(tb, 0xb4 / 4 + 2); tb[0xa4 / 4] = h_sec0; tb[0xa8 / 4] = h_sec1; ioc(tb, 0xb4, 0x11, 5000); h_sec0 = h_sec1 = 0; prev_sec = 0xff;
                if (open_streams_inner(s, is_sat) < 0) break;
                lgx("single generic: reopened secured stream", h_sec0);
            }
        }
        if (bcas_lockfd >= 0 && now_ms() - t_bcas >= BCAS_HOLD_MS) { lgx("bcas lock released by timeout", 0); bcas_unlock(); }
        if (dur_ms && now_ms() - t_start >= dur_ms) break;
        clr(rb, 0x230 / 4);
        rb[0xa4 / 4] = h_sec0; rb[0xa8 / 4] = h_sec1; rb[0xac / 4] = 0x2000; rb[0xbc / 4] = 0x10000; rb[0x144 / 4] = prev_sec;
        rv = ioc(rb, 0x230, 0x14, 200);
        if (rv == 1) {
            nto = 0;
            idx = rb[0x13c / 4]; sz = rb[0xbc / 4];
            if (idx < 16 && sz >= 192) {
                unsigned char *p = (unsigned char *)ob_sec[0x2d4 / 4 + idx]; int got_av = 0;
                /* want_sid 指定時はファームウェア生成のシングルサービスPAT(PID 0)を通す。
                 * ただしその PAT は Issue #16 の修正 (network_PID 0x1f -> 実 NIT の 0x0010 + CRC 再計算) を通す */
                if (p) for (k = 0; k + 192 <= sz; k += 192) if (p[k + 4] == 0x47 && (want_sid || (p[k + 5] & 0x1f) + p[k + 6] != 0)) {
                    unsigned long pid2 = ((p[k + 5] & 0x1f) << 8) | p[k + 6];
                    if (pid2 == s->vpid || (s->num_audio && pid2 == s->apid[0])) got_av = 1;
                    if (dual_mode && (pid2 == s->vpid || (s->num_audio && pid2 == s->apid[0]))) sg_av_beat(is_sat);
                    if (!av_first) { if (pid2 == s->vpid || (s->num_audio && pid2 == s->apid[0])) { av_first = 1; lgx("first A/V packet, ms since stream start", now_ms() - t_start); lgx("first A/V packet pid", pid2); bcas_unlock(); } }
                    if (want_sid && pid2 == 0) put_pkt(patfix_network_pid(p + k + 4)); else put_pkt(p + k + 4);
                }
                if (got_av) {		/* 復号ストリームを開き直したあと、映像・音声が再開するまでの途切れを測る */
                    unsigned long tn = now_ms();
                    if (reopen_wait) { lgx("audio reopen: A/V resumed, gap ms (last A/V before -> first A/V after)", tn - last_av_ms); reopen_wait = 0; bcas_unlock(); }
                    last_av_ms = tn;
                }
                prev_sec = idx;
            }
        } else if (rv == 6) {
            if (++nto > 100) { err("出力が止まった\n"); break; }          /* 約20秒 */
        } else { err("RECV エラー rv="); errhex(rv); err("\n"); break; }
        /* 初回 A/V 到達時、または PMT 上に映像・音声はあるが未契約・放送休止・B-CAS 遅延等で
         * BCAS_HOLD_MS (4秒) 間 vpid / apid[0] が来ない場合に、8槽リングを最大8槽まで1回掃き出す */
        if (!psi_ready && (av_first || now_ms() - t_start >= BCAS_HOLD_MS)) {
            unsigned char *dp; unsigned long dsz; int dn;
            if (!av_first) lgx("psi drain fallback by timeout", 0);
            for (dn = 0; dn < 8 && recv_pt(1, &dp, &dsz); dn++) {}
            psi_ready = 1;
        }
        if (psi_ready && now_ms() - last_psi >= PSI_POLL_MS) { /* SI(NIT/SDT/EIT/TOT 等)をPSIストリームから混ぜる(8槽リングを最大8槽まで掃く)。間隔は PSI_POLL_MS */
            unsigned char *p; unsigned long psz; int pt_n;
            last_psi = now_ms();
            for (pt_n = 0; pt_n < 8 && recv_pt(1, &p, &psz); pt_n++)
                for (k = 0; k + 188 <= psz; k += 188) {
                    if (p[k] != 0x47) continue;
                    if (is_si_pid(((p[k + 1] & 0x1f) << 8) | p[k + 2])) put_pkt(p + k);
                    if (!reopen_req && pmt_watch_feed(p + k, s)) reopen_req = 1;		/* 開いていない音声 PID が PMT に現れた */
                }
        }
#ifdef NASNE_TEST_REOPEN_MS	/* 試験用: 開始から指定 ms 後に、いまの組のまま開き直しを 1 回起こして、途切れの長さを測る */
        if (!test_done && psi_ready && now_ms() - t_start >= NASNE_TEST_REOPEN_MS) {
            int j; test_done = 1; reopen_req = 1;
            pw_new.num_audio = s->num_audio; for (j = 0; j < s->num_audio; j++) { pw_new.apid[j] = s->apid[j]; pw_new.ast[j] = s->ast[j]; }
            pw_new.vpid = s->vpid; pw_new.vst = s->vst; pw_new.pcr = s->pcr; pw_new.ecm = s->ecm;
        }
#endif
        if (reopen_req) {
            reopen_req = 0;
            if (olen) flush_out();
            reopen_wait = 1; t_bcas = now_ms();
            if (reopen_audio(s, is_sat) < 0) break;
        }
        if (olen) flush_out();
    }
    }
    if (olen) flush_out();
    lgx("loop end stop_flag", (unsigned long)stop_flag);
    if (last_sig && last_sig != SIGPIPE_) { err("シグナルを受けて終了します: "); errhex((unsigned long)last_sig); err("\n"); }
    if (out_fail && !http) {
        err("出力先に書き込めません (errno ");
        errhex((unsigned long)out_fail);
        err(out_fail == 28 ? "、空き容量なし)\n" : ")\n");
    }
    session_want_sid = 0;
    if (http && dual_mode && !owner_mode) sys3(SYS_close, ofd, 0, 0);       /* クライアントには、ここで配信の終了を伝える(以降の待機は、クライアントから見えない)。担当モードでは担当が閉じる */
    close_streams_session();		/* 段階4: 担当は GENERIC を保持し (実際の閉じは U3)、従来プロセスは自分の GENERIC をその場で閉じる (linger 撤去) */
    lgx("closed", 0);
    release_tuner();
    lgx("session end", 0);
    return (out_fail && !http) ? 1 : 0;
}

/* ---- H.264 変換は本体全体で 1 本だけ ----
 * 2 本目の H.264 の復号ストリームを開くと、変換チップのファームが止まり、先の受信も止まって、再起動するまで受信できない
 * (2027-01-02、CECH-ZNR1J、fw_secondary=24。地デジ+BS)。そこで、チップに触る前にこのロックを取り、取れなければ「使用中」で断る。
 * ファイルの中身は、使っている系統のジャーナル(1=L 2=T 3=S、0=終了処理済み)と、最後に閉じた時刻。 */
#define LOCK_H264	"/tmp/nasne-recpt1-h264.lock"
#define H264_SETTLE_MS	500
static long h264_lockfd = -1;
static const char *jn_path(unsigned long k) { return k == 3 ? JN_S : k == 2 ? JN_T : JN_L; }
/* 前に H.264 を使ったプロセスが異常終了していたら、ファーム側に残った変換のストリームを閉じる。閉じたか、残っていなければ 1 */
static int h264_recover(unsigned long k) {
    unsigned long v[2]; long f, n, lk, save = fd; const char *sj = jn_file; int ok = 0;
    f = sys3(SYS_open, (long)jn_path(k), 0, 0);
    if (f < 0) return 1;				/* ジャーナルが無い: 残っていない */
    n = sys3(SYS_read, f, (long)v, sizeof(v)); sys3(SYS_close, f, 0, 0);
    if (n == sizeof(v) && v[0] == JN_MAGIC && sys3(SYS_kill, (long)v[1], 0, 0) >= 0) return 1;	/* その系統は、もう次の受信が始まっている(始めるときに残りを閉じている) */
    lk = sys3(SYS_open, (long)(k == 3 ? LOCK_S : k == 2 ? LOCK_T : LOCK_LEGACY), 0x100 | 2, 0644);
    if (lk < 0) return 0;
    if (sys3(SYS_flock, lk, 2 | 4, 0) >= 0) {
        fd = sys3(SYS_open, (long)"/dev/vixs/xcodedrv", 2, 0);
        if (fd >= 0) {
            if (fw_alive()) { jn_file = jn_path(k); jn_recover(); ok = 1; }
            sys3(SYS_close, fd, 0, 0);
        }
        fd = save; jn_file = sj;
    }
    sys3(SYS_close, lk, 0, 0);
    return ok;
}
static int h264_acquire(int is_sat) {		/* 0=取れた、3=ほかの受信が変換中 */
    unsigned long v[2], k = dual_mode ? (is_sat ? 3 : 2) : 1, t;
    h264_lockfd = sys3(SYS_open, (long)LOCK_H264, 0x100 | 2, 0644);
    if (h264_lockfd < 0) return 3;
    if (sys3(SYS_flock, h264_lockfd, 2 | 4, 0) < 0) { sys3(SYS_close, h264_lockfd, 0, 0); h264_lockfd = -1; return 3; }
    if (sys3(SYS_read, h264_lockfd, (long)v, sizeof(v)) == sizeof(v)) {
        if (v[0] && v[0] != k && !h264_recover(v[0])) { sys3(SYS_close, h264_lockfd, 0, 0); h264_lockfd = -1; return 3; }	/* 同じ系統の残りは acquire_tuner が閉じる */
        t = wall_ms() - v[1];
        if (!v[0] && t < H264_SETTLE_MS) msleep(H264_SETTLE_MS - t);
    }
    v[0] = k; v[1] = wall_ms();
    sys3(SYS_lseek, h264_lockfd, 0, 0); sys3(SYS_write, h264_lockfd, (long)v, sizeof(v));
    return 0;
}
static void h264_release(void) {
    unsigned long v[2];
    v[0] = 0; v[1] = wall_ms();
    sys3(SYS_lseek, h264_lockfd, 0, 0); sys3(SYS_write, h264_lockfd, (long)v, sizeof(v));
    sys3(SYS_close, h264_lockfd, 0, 0); h264_lockfd = -1;
}
static int session(int is_sat, unsigned long freq_val, unsigned long ts_id, unsigned long want_sid, unsigned long dur_ms, int ofd, int http) {
    int rc; unsigned long w, lim = http ? BUSY_WAIT_MS : cli_wait ? CLI_BUSY_WAIT_MS : 0;
    if (!h264_mode || si_only) return session_body(is_sat, freq_val, ts_id, want_sid, dur_ms, ofd, http);
    stop_flag = 0;				/* 担当では、前の受信の終わり(切断)で立ったまま */
    rc = h264_acquire(is_sat);
    for (w = 0; w < lim && rc == 3 && !stop_flag && !term_flag; w += 100) { msleep(100); rc = h264_acquire(is_sat); }
    if (rc) {
        err("H.264 変換は使用中(同時に 1 本だけ)\n");
        if (http) http_status(ofd, "HTTP/1.0 503 Service Unavailable", "h264 encoder busy\n");
        return 3;
    }
    rc = session_body(is_sat, freq_val, ts_id, want_sid, dur_ms, ofd, http);
    h264_release();
    return rc;
}

static void hexw(unsigned long v) { char b[9]; int i, started = 0, o = 0; for (i = 0; i < 8; i++) { int n = (v >> ((7 - i) * 4)) & 0xf; if (n || started || i == 7) { b[o++] = n < 10 ? '0' + n : 'a' + n - 10; started = 1; } } b[o] = 0; sys3(4004, out_fd, (long)b, o); }
static void outs(const char *x) { sys3(4004, out_fd, (long)x, slen(x)); }
static void outdec(unsigned long v) { char b[12]; int i = 11; b[i] = 0; do { b[--i] = '0' + v % 10; v /= 10; } while (v); outs(b + i); }


/* ---- SDT(サービス名)と ARIB 8単位符号 → UTF-8 ---- */
#define GS_NONE 0
#define GS_KANJI 1
#define GS_ALNUM 2
#define GS_HIRA 3
#define GS_KATA 4
#define GS_X0201K 5
#define GS_UNK1 6
#define GS_UNK2 7
static int put_u8(unsigned char *o, int n, int max, unsigned cp) {
    if (cp < 0x80) { if (n + 1 < max) o[n++] = (unsigned char)cp; }
    else if (cp < 0x800) { if (n + 2 < max) { o[n++] = 0xc0 | (cp >> 6); o[n++] = 0x80 | (cp & 0x3f); } }
    else { if (n + 3 < max) { o[n++] = 0xe0 | (cp >> 12); o[n++] = 0x80 | ((cp >> 6) & 0x3f); o[n++] = 0x80 | (cp & 0x3f); } }
    return n;
}
static int gset_of(int two, unsigned f) {
    if (two) return f == 0x42 || f == 0x39 ? GS_KANJI : GS_UNK2;
    switch (f) {
        case 0x4a: case 0x36: return GS_ALNUM;
        case 0x30: case 0x37: return GS_HIRA;
        case 0x31: case 0x38: return GS_KATA;
        case 0x49: return GS_X0201K;
        default: return GS_UNK1;
    }
}
/* hira/kata の 0x21〜0x7E → Unicode */
static unsigned kana_cp(int set, unsigned b) {
    unsigned base = set == GS_HIRA ? 0x3041 : 0x30a1;
    if (b >= 0x21 && b <= (set == GS_HIRA ? 0x73u : 0x76u)) return base + (b - 0x21);
    switch (b) {
        case 0x77: return set == GS_HIRA ? 0x309d : 0x30fd;
        case 0x78: return set == GS_HIRA ? 0x309e : 0x30fe;
        case 0x79: return 0x30fc; case 0x7a: return 0x3002; case 0x7b: return 0x300c; case 0x7c: return 0x300d;
        case 0x7d: return 0x3001; case 0x7e: return 0x30fb;
    }
    return '?';
}
/* ARIB STD-B24 の8単位符号(初期状態: G0=漢字 G1=英数 G2=ひらがな G3=カタカナ(放送の運用に合わせた。実際に1b7c+カタカナで来る)、GL=G0 GR=G2)を UTF-8 にする。戻り値は出力バイト数 */
static int arib_to_utf8(const unsigned char *s, int len, unsigned char *o, int max) {
    int g[4], gl = 0, gr = 2, ss = -1, i = 0, n = 0;
    g[0] = GS_KANJI; g[1] = GS_ALNUM; g[2] = GS_HIRA; g[3] = GS_KATA;
    while (i < len) {
        unsigned b = s[i++]; int set, hi = b >= 0xa1 && b <= 0xfe, gl_ok = b >= 0x21 && b <= 0x7e;
        if (b == 0x0f) { gl = 0; continue; } if (b == 0x0e) { gl = 1; continue; }
        if (b == 0x19) { ss = 2; continue; } if (b == 0x1d) { ss = 3; continue; }
        if (b == 0x1b && i < len) {
            unsigned c = s[i++];
            if (c == 0x6e) gl = 2; else if (c == 0x6f) gl = 3; else if (c == 0x7e) gr = 1; else if (c == 0x7d) gr = 2; else if (c == 0x7c) gr = 3;
            else if (c >= 0x28 && c <= 0x2b && i < len) { unsigned f = s[i++]; if (f == 0x20 && i < len) i++; else g[c - 0x28] = gset_of(0, f); }
            else if (c == 0x24 && i < len) {
                unsigned d = s[i++];
                if (d >= 0x29 && d <= 0x2b && i < len) { unsigned f = s[i++]; if (f == 0x20 && i < len) i++; else g[d - 0x28] = gset_of(1, f); }
                else g[0] = gset_of(1, d);
            }
            continue;
        }
        if (b == 0x20 || b == 0xa0) { n = put_u8(o, n, max, ' '); continue; }
        if (!gl_ok && !hi) continue;
        set = ss >= 0 ? g[ss] : (hi ? g[gr] : g[gl]); ss = -1;
        if (hi) b -= 0x80;
        if (set == GS_KANJI || set == GS_UNK2) {
            unsigned c2, cp;
            if (i >= len) break;
            c2 = s[i++] & 0x7f;
            cp = (set == GS_KANJI && b >= 0x21 && b <= 0x74 && c2 >= 0x21 && c2 <= 0x7e) ? jis0208[(b - 0x21) * 94 + (c2 - 0x21)] : 0;
            n = put_u8(o, n, max, cp ? cp : '?');
        } else if (set == GS_ALNUM) n = put_u8(o, n, max, b);
        else if (set == GS_HIRA || set == GS_KATA) n = put_u8(o, n, max, kana_cp(set, b));
        else if (set == GS_X0201K) n = put_u8(o, n, max, b >= 0x21 && b <= 0x5f ? 0xff61 + (b - 0x21) : '?');
        else n = put_u8(o, n, max, '?');
    }
    if (n < max) o[n] = 0;
    return n;
}

struct sdt_ent { unsigned long sid; unsigned char name[100]; };
static struct sdt_ent sdt_tab[MAX_SEC]; static int nsdt;
static void sdt_parse(const unsigned char *s) {
    unsigned long ln = (((s[1] & 0xf) << 8) | s[2]) + 3, e = 11;
    while (e + 5 <= ln - 4 && nsdt < MAX_SEC) {
        unsigned long sid = (s[e] << 8) | s[e + 1], dl = ((s[e + 3] & 0xf) << 8) | s[e + 4], d = e + 5, de = e + 5 + dl;
        int k;
        for (k = 0; k < nsdt; k++) if (sdt_tab[k].sid == sid) break;
        if (k == nsdt && de <= ln - 4) {
            for (; d + 2 <= de; d += 2 + s[d + 1]) {
                if (s[d] == 0x48 && d + 4 <= de) {          /* サービス記述子: type, provider長+名, service名長+名 */
                    unsigned long pl = s[d + 3], nl;
                    if (d + 4 + pl >= de) break;
                    nl = s[d + 4 + pl];
                    if (d + 5 + pl + nl > de) nl = de - (d + 5 + pl);
                    sdt_tab[k].sid = sid; arib_to_utf8(s + d + 5 + pl, (int)nl, sdt_tab[k].name, sizeof(sdt_tab[k].name));
                    nsdt++;
                    break;
                }
            }
        }
        e = de;
    }
}
/* PID 0x11 のセクションの組み立て(SDT 専用)。衛星は他 TS の SDT・BAT が詰めて並び、自 TS の SDT の末尾と
 * 次のセクションの先頭が同じパケットに入る。feed() は末尾側を捨てるので、局名が取れないことがある(Issue #15) */
static unsigned char sdt_buf[1300]; static unsigned long sdt_have, sdt_cc; static unsigned sdt_seen; static int sdt_done;
static void sdt_take(void) {	/* 揃ったセクションを先頭から順に取り出す */
    unsigned long ln, k;
    while (sdt_have >= 3) {
        if (sdt_buf[0] == 0xff) { sdt_have = 0; return; }	/* 詰め物 */
        ln = (((sdt_buf[1] & 0xf) << 8) | sdt_buf[2]) + 3;
        if (ln > 1024) { sdt_have = 0; return; }
        if (sdt_have < ln) return;
        if (sdt_buf[0] == 0x42 && ln >= 15) {
            unsigned sn = sdt_buf[6], ls = sdt_buf[7];
            if (!(sdt_seen & (1u << (sn & 7)))) { sdt_seen |= 1u << (sn & 7); sdt_parse(sdt_buf); }
            if (sdt_seen == (1u << ((ls & 7) + 1)) - 1) sdt_done = 1;
        }
        for (k = ln; k < sdt_have; k++) sdt_buf[k - ln] = sdt_buf[k];
        sdt_have -= ln;
    }
}
static void sdt_add(const unsigned char *p, unsigned long n) {
    while (n-- && sdt_have < sizeof(sdt_buf)) sdt_buf[sdt_have++] = *p++;
    sdt_take();
}
static void sdt_feed(const unsigned char *q) {
    unsigned long af = (q[3] >> 4) & 3, cc = q[3] & 0xf, pln = 184; const unsigned char *pl = q + 4;
    if ((((q[1] & 0x1f) << 8) | q[2]) != 0x11 || !(af & 1)) return;
    if (af & 2) { if (q[4] >= 183) return; pl = q + 5 + q[4]; pln = 183 - q[4]; }
    if (sdt_have) {
        if (cc == sdt_cc) return;			/* 重複パケット */
        if (cc != ((sdt_cc + 1) & 0xf)) sdt_have = 0;	/* 欠けたら、集めかけは捨てる */
    }
    sdt_cc = cc;
    if (q[1] & 0x40) {
        unsigned long ptr = pl[0];
        if (ptr + 1 > pln) return;
        if (sdt_have) sdt_add(pl + 1, ptr);		/* 前のセクションの末尾 */
        sdt_have = 0;
        sdt_add(pl + 1 + ptr, pln - 1 - ptr);
    } else if (sdt_have) sdt_add(pl, pln);
}
/* PSIストリームから PID 0x11 の SDT(自TS, table_id 0x42)を集める */
static void collect_sdt(unsigned long tmo_ms) {
    unsigned long t0 = now_ms();
    nsdt = 0; sdt_have = 0; sdt_seen = 0; sdt_done = 0;
    while (now_ms() - t0 < tmo_ms && !stop_flag) {
        unsigned char *p; unsigned long sz, k;
        if (!recv_pt(500, &p, &sz)) continue;
        for (k = 0; k + 188 <= sz; k += 188) if (p[k] == 0x47) {
            sdt_feed(p + k);
            if (sdt_done) return;
        }
    }
}
static const char *sdt_name(unsigned long sid) { int k; for (k = 0; k < nsdt; k++) if (sdt_tab[k].sid == sid) return (const char *)sdt_tab[k].name; return 0; }

/* サービス一覧のキャッシュ: /var/lib/nasne-recpt1/services.tsv(「ch<TAB>sid(10進)<TAB>名前」)。/playlist.m3u8 が使う */
#define CACHE_DIR "/var/lib/nasne-recpt1"
#define CACHE_TMP CACHE_DIR "/services.tsv.tmp"
#define CACHE_FILE CACHE_DIR "/services.tsv"
static long cache_fd = -1;

/* チャンネルスキャン: UHF 13〜62 を順に選局し、ロックしたものについてサービス一覧を出力 */
/* 衛星の SDT は約 3 秒おきに届くことがある(短いと局名が空になる。Issue #15)。そろえば早く抜けるので、長く待つのは取れないときだけ */
#define SAT_SDT_MS 10000
/* BSスキャン用トランスポンダ・スロット一覧 */
static const struct { unsigned char ch; unsigned char slot; } BS_SCAN_TP[] = {
    { 1, 0 }, { 1, 1 }, { 1, 2 },
    { 3, 0 }, { 3, 1 }, { 3, 2 },
    { 5, 0 }, { 5, 1 },
    { 9, 0 }, { 9, 1 }, { 9, 2 },
    { 11, 0 }, { 11, 1 }, { 11, 2 },
    { 13, 0 }, { 13, 1 }, { 13, 2 },
    { 15, 0 }, { 15, 1 }, { 15, 2 },
    { 19, 0 }, { 19, 1 }, { 19, 2 }, { 19, 3 },
    { 21, 0 }, { 21, 1 }, { 21, 2 },
    { 23, 0 }, { 23, 1 }, { 23, 2 }, { 23, 3 },
};

/* チャンネルスキャン: mode 0=地デジのみ, 1=衛星(BS/CS)のみ, 2=全チャンネル(地デジ+BS/CS) */
/* スキャン用のチューナー確保。他(録画・視聴・Mirakurun の番組表の取得)が使っていて(rc==3)も、すぐには諦めず、最大60秒、空くのを待つ */
static int acquire_for_scan(int is_sat) {
    int rc = acquire_tuner(is_sat);
    if (rc == 3) {
        unsigned long w;
        err("チューナーが使用中です(録画・視聴・番組表の取得)。空くのを最大60秒待ちます\n");
        for (w = 0; w < 60000 && rc == 3; w += 100) { msleep(100); rc = acquire_tuner(is_sat); }
    }
    return rc;
}
static int scan(int ofd, int mode) {
    unsigned long ch; int rc;
    out_fd = ofd; stop_flag = 0;
    sys3(SYS_mkdir, (long)"/var/lib", 0755, 0); sys3(SYS_mkdir, (long)CACHE_DIR, 0755, 0);
    cache_fd = sys3(SYS_open, (long)CACHE_TMP, 0x100 | 0x200 | 0x1 /* O_CREAT|O_TRUNC|O_WRONLY(MIPS) */, 0644);

    /* 1. 地デジスキャン (mode 0 または 2) */
    if ((mode == 0 || mode == 2) && !stop_flag) {
        rc = acquire_for_scan(0);
        if (rc) { err("地デジチューナーを確保できない\n"); if (cache_fd >= 0) sys3(SYS_close, cache_fd, 0, 0); return rc; }
        for (ch = 13; ch <= 62 && !stop_flag; ch++) {
            unsigned long hz = uhf_hz(ch); int i;
            if (!fe_tune_quick(hz)) continue;
            clr(ob_pt, 0x484 / 4 + 2);
            ob_pt[0xac / 4] = 0x800000; ob_pt[0xbc / 4] = 0; ob_pt[0xc8 / 4] = 0xffff; ob_pt[0xd0 / 4] = 0x10000;
            if (ioc(ob_pt, 0x484, 0x2d, 2000) != 1) continue;
            h_pt0 = ob_pt[0xa4 / 4]; h_pt1 = ob_pt[0xa8 / 4]; jn_sync(); prev_pt = 0xff;
            discover(0, 4000);
            collect_sdt(2500);
            close_streams();
            outs("ch="); outdec(ch); outs(" freq="); outdec(hz / 1000); outs("kHz");
            for (i = 0; i < nsvc; i++) if (svcs[i].ok) {
                const char *nm = sdt_name(svcs[i].pn); int tv = svcs[i].vpid != 0 && !svcs[i].seg1;
                outs(" sid=0x"); hexw(svcs[i].pn); outs(tv ? "(tv)" : svcs[i].seg1 ? "(1seg)" : "(data)");
                if (nm && *nm) { outs(" name=\""); { const char *q; for (q = nm; *q; q++) { char c[2]; c[0] = *q == '"' ? '\'' : *q; c[1] = 0; outs(c); } } outs("\""); }
                if (tv && cache_fd >= 0) {
                    char tmp[12]; unsigned long v = ch; int ti = 11; tmp[ti] = 0; do { tmp[--ti] = '0' + v % 10; v /= 10; } while (v);
                    sys3(SYS_write, cache_fd, (long)(tmp + ti), slen(tmp + ti)); sys3(SYS_write, cache_fd, (long)"\t", 1);
                    v = svcs[i].pn; ti = 11; tmp[ti] = 0; do { tmp[--ti] = '0' + v % 10; v /= 10; } while (v);
                    sys3(SYS_write, cache_fd, (long)(tmp + ti), slen(tmp + ti)); sys3(SYS_write, cache_fd, (long)"\t", 1);
                    if (nm && *nm) sys3(SYS_write, cache_fd, (long)nm, slen(nm));
                    sys3(SYS_write, cache_fd, (long)"\n", 1);
                }
            }
            outs("\n");
        }
        release_tuner();
    }

    /* 2. 衛星 (BS/CS) スキャン (mode 1 または 2) */
    if ((mode == 1 || mode == 2) && !stop_flag) {
        int idx;
        rc = acquire_for_scan(1);
        if (rc) { err(rc == 3 ? "衛星チューナーを確保できない(ずっと使用中)\n" : "衛星チューナーを確保できない\n"); if (cache_fd >= 0) sys3(SYS_close, cache_fd, 0, 0); return rc; }

        /* BSスキャン */
        for (idx = 0; idx < (int)(sizeof(BS_SCAN_TP) / sizeof(BS_SCAN_TP[0])) && !stop_flag; idx++) {
            unsigned long bsch = BS_SCAN_TP[idx].ch;
            unsigned long slot = BS_SCAN_TP[idx].slot;
            unsigned long ts_id = get_bs_tsid(bsch, slot);
            unsigned long if_khz = (11727480UL + ((bsch - 1) / 2) * 38360UL) - LO_KHZ;
            int i;
            char ch_name[16]; int cni = 0;

            ch_name[cni++] = 'B'; ch_name[cni++] = 'S';
            ch_name[cni++] = '0' + (bsch / 10); ch_name[cni++] = '0' + (bsch % 10);
            ch_name[cni++] = '_'; ch_name[cni++] = '0' + slot; ch_name[cni] = 0;

            if (!fe_tune_s(if_khz, ts_id)) continue;
            clr(ob_pt, 0x484 / 4 + 2);
            ob_pt[0xac / 4] = 0x800000; ob_pt[0xbc / 4] = 1; ob_pt[0xc8 / 4] = 0xffff; ob_pt[0xd0 / 4] = 0x10000;
            if (ioc(ob_pt, 0x484, 0x2d, 2000) != 1) continue;
            h_pt0 = ob_pt[0xa4 / 4]; h_pt1 = ob_pt[0xa8 / 4]; jn_sync(); prev_pt = 0xff;
            discover(0, 3500);
            collect_sdt(SAT_SDT_MS);
            close_streams();

            outs("channel="); outs(ch_name); outs(" tsid=0x"); hexw(ts_id);
            for (i = 0; i < nsvc; i++) if (svcs[i].ok) {
                const char *nm = sdt_name(svcs[i].pn); int tv = svcs[i].vpid != 0 && !svcs[i].seg1;
                outs(" sid=0x"); hexw(svcs[i].pn); outs(tv ? "(tv)" : svcs[i].seg1 ? "(1seg)" : "(data)");
                if (nm && *nm) { outs(" name=\""); { const char *q; for (q = nm; *q; q++) { char c[2]; c[0] = *q == '"' ? '\'' : *q; c[1] = 0; outs(c); } } outs("\""); }
                if (tv && cache_fd >= 0) {
                    char tmp[12]; unsigned long v = svcs[i].pn; int ti = 11;
                    sys3(SYS_write, cache_fd, (long)ch_name, slen(ch_name)); sys3(SYS_write, cache_fd, (long)"\t", 1);
                    tmp[ti] = 0; do { tmp[--ti] = '0' + v % 10; v /= 10; } while (v);
                    sys3(SYS_write, cache_fd, (long)(tmp + ti), slen(tmp + ti)); sys3(SYS_write, cache_fd, (long)"\t", 1);
                    if (nm && *nm) sys3(SYS_write, cache_fd, (long)nm, slen(nm));
                    sys3(SYS_write, cache_fd, (long)"\n", 1);
                }
            }
            outs("\n");
        }

        /* CSスキャン (ND2〜ND24 偶数) */
        for (ch = 2; ch <= 24 && !stop_flag; ch += 2) {
            unsigned long ts_id = get_cs_tsid(ch);
            unsigned long if_khz = (12291000UL + ((ch - 2) / 2) * 40000UL) - LO_KHZ;
            int i;
            if (!fe_tune_s(if_khz, ts_id)) continue;
            clr(ob_pt, 0x484 / 4 + 2);
            ob_pt[0xac / 4] = 0x800000; ob_pt[0xbc / 4] = 1; ob_pt[0xc8 / 4] = 0xffff; ob_pt[0xd0 / 4] = 0x10000;
            if (ioc(ob_pt, 0x484, 0x2d, 2000) != 1) continue;
            h_pt0 = ob_pt[0xa4 / 4]; h_pt1 = ob_pt[0xa8 / 4]; jn_sync(); prev_pt = 0xff;
            discover(0, 3500);
            collect_sdt(SAT_SDT_MS);
            close_streams();

            outs("channel=CS"); outdec(ch); outs(" tsid=0x"); hexw(ts_id);
            for (i = 0; i < nsvc; i++) if (svcs[i].ok) {
                const char *nm = sdt_name(svcs[i].pn); int tv = svcs[i].vpid != 0 && !svcs[i].seg1;
                outs(" sid=0x"); hexw(svcs[i].pn); outs(tv ? "(tv)" : svcs[i].seg1 ? "(1seg)" : "(data)");
                if (nm && *nm) { outs(" name=\""); { const char *q; for (q = nm; *q; q++) { char c[2]; c[0] = *q == '"' ? '\'' : *q; c[1] = 0; outs(c); } } outs("\""); }
                if (tv && cache_fd >= 0) {
                    char ch_name[16]; int cni = 0; char tmp[12]; unsigned long v; int ti;
                    ch_name[cni++] = 'C'; ch_name[cni++] = 'S';
                    if (ch >= 10) { ch_name[cni++] = '0' + (ch / 10); ch_name[cni++] = '0' + (ch % 10); }
                    else { ch_name[cni++] = '0' + ch; }
                    ch_name[cni++] = '_';
                    v = svcs[i].pn; ti = 11; tmp[ti] = 0; do { tmp[--ti] = '0' + v % 10; v /= 10; } while (v);
                    while (tmp[ti]) ch_name[cni++] = tmp[ti++];
                    ch_name[cni] = 0;

                    sys3(SYS_write, cache_fd, (long)ch_name, slen(ch_name)); sys3(SYS_write, cache_fd, (long)"\t", 1);
                    v = svcs[i].pn; ti = 11; tmp[ti] = 0; do { tmp[--ti] = '0' + v % 10; v /= 10; } while (v);
                    sys3(SYS_write, cache_fd, (long)(tmp + ti), slen(tmp + ti)); sys3(SYS_write, cache_fd, (long)"\t", 1);
                    if (nm && *nm) sys3(SYS_write, cache_fd, (long)nm, slen(nm));
                    sys3(SYS_write, cache_fd, (long)"\n", 1);
                }
            }
            outs("\n");
        }
        release_tuner();
    }

    if (cache_fd >= 0) {
        sys3(SYS_close, cache_fd, 0, 0); cache_fd = -1;
        if (!stop_flag) sys3(SYS_rename, (long)CACHE_TMP, (long)CACHE_FILE, 0);      /* 最後まで走ったときだけ置き換える */
    }
    return 0;
}

/* リクエストの Host: ヘッダ(無ければ空)を取り出す */
static int get_host(const char *req, char *out, int max) {
    const char *q; int n = 0;
    for (q = req; *q; q++) {
        if ((q == req || q[-1] == '\n') && (q[0] | 32) == 'h' && (q[1] | 32) == 'o' && (q[2] | 32) == 's' && (q[3] | 32) == 't' && q[4] == ':') {
            q += 5; while (*q == ' ') q++;
            while (*q && *q != '\r' && *q != '\n' && n < max - 1) out[n++] = *q++;
            break;
        }
    }
    out[n] = 0; return n;
}
static void send_playlist(int sock, const char *req) {
    static char buf[16384]; char host[128]; long f, r, total = 0; int hl = get_host(req, host, sizeof(host)), i, start;
    static char out[24576]; int on = 0;
    f = sys3(SYS_open, (long)CACHE_FILE, 0, 0);
    if (f < 0) { http_status(sock, "HTTP/1.0 404 Not Found", "サービス一覧のキャッシュがありません。先に /scan を実行してください\n"); return; }
    while ((r = sys3(SYS_read, f, (long)(buf + total), sizeof(buf) - 1 - total)) > 0) total += r;
    sys3(SYS_close, f, 0, 0); buf[total] = 0;
    if (!hl) { host[0] = 0; }
#define OPUT(str) do { const char *z_ = (str); while (*z_ && on < (int)sizeof(out) - 1) out[on++] = *z_++; } while (0)
    OPUT("#EXTM3U\n");
    for (i = 0, start = 0; i <= total; i++) {
        if (i == total || buf[i] == '\n') {
            if (i > start) {
                char *ln = buf + start; char *t1, *t2; char chs[16], sidd[12], sidh[8]; unsigned long sid = 0; int k;
                buf[i] = 0;
                t1 = ln; while (*t1 && *t1 != '\t') t1++;
                if (*t1) { *t1++ = 0; t2 = t1; while (*t2 && *t2 != '\t') t2++; if (*t2) *t2++ = 0; else t2 = t1 + slen(t1); }
                else t2 = t1;
                for (k = 0; k < 15 && ln[k]; k++) chs[k] = ln[k]; chs[k] = 0;
                for (k = 0; k < 11 && t1[k]; k++) sidd[k] = t1[k]; sidd[k] = 0;
                sid = parse_dec(sidd);
                for (k = 0; k < 4; k++) { int nb = (sid >> ((3 - k) * 4)) & 0xf; sidh[k] = nb < 10 ? '0' + nb : 'a' + nb - 10; } sidh[4] = 0;
                if ((chs[0] | 32) == 'b' && (chs[1] | 32) == 's') {
                    OPUT("#EXTINF:-1 group-title=\"BS\",");
                } else if ((chs[0] | 32) == 'c' && (chs[1] | 32) == 's') {
                    OPUT("#EXTINF:-1 group-title=\"CS\",");
                } else {
                    OPUT("#EXTINF:-1 group-title=\"UHF\",");
                }
                if (*t2) OPUT(t2); else { OPUT(chs); OPUT(" 0x"); OPUT(sidh); }
                OPUT("\nhttp://"); OPUT(host); OPUT("/tuner/"); OPUT(chs); OPUT("?sid=0x"); OPUT(sidh); OPUT("\n");
            }
            start = i + 1;
        }
    }
#undef OPUT
    { const char *h = "HTTP/1.0 200 OK\r\nContent-Type: audio/x-mpegurl; charset=utf-8\r\nCache-Control: no-cache\r\nConnection: close\r\n"; sys3(4004, sock, (long)h, slen(h)); http_end_headers(sock); }
    sys3(4004, sock, (long)out, on);
}


/* ---- 担当プロセス方式 (Issue #12) ----
 * 段階1 (地デジ担当のみの骨格): --dual-tuner のとき、待ち受け親が地デジの接続 fd を
 * SCM_RIGHTS で地デジ担当プロセスへ渡し、担当が session() を1つずつ直列に実行する。
 * 段階2からは地デジ担当が GENERIC を開いたまま使い回す (owner_keep_g。PSI/SECUREDTS は開き直す)。
 * 段階3: 衛星担当を追加し、両系統とも担当が処理する。U3 の閉じ処理 (共有ファイル方式 +
 * アイドル上限なし) と、U8 の深さ制限・503 化・待ち上限、親の先読み poll 化を実装する。
 *
 * U10 の判断 (要求の伝達形式): リクエスト文字列ではなく、解釈済みのパラメータを
 * 固定長構造体で渡す。解釈 (parse_tuner_target) を親と子で共用することで、担当側に
 * HTTP パースを持ち込まず、解釈の複製による食い違いも避けられる。session() の
 * 引数そのものなので、移行の差分も最小になる。
 * U3 の判断 (閉じ処理。2026-11-14 本人承認): 各担当が自系統の busy/idle を状態ファイルに
 * 書き、相手の状態とレガシー排他の有無を見て「両系統とも無セッション」を判定する。
 * 閉じる直前にもう一度読み直し、busy になっていたらやめる (競合ガード)。
 * アイドル保持に上限は設けない。
 * U8 の扱い (段階3): 親が担当ごとに在庫数 (処理中 + キュー中) を数え、上限
 * (OWNER_QUEUE_MAX) を超える要求は親がその場で 503 を返す。要求には投入時刻を付け、
 * 担当が取り出した時点で待ち上限 (OWNER_QUEUE_WAIT_MS) を超えていたら担当が 503 を返す。
 * 処理完了は担当から完了通知 (8バイト) が同じ socketpair で戻り、親が振り分けや
 * accept の合間に排出し在庫数を減らす。親の先読みは poll で待ち時間 (3秒) を付け、
 * 何も送らない接続で親が固まらないようにする。 */
#define OWNER_MSG_MAGIC 0x4f574e52UL	/* "OWNR" */
struct owner_req { unsigned long magic, freq_val, ts_id, want_sid, dur_ms, si, rsv0, h264, prog, bps, hd720; };	/* prog / bps / hd720: この要求の H.264 の画質(h264 が 0 なら使わない) */

#define OWNER_QUEUE_MAX 4				/* U8: 担当1つあたりの在庫上限 (処理中1 + キュー3) */
#define OWNER_QUEUE_WAIT_MS 30000UL			/* U8: 要求がキューで待てる上限 (超過は担当側で 503) */
#define OWNER_NOTE_MAGIC 0x444f4e45UL			/* U8: 完了通知 "DONE" の4バイト並び */
struct owner_slot { long pid, sock; int inflight; unsigned long dbuf; int dlen; };
static struct owner_slot owners[2];			/* 親側: 担当の状態 (index 0 = 地デジ、1 = 衛星)。pid/sock は listen_port で -1 に初期化する (静的 0 のままだと sock=0 を開いていると誤認する) */
static long g_listen_fd = -1;		/* 親側: listen ソケット (担当 fork 時に子側で閉じるため) */
static volatile int parent_term;	/* 親側: SIGTERM/SIGINT を受けた */

/* HTTP のチューナーリクエスト (<ch>?sid=..&tsid=..&sec=..&si=..) の解釈。
 * 成功したら 1 を返し、結果を出力引数へ入れる。0 は解釈不能 (呼び出し側が 400 を返す)。
 * 従来は listen_port の子プロセス内にあった解釈を関数化したもので、解釈規則は従来と同一。
 * 担当方式の振り分け (親) と従来方式 (子) が共用する。 */
static int q_bad;		/* 直前の解釈で、progressive= / bitrate= の値が正しくなかった(400 の本文を変えるため) */
static int parse_tuner_target(const char *p, char *ch_buf, int *is_sat, unsigned long *freq_val, unsigned long *ts_id, unsigned long *want_sid, unsigned long *dur_ms, int *si, struct h264_q *q) {
    int ci = 0, sat = 0, sival = 0;
    unsigned long sid = 0, tsid = 0, sec = 0, parsed_ts_id = 0, freq = 0;
    while (*p && *p != '?' && *p != '&' && *p != ' ' && *p != '\r' && *p != '\n' && ci < 31) {
        ch_buf[ci++] = *p++;
    }
    ch_buf[ci] = 0;
    q->prog = h264_prog ? 1 : 0; q->bps = h264_bps; q->hd720 = 0; q_bad = 0;
    while (*p == '?' || *p == '&') {
        p++;
        if (starts(p, "sid=")) {
            p += 4;
            if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { p += 2; while ((*p >= '0' && *p <= '9') || ((*p | 32) >= 'a' && (*p | 32) <= 'f')) { sid = sid * 16 + (*p <= '9' ? *p - '0' : (*p | 32) - 'a' + 10); p++; } }
            else while (*p >= '0' && *p <= '9') { sid = sid * 10 + (*p - '0'); p++; }
        } else if (starts(p, "tsid=")) {
            p += 5;
            tsid = 0;
            if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { p += 2; while ((*p >= '0' && *p <= '9') || ((*p | 32) >= 'a' && (*p | 32) <= 'f')) { tsid = tsid * 16 + (*p <= '9' ? *p - '0' : (*p | 32) - 'a' + 10); p++; } }
            else while (*p >= '0' && *p <= '9') { tsid = tsid * 10 + (*p - '0'); p++; }
        } else if (starts(p, "sec=")) { p += 4; while (*p >= '0' && *p <= '9') { sec = sec * 10 + (*p - '0'); p++; } }
        else if (starts(p, "si=")) { p += 3; sival = (*p == '1'); while (*p >= '0' && *p <= '9') p++; }
        else if (starts(p, "progressive=")) {		/* H.264 で返すときだけ効く。1=プログレッシブ、0=放送のまま(インターレース) */
            p += 12;
            if ((*p == '0' || *p == '1') && !(p[1] >= '0' && p[1] <= '9')) q->prog = (unsigned long)(*p++ - '0'); else q_bad = 1;
        } else if (starts(p, "size=")) {		/* 同上。720=1280x720 に縮める。無ければ放送のままの大きさ */
            p += 5;
            if (starts(p, "720") && !(p[3] >= '0' && p[3] <= '9')) { q->hd720 = 1; p += 3; } else q_bad = 1;
        } else if (starts(p, "bitrate=")) {		/* 同上。映像の目標(bit/s) */
            unsigned long v = 0; int nd = 0;
            p += 8;
            while (*p >= '0' && *p <= '9') { if (nd++ < 8) v = v * 10 + (*p - '0'); p++; }	/* 8 桁までなら桁あふれしない */
            if (!nd || nd > 8 || v < H264_BPS_MIN || v > H264_BPS_MAX) q_bad = 1; else q->bps = v;
        }
        else break;
        if (q_bad) return 0;		/* 違う画質で黙って始めない */
    }
    if (!parse_channel_str(ch_buf, &sat, &freq, &parsed_ts_id)) return 0;
    if (!tsid) tsid = parsed_ts_id;
    *is_sat = sat; *freq_val = freq; *ts_id = tsid; *want_sid = sid; *dur_ms = sec * 1000; *si = sival;
    return 1;
}

/* msghdr / cmsghdr を自前で組む (libc なし。MIPS o32 は全フィールド 4 バイト)。
 * cmsg: cmsg_len=16, cmsg_level=SOL_SOCKET (MIPS では 0xffff), cmsg_type=SCM_RIGHTS (1), データ = fd 1個。 */
static int owner_send_req(long sock, int cfd, const struct owner_req *rq) {
    unsigned long ctl[4]; unsigned long iov[2]; unsigned long mh[7]; long r;
    ctl[0] = 16; ctl[1] = 0xffff; ctl[2] = 1; ctl[3] = (unsigned long)cfd;
    iov[0] = (unsigned long)rq; iov[1] = sizeof(*rq);
    mh[0] = 0; mh[1] = 0; mh[2] = (unsigned long)iov; mh[3] = 1; mh[4] = (unsigned long)ctl; mh[5] = 16; mh[6] = 0;
    r = sys3(SYS_sendmsg, sock, (long)mh, 0);
    return r == (long)sizeof(*rq) ? 0 : -1;
}
static int owner_recv_req(long sock, struct owner_req *rq, int *cfd_out) {
    unsigned long ctl[4]; unsigned long iov[2]; unsigned long mh[7]; long r; int i;
    for (i = 0; i < 4; i++) ctl[i] = 0;
    iov[0] = (unsigned long)rq; iov[1] = sizeof(*rq);
    mh[0] = 0; mh[1] = 0; mh[2] = (unsigned long)iov; mh[3] = 1; mh[4] = (unsigned long)ctl; mh[5] = 16; mh[6] = 0;
    r = sys3(SYS_recvmsg, sock, (long)mh, 0);
    if (r != (long)sizeof(*rq)) return -1;
    if (rq->magic != OWNER_MSG_MAGIC) return -1;
    if (ctl[0] < 16 || ctl[1] != 0xffff || ctl[2] != 1) return -1;
    *cfd_out = (int)ctl[3];
    return 0;
}

/* 接続先が既に切断しているか。
 * 切断済みの要求でも開始処理 (選局・discover・ACTIVATE) をフルに行うと、1件ごとに数秒かかり、
 * ザッピング後にキューが詰まって生きている要求の応答まで遅れる (段階2テスト S4 で実測: reuse は
 * 回るが直後の通常セッションが 12 秒で応答しなかった)。開始前に捨てることで蓄積を防ぐ。
 * 判定方法: 当初は poll の POLLHUP/POLLERR だけを見たが、TCP では相手の close は POLLHUP ではなく
 * POLLIN (EOF を読める状態) として現れるため全く検知できなかった (再テスト R2 で実測: skip=0)。
 * そこで、POLLIN が立っている場合は recv(MSG_PEEK | MSG_DONTWAIT) で 1 バイト覗き、0 (EOF) なら
 * 切断と判定する。データが見える場合は生きている (または少なくとも切断ではない) として処理する。
 * MSG_DONTWAIT を付けるので、この確認で止まることはない。 */
static int owner_peer_gone(int cfd) {
    unsigned long pfd[2]; long r; unsigned long rev; char b;
    pfd[0] = (unsigned long)cfd; pfd[1] = 0x19;	/* pollfd: fd, events = POLLIN(0x01) | POLLERR(0x08) | POLLHUP(0x10) */
    r = sys3(SYS_poll, (long)pfd, 1, 0);
    if (r <= 0) return 0;
    rev = (pfd[1] >> 16) & 0xffff;			/* revents は上位16ビット */
    if (rev & 0x18) return 1;				/* POLLERR / POLLHUP */
    if (rev & 0x01) {
        r = sys6(SYS_recv, cfd, (long)&b, 1, 0x42, 0, 0);	/* MSG_PEEK(0x02) | MSG_DONTWAIT(0x40) */
        if (r == 0) return 1;				/* EOF: 相手が閉じた */
    }
    return 0;
}

/* 担当のログ (系統タグ付き)。olgx(band, "ready", 0) のように使う。 */
static void olgx(int band, const char *tail, unsigned long v) {
    char b[96]; int i = 0; const char *p;
    p = "owner("; while (*p) b[i++] = *p++;
    b[i++] = band ? 'S' : 'T';
    p = "): "; while (*p) b[i++] = *p++;
    while (*tail && i < 92) b[i++] = *tail++;
    b[i] = 0;
    lgx(b, v);
}

static int put_ul(char *out, int i, unsigned long v) {
    unsigned long d = 1;
    while (v / d >= 10) d *= 10;
    while (d) { out[i++] = (char)('0' + (v / d) % 10); d /= 10; }
    return i;
}

/* ---- U3 の閉じ処理 (共有ファイル方式。2026-11-14 本人承認) ----
 * 各担当は自系統の状態を /tmp/nasne-recpt1-owner-<T|S>.state に
 * 「<pid> <連番> busy|idle」の1行で書き、tmp ファイル + rename で原子的に差し替える。
 * ファイルが無い = 相手は無セッション扱い。解釈できない内容は busy 扱い (安全側)。
 * busy と書いたプロセスが既に死んでいたら、その状態は無効として idle 扱いにする
 * (担当が異常終了しても、古い busy で永久に閉じられなくなる事態を避ける)。 */
#define OWNER_STATE_T "/tmp/nasne-recpt1-owner-T.state"
#define OWNER_STATE_S "/tmp/nasne-recpt1-owner-S.state"
static const char *owner_state_path(int band) { return band ? OWNER_STATE_S : OWNER_STATE_T; }

static void owner_state_write(int band, int busy) {
    static unsigned long seq = 0;
    char tmp[64], body[64]; int i = 0, j = 0; long f;
    const char *p = owner_state_path(band);
    while (p[i] && i < 52) { tmp[i] = p[i]; i++; }
    tmp[i++] = '.'; tmp[i++] = (char)('0' + (int)(seq % 10)); tmp[i] = 0;
    j = put_ul(body, j, (unsigned long)sys3(SYS_getpid, 0, 0, 0));
    body[j++] = ' ';
    j = put_ul(body, j, seq); seq++;
    body[j++] = ' ';
    if (busy) { body[j++] = 'b'; body[j++] = 'u'; body[j++] = 's'; body[j++] = 'y'; }
    else { body[j++] = 'i'; body[j++] = 'd'; body[j++] = 'l'; body[j++] = 'e'; }
    body[j++] = '\n'; body[j] = 0;
    f = sys3(SYS_open, (long)tmp, 0x301, 0644);	/* MIPS の O_WRONLY(1)|O_CREAT(0x100)|O_TRUNC(0x200)。x86 の値と違うので注意 */
    if (f < 0) return;
    sys3(SYS_write, f, (long)body, j);
    sys3(SYS_close, f, 0, 0);
    sys3(SYS_rename, (long)tmp, (long)owner_state_path(band), 0);
}

/* 相手担当の状態を読む。1 = busy、0 = idle (ファイル無し・書き手が死んでいる場合を含む)。 */
static int owner_state_read_busy(int band) {
    char b[64]; long f, n, pid = 0; int i = 0;
    f = sys3(SYS_open, (long)owner_state_path(band), 0, 0);
    if (f < 0) return 0;
    n = sys3(SYS_read, f, (long)b, 63);
    sys3(SYS_close, f, 0, 0);
    if (n <= 0) return 1;			/* 空 = 書き込み途中とみなして安全側 */
    b[n] = 0;
    while (b[i] >= '0' && b[i] <= '9') { pid = pid * 10 + (b[i] - '0'); i++; }
    if (b[i] != ' ' || pid <= 0) return 1;	/* 解釈不能は busy 扱い */
    i++;
    while (b[i] >= '0' && b[i] <= '9') i++;	/* 連番は読み捨て */
    if (b[i] != ' ') return 1;
    i++;
    if (sys3(SYS_kill, pid, 0, 0) < 0) return 0;	/* 書き手が死んでいれば状態は無効 */
    if (b[i] == 'b') return 1;
    if (b[i] == 'i') return 0;
    return 1;
}

/* 両系統とも無セッションなら、自分の GENERIC を閉じる (U3)。
 * 判定材料は (1) 相手担当の状態ファイル (2) レガシー排他 (従来プロセス・scan・別インスタンス
 * のセッション検出) の2つで、閉じる直前にもう一度両方を読み直す (競合ガード)。
 * (2) は閉じる方向に倒れることは決してない (補助ガード)。閉じるのは開いた担当自身だけ
 * (設計書 4.8)。アイドル保持に上限は設けないため、条件が成立しない間は保持し続ける。 */
static void owner_maybe_close_generic(int band) {
    if (!owner_has_g || !(h_g0 || h_g1) || fd < 0) return;	/* 保持していない */
    if (owner_state_read_busy(band ^ 1)) return;
    if (other_sessions_active()) return;
    msleep(100);					/* 相手が要求を取り出す瞬間との競合を避ける */
    if (owner_state_read_busy(band ^ 1)) return;	/* 競合ガード: 読み直し */
    if (other_sessions_active()) return;
    olgx(band, "both idle, close kept GENERIC", h_g0);
    clr(tb, 0xb4 / 4 + 2); tb[0xa4 / 4] = h_g0; tb[0xa8 / 4] = h_g1; tb[0xb0 / 4] = 0x400; ioc(tb, 0xb4, 0x2f, 5000);
    owner_has_g = 0; h_g0 = h_g1 = 0;
}

/* U8: 処理完了を親へ知らせる (8バイト: "DONE" + 系統 + 0埋め)。親は在庫数を減らす。 */
static void owner_send_done(long sock, int band) {
    unsigned char note[8];
    note[0] = 'D'; note[1] = 'O'; note[2] = 'N'; note[3] = 'E';
    note[4] = (unsigned char)band; note[5] = 0; note[6] = 0; note[7] = 0;
    sys3(SYS_write, sock, (long)note, 8);
}

/* socketpair に要求が来るのを最大 ms まで待つ。1 = 読める、0 = タイムアウト、-1 = 異常。
 * タイムアウトのたびに U3 の閉じ判定を行う (「両系統とも無セッション」の成立を検出する機会)。 */
static int owner_wait_req(long sock, int band, int ms) {
    unsigned long pfd[2]; long r; unsigned long rev;
    pfd[0] = (unsigned long)sock; pfd[1] = 0x01;	/* POLLIN */
    r = sys3(SYS_poll, (long)pfd, 1, ms);
    if (r < 0) return -1;
    if (r == 0) { owner_maybe_close_generic(band); return 0; }
    rev = (pfd[1] >> 16) & 0xffff;			/* revents は上位16ビット */
    if (rev & 0x01) return 1;
    if (rev & 0x18) return -1;				/* POLLERR / POLLHUP は recv 側で確定させる */
    return 0;
}

/* 担当プロセスの本体 (band: 0 = 地デジ、1 = 衛星)。要求を1件ずつ受け、session() を直列に実行する。
 * SIGTERM/SIGINT を受けたら、現在のセッションの終了処理 (session 内で term_flag を見る) の後、
 * または受信待ちの割り込みで、ループを抜けて終了する。 */
static int owner_main(long sock, int band) {
    struct owner_req rq; int cfd; int wr;
    owner_mode = 1; owner_keep_g = 1; logv = 1;		/* 段階2: GENERIC を使い回す */
    fd = -1;						/* グローバルの初期値は 0 で、「保持中のドライバ fd」の判定 (fd >= 0) が新規プロセスでも真になってしまうため、未オープンを明示する (段階2テスト S6 で実測) */
    set_sig(SIGINT_); set_sig(SIGTERM_); set_sig(SIGPIPE_);
    owner_state_write(band, 0);
    olgx(band, "ready", 0);
    for (;;) {
        wr = owner_wait_req(sock, band, 2000);
        if (wr == 0) continue;
        cfd = -1;
        if (owner_recv_req(sock, &rq, &cfd) < 0) {
            olgx(band, term_flag ? "terminate requested" : "channel closed/error, exit", 0);
            break;
        }
        owner_state_write(band, 1);
        if (term_flag) { sys3(SYS_close, cfd, 0, 0); olgx(band, "terminate before session", 0); owner_state_write(band, 0); break; }
        if (owner_peer_gone(cfd)) { olgx(band, "skip request, peer already gone", rq.freq_val); sys3(SYS_close, cfd, 0, 0); owner_state_write(band, 0); owner_send_done(sock, band); continue; }
        if (rq.rsv0 && (unsigned long)(now_ms() - rq.rsv0) > OWNER_QUEUE_WAIT_MS) {	/* U8: キュー待ち上限 */
            olgx(band, "queue wait exceeded, answer 503", rq.freq_val);
            http_status(cfd, "HTTP/1.0 503 Service Unavailable", "tuner busy\n");
            sys3(SYS_close, cfd, 0, 0); owner_state_write(band, 0); owner_send_done(sock, band); continue;
        }
        si_only = (int)rq.si; h264_mode = (int)rq.h264;
        if (h264_mode) { h264_prog = (int)rq.prog; h264_bps = rq.bps; h264_720 = (int)rq.hd720; }
        olgx(band, "session dispatch freq", rq.freq_val);
        session(band, rq.freq_val, rq.ts_id, rq.want_sid, rq.dur_ms, cfd, 1);
        sys3(SYS_close, cfd, 0, 0);
        owner_state_write(band, 0);
        owner_send_done(sock, band);
        if (term_flag) { olgx(band, "terminate after session", 0); break; }
        owner_maybe_close_generic(band);
    }
    /* 担当の終了処理: 保持中の GENERIC は、開いた担当自身が閉じる (設計書 4.8。親や他プロセスには閉じられない) */
    if (owner_has_g && (h_g0 || h_g1) && fd >= 0) {
        olgx(band, "close kept GENERIC", h_g0);
        clr(tb, 0xb4 / 4 + 2); tb[0xa4 / 4] = h_g0; tb[0xa8 / 4] = h_g1; tb[0xb0 / 4] = 0x400; ioc(tb, 0xb4, 0x2f, 5000);
        owner_has_g = 0; h_g0 = h_g1 = 0;
    }
    if (fd >= 0) { sys3(SYS_close, fd, 0, 0); fd = -1; }
    sys3(SYS_unlink, (long)owner_state_path(band), 0, 0);
    sys3(SYS_close, sock, 0, 0);
    olgx(band, "exit", 0);
    return 0;
}

/* 担当プロセスを (再) 起動する。成功で 0。 */
static int owner_start(int band) {
    long sv[2]; long pid;
    if (sys6(SYS_socketpair, 1, 2, 0, (long)sv, 0, 0) < 0) { olgx(band, "socketpair failed", 0); return -1; }
    pid = sys3(SYS_fork, 0, 0, 0);
    if (pid == 0) {
        long i;
        /* 親から継承した fd (listen ソケット、振り分け中の接続 fd、旧 socketpair 等) を全て閉じる。
         * 特に再 fork のとき、振り分け中の接続 fd を担当が継承したままだと、その接続が担当側で
         * 閉じられず、クライアントが EOF を受け取れない (段階2テスト S6 で実測: データは揃うのに
         * 応答がタイムアウトまで張り付いた)。担当が要るのは自分の socketpair 側だけ。 */
        for (i = 3; i < 256; i++) if (i != sv[1]) sys3(SYS_close, i, 0, 0);
        sys3(SYS_exit, owner_main(sv[1], band), 0, 0);
    }
    sys3(SYS_close, sv[1], 0, 0);
    if (pid < 0) { sys3(SYS_close, sv[0], 0, 0); olgx(band, "fork failed", 0); return -1; }
    if (owners[band].sock >= 0) sys3(SYS_close, owners[band].sock, 0, 0);
    owners[band].sock = sv[0]; owners[band].pid = pid;
    owners[band].inflight = 0; owners[band].dbuf = 0; owners[band].dlen = 0;	/* 再起動した担当のキューは空。在庫も数え直す */
    olgx(band, "started pid", (unsigned long)pid);
    return 0;
}
static int owner_alive(int band) {
    if (owners[band].pid <= 0 || owners[band].sock < 0) return 0;
    return sys3(SYS_kill, owners[band].pid, 0, 0) >= 0;
}

/* U8: 担当からの完了通知を排出して在庫数を減らす。ブロックしない。
 * 通知は8バイト単位だが、途中から読んでも復帰できるよう、バイト列として
 * マジック "DONE" の並びを走査して数える。 */
static void owner_drain_notes(int band) {
    struct owner_slot *o = &owners[band];
    unsigned char buf[64]; long n, i;
    if (o->sock < 0) return;
    for (;;) {
        n = sys6(SYS_recv, o->sock, (long)buf, 64, 0x40, 0, 0);	/* MSG_DONTWAIT */
        if (n <= 0) return;
        for (i = 0; i < n; i++) {
            o->dbuf = (o->dbuf << 8) | buf[i]; o->dlen++;
            if (o->dlen >= 4) {
                if (o->dbuf == OWNER_NOTE_MAGIC) { if (o->inflight > 0) o->inflight--; o->dlen = 0; o->dbuf = 0; }
                else { o->dbuf &= 0xffffffUL; o->dlen = 3; }
            }
        }
    }
}

/* 親側のシグナル: 終了要求をフラグで受け、accept ループで担当へ伝達する。
 * SIGPIPE は無視する (担当への sendmsg の失敗で親が死なないように)。 */
static void on_parent_sig(int s) { (void)s; parent_term = 1; }
static void set_parent_sig(void) {
    unsigned long sa[6];
    sa[0] = 0; sa[1] = (unsigned long)on_parent_sig; sa[2] = sa[3] = sa[4] = sa[5] = 0;
    sys6(SYS_rt_sigaction, SIGINT_, (long)sa, 0, 16, 0, 0);
    sys6(SYS_rt_sigaction, SIGTERM_, (long)sa, 0, 16, 0, 0);
    sa[1] = (unsigned long)on_sg_usr1;	/* 担当からの「共有の GENERIC を作り直して」。accept は EINTR で戻る */
    sys6(SYS_rt_sigaction, SIGUSR1_, (long)sa, 0, 16, 0, 0);
    sa[1] = 1;	/* SIG_IGN */
    sys6(SYS_rt_sigaction, SIGPIPE_, (long)sa, 0, 16, 0, 0);
}

/* 親側の振り分け: この接続を担当へ渡したら 1 (親は接続 fd を閉じてよい)、
 * 従来方式 (子プロセス) で処理すべきなら 0、担当の在庫が上限 (U8) で親がその場で
 * 503 を返すべきなら -1 を返す。担当が死んでいたら再起動を試み、それでも送れなければ
 * 0 (従来方式へフォールバック) にする。dual 時は担当と従来方式の子が系統ロックで
 * 排他されるため、フォールバックしても同時に走ることはない (段階1・2 と同じ)。 */
static int route_to_owner(long c, const char *req, int h264) {
    const char *p; char ch_buf[32]; int is_sat = 0, siv = 0, tries, band;
    unsigned long freq_val = 0, ts_id = 0, sid = 0, dur = 0;
    struct owner_req rq; struct h264_q q;
    if (!(req[0] == 'G' && req[1] == 'E' && req[2] == 'T' && req[3] == ' ')) return 0;
    p = req + 4;
    if (*p == '/') p++;
    if (starts(p, "status") || starts(p, "playlist") || starts(p, "scan")) return 0;	/* U5/U7: SI 巡回以外の管理系は従来方式のまま。scan は担当と系統ロックで競合し得るが従来と同じ */
    if (starts(p, "tuner/")) p += 6;
    if (!parse_tuner_target(p, ch_buf, &is_sat, &freq_val, &ts_id, &sid, &dur, &siv, &q)) return 0;	/* 解釈不能は子が 400 を返す */
    band = is_sat ? 1 : 0;
    owner_drain_notes(band);
    if (owners[band].inflight >= OWNER_QUEUE_MAX) { olgx(band, "queue full, parent answers 503", freq_val); return -1; }
    rq.magic = OWNER_MSG_MAGIC; rq.freq_val = freq_val; rq.ts_id = ts_id; rq.want_sid = sid;
    rq.dur_ms = dur; rq.si = (unsigned long)siv; rq.rsv0 = now_ms(); rq.h264 = (unsigned long)h264; rq.prog = q.prog; rq.bps = q.bps; rq.hd720 = q.hd720;	/* rsv0 = 投入時刻 (U8 の待ち上限判定用) */
    for (tries = 0; tries < 2; tries++) {
        if (!owner_alive(band)) { owners[band].pid = -1; if (owner_start(band) < 0) return 0; }
        if (owner_send_req(owners[band].sock, (int)c, &rq) == 0) { owners[band].inflight++; olgx(band, "request routed", freq_val); return 1; }
        olgx(band, "send failed, will respawn", 0);
        owners[band].pid = -1;
    }
    return 0;
}

static long open_listen(unsigned long port) {
    long ls, one = 1; unsigned char sa[16]; int i;
    ls = sys3(4183, 2, 2, 0);                                                    /* socket(AF_INET, SOCK_STREAM(MIPS=2), 0) */
    if (ls < 0) { err("socket失敗\n"); return -1; }
    sys6(4181, ls, 0xffff, 4, (long)&one, 4, 0);                                  /* SOL_SOCKET(MIPS=0xffff), SO_REUSEADDR(=4) */
    for (i = 0; i < 16; i++) sa[i] = 0;
    sa[0] = 2; sa[2] = (port >> 8) & 0xff; sa[3] = port & 0xff;                  /* AF_INET(リトルエンディアンの16ビットなので先頭バイト。2.6.29 は family を見なかったが、新しいカーネルは見る)、ポート(ネットワークバイトオーダー)、0.0.0.0 */
    if (sys3(4169, ls, (long)sa, 16) < 0) { err("bind失敗\n"); sys3(SYS_close, ls, 0, 0); return -1; }
    sys3(4174, ls, 8, 0);
    err("nasne-recpt1: listening on port "); errhex(port); err(" (hex)\n");
    return ls;
}
static int listen_port(unsigned long port) {
    long ls, lh = -1; unsigned long sg[6];
    /* SIGCHLD(MIPSは18)を無視して子プロセスを回収 */
    sg[0] = 0; sg[1] = 1; sg[2] = sg[3] = sg[4] = sg[5] = 0; sys6(SYS_rt_sigaction, 18, (long)sg, 0, 16, 0, 0);
    g_listen_fd = ls = open_listen(port);
    if (ls < 0) return 1;
    if (h264_port) {			/* 2 つ目のポート。poll で待つので、accept で止まらないようにする */
        lh = open_listen(h264_port);
        if (lh < 0) return 1;
        sys3(4055, ls, 4, 0x80); sys3(4055, lh, 4, 0x80);	/* fcntl(F_SETFL, O_NONBLOCK(MIPS=0x80))。受けた接続には引き継がれない */
    }
    if (dual_mode) {			/* 担当プロセス方式 (段階3: 両系統とも担当を起動する) */
        int b;
        for (b = 0; b < 2; b++) { owners[b].pid = -1; owners[b].sock = -1; owners[b].inflight = 0; owners[b].dbuf = 0; owners[b].dlen = 0; }
        set_parent_sig();
        sg_check();		/* 試作: GENERIC を 1 本にして両方の担当で共有する(担当を起動する前に開く) */
        owner_start(0); owner_start(1);
    }
    for (;;) {
        long c, pid; int h264 = h264_port ? 0 : h264_mode;		/* この接続を H.264 で返すか */
        char pre_req[1024]; long pre_n = -1;
        if (dual_mode && sg_regen_flag) { sg_regen_flag = 0; sg_check(); }
        if (lh >= 0) {
            unsigned long pf[4];
            pf[0] = (unsigned long)ls; pf[1] = 1; pf[2] = (unsigned long)lh; pf[3] = 1;	/* POLLIN */
            c = sys3(SYS_poll, (long)pf, 2, -1);
            if (c > 0) { h264 = (pf[3] >> 16) ? 1 : 0; c = sys3(4168, h264 ? lh : ls, 0, 0); }
        } else c = sys3(4168, ls, 0, 0);
        if (parent_term) {		/* 終了要求: 両担当へ SIGTERM を伝達し、両担当の終了を待ってから終わる (設計書 4.8) */
            int w, b, any;
            for (b = 0; b < 2; b++) if (owners[b].pid > 0) sys3(SYS_kill, owners[b].pid, SIGTERM_, 0);
            for (w = 0; w < 50; w++) {
                any = 0;
                for (b = 0; b < 2; b++) if (owner_alive(b)) any = 1;
                if (!any) break;
                msleep(100);
            }
            if (sg_fd >= 0) {		/* 共有の GENERIC を閉じてから終わる。ドライバは fd を閉じても GENERIC を解放しないので、閉じずに終わると、サービスを再起動するたびに1本ずつ残り、数回〜十数回でドライバのフレーム記述子が尽きる(FAILED02 → 受信不能、最後は xcode4drv の Oops。実機で再現) */
                fd = sg_fd;
                if ((sg_h0 || sg_h1) && fw_alive()) {
                    clr(tb, 0xb4 / 4 + 2); tb[0xa4 / 4] = sg_h0; tb[0xa8 / 4] = sg_h1; tb[0xb0 / 4] = 0x400; ioc(tb, 0xb4, 0x2f, 5000);
                    lgx("single generic: closed by parent at exit", sg_h0);
                }
                sys3(SYS_unlink, (long)SG_FILE, 0, 0);
                sys3(SYS_close, sg_fd, 0, 0); sg_fd = -1; sg_h0 = sg_h1 = 0;
            }
            sys3(SYS_close, ls, 0, 0);
            if (lh >= 0) sys3(SYS_close, lh, 0, 0);
            err("nasne-recpt1: terminated\n");
            return 0;
        }
        if (c < 0) { if (!sg_regen_flag) msleep(100); continue; }
        if (dual_mode) {		/* 親が先にリクエストを読んで振り分ける (チューナー要求は担当へ、それ以外は従来の子へ) */
            unsigned long pfd[2]; long pr; int rt;
            owner_drain_notes(0); owner_drain_notes(1);
            /* U8: 先読みは poll で 3 秒だけ待つ。何も送ってこない接続で親が無制限に
             * 固まると、終了処理も他の接続の振り分けも止まってしまう (段階1・2 の持ち越し)。 */
            pfd[0] = (unsigned long)c; pfd[1] = 0x19;
            pr = sys3(SYS_poll, (long)pfd, 1, 3000);
            if (pr <= 0) { sys3(SYS_close, c, 0, 0); continue; }
            {
                long n = sys3(SYS_read, c, (long)pre_req, sizeof(pre_req) - 1);
                if (n <= 0) { sys3(SYS_close, c, 0, 0); continue; }
                pre_req[n] = 0; pre_n = n;
            }
            sg_check();		/* 試作: 要求を担当へ渡す前に、共有の GENERIC を点検する */
            rt = route_to_owner(c, pre_req, h264);
            if (rt > 0) { sys3(SYS_close, c, 0, 0); continue; }
            if (rt < 0) {		/* U8: 担当の在庫上限。親が 503 を返して閉じる */
                http_status(c, "HTTP/1.0 503 Service Unavailable", "tuner busy\n");
                sys3(SYS_close, c, 0, 0); continue;
            }
        }
        pid = sys3(SYS_fork, 0, 0, 0);
        if (pid == 0) {
            char req[1024]; long n; unsigned long ch = 0, sid = 0, sec = 0; char *p;
            sys3(SYS_close, ls, 0, 0);
            if (lh >= 0) sys3(SYS_close, lh, 0, 0);
            if (pre_n >= 0) { long k; for (k = 0; k < pre_n; k++) req[k] = pre_req[k]; req[pre_n] = 0; n = pre_n; }
            else {
                n = sys3(SYS_read, c, (long)req, sizeof(req) - 1);
                if (n <= 0) sys3(SYS_exit, 0, 0, 0);
                req[n] = 0;
            }
            if (!(req[0] == 'G' && req[1] == 'E' && req[2] == 'T' && req[3] == ' ')) { http_status(c, "HTTP/1.0 400 Bad Request", "GET only\n"); sys3(SYS_exit, 0, 0, 0); }
            p = req + 4;
            if (*p == '/') p++;
            if (starts(p, "status")) {                                         /* /status: tuner idle|busy(どれかが使用中なら busy)。/status?detail: 系統ごと */
                if (dual_mode && (p[6] == '?') && starts(p + 7, "detail")) {
                    long lt = sys3(SYS_open, (long)LOCK_T, 0x100 | 2, 0644), ls2 = sys3(SYS_open, (long)LOCK_S, 0x100 | 2, 0644);
                    int bt = sys3(SYS_flock, lt, 2 | 4, 0) < 0, bs = sys3(SYS_flock, ls2, 2 | 4, 0) < 0;
                    http_status(c, "HTTP/1.0 200 OK", bt ? (bs ? "terrestrial=busy satellite=busy\n" : "terrestrial=busy satellite=idle\n") : (bs ? "terrestrial=idle satellite=busy\n" : "terrestrial=idle satellite=idle\n"));
                } else {
                    long l2 = sys3(SYS_open, (long)LOCK_LEGACY, 0x100 | 2, 0644);
                    int busy = sys3(SYS_flock, l2, 2 | 4, 0) < 0;
                    http_status(c, "HTTP/1.0 200 OK", busy ? "busy\n" : "idle\n");
                }
                sys3(SYS_exit, 0, 0, 0);
            }
            if (starts(p, "playlist")) {                                       /* /playlist.m3u8: /scan のキャッシュからVLC等向けのM3Uを作る */
                send_playlist(c, req);
                sys3(SYS_exit, 0, 0, 0);
            }
            if (starts(p, "scan")) {                                           /* /scan: サービス一覧 (既定: 地デジ, ?sat: 衛星のみ, ?all: 全局) */
                int sat_mode = 0;
                const char *sp = p + 4;
                if (*sp == '?' || *sp == '&') {
                    if (starts(sp + 1, "type=sat") || starts(sp + 1, "sat")) sat_mode = 1;
                    else if (starts(sp + 1, "type=all") || starts(sp + 1, "all")) sat_mode = 2;
                }
                http_status(c, "HTTP/1.0 200 OK", "");
                set_sig(SIGINT_); set_sig(SIGTERM_); set_sig(SIGPIPE_);
                scan(c, sat_mode);
                sys3(SYS_exit, 0, 0, 0);
            }
            if (starts(p, "tuner/")) p += 6;                                   /* /tuner/<ch>?sid=0xNNNN&sec=N  または /<ch>?... */
            {
                char ch_buf[32]; int is_sat = 0, siv = 0; unsigned long freq_val = 0, ts_id = 0, sid2 = 0, dur = 0; struct h264_q q;
                if (!parse_tuner_target(p, ch_buf, &is_sat, &freq_val, &ts_id, &sid2, &dur, &siv, &q)) {
                    if (q_bad) { http_status(c, "HTTP/1.0 400 Bad Request", "progressive must be 0 or 1, bitrate must be 1000000-10000000 (bit/s), size must be 720.\n"); sys3(SYS_exit, 0, 0, 0); }
                    http_status(c, "HTTP/1.0 400 Bad Request", "channel must be UHF 13-62 (e.g. 31), BS<odd 1-23>[_<slot>] (e.g. BS15_0 or BS1), or CS<even 2-24> (e.g. CS2). Mirakurun BS channel names 101-256 are not supported: scan with useSubCh=1 (BS01_0 style). Add ?sid=0x<serviceId>.\n");
                    sys3(SYS_exit, 0, 0, 0);
                }
                si_only = siv; h264_mode = h264;
                if (h264_mode) { h264_prog = (int)q.prog; h264_bps = q.bps; h264_720 = (int)q.hd720; }
                set_sig(SIGINT_); set_sig(SIGTERM_); set_sig(SIGPIPE_);
                session(is_sat, freq_val, ts_id, sid2, dur, (int)c, 1);
                sys3(SYS_close, c, 0, 0);
                sys3(SYS_exit, 0, 0, 0);
            }
        }
        sys3(SYS_close, c, 0, 0);
    }
    return 0;
}

/* ---- SIGKILL 耐性(コマンドライン実行) ----
 * SIGKILL では、プロセスは何も後始末できない。ところが、ドライバは fd を閉じるとき(Boxster_Release)ユーザー空間の対応を解放するだけで、
 * ファーム側に開いたストリーム(PSI・復号・GENERIC)は閉じない(担当プロセス方式の設計時の静的解析による)。
 * 残った分は、次の起動で「PSIストリームを開けない」(HTTP なら 500)になったり、ストリームは開けても何も流れてこなくなったりして、
 * 全チャンネルで受信できなくなる。xcode4drv は 6.12 ではアンロードできないので、
 * 戻すには再起動しかない(2026-12-25、mirakc が SIGKILL でチューナーのコマンドを止めて起きた)。
 * そこで、コマンドラインで起動されたときは、自分は見張り役(親)になって、実際の処理(ストリームを開閉する側)を子(作業役)に任せる。
 *   - 見張り役は、SIGINT/SIGTERM を作業役へ転送し、作業役の終了コードをそのまま返す。ストリームには触れない。
 *   - 作業役は prctl(PR_SET_PDEATHSIG, SIGTERM) で「親が死んだら SIGTERM」を受ける。見張り役が SIGKILL で死んでも、作業役は
 *     通常の SIGTERM と同じ経路(stop_flag → close_streams_session → release_tuner)で、自分でストリームを閉じて終わる。
 *     出力側(パイプ)が閉じたときの SIGPIPE も同じ経路。
 * 作業役まで SIGKILL されたとき(OOM キラー、プロセスグループやcgroup全体への SIGKILL など)は、この仕組みでは防げない。残ったストリームは、
 * 次の起動がジャーナルで閉じる(jn_recover。設計書 §3.5 は「ストリームは開いたプロセスから閉じる」としているが、後から別プロセスが閉じても
 * 実機では回復した。ただし保証はできないので、見張り役で防げる場合は、そちらで防ぐ)。
 * --no-supervise で、従来どおり 1 プロセスで動く(比較・調査用)。 */
#define PR_SET_PDEATHSIG_ 1
static volatile long sup_child;
static void on_sup_sig(int s) { long c = sup_child; if (c > 0) sys3(SYS_kill, c, s, 0); }
/* 戻り値: 0=自分は作業役(または fork に失敗して単独で続ける)なので、そのまま処理を続ける。1=自分は見張り役で、*rc に作業役の終了コード */
static int supervise(int *rc) {
    long me = sys3(SYS_getpid, 0, 0, 0), pid; int st = 0;
    unsigned long sa[6];
    sa[0] = 0; sa[1] = (unsigned long)on_sup_sig; sa[2] = sa[3] = sa[4] = sa[5] = 0;
    sys6(SYS_rt_sigaction, SIGINT_, (long)sa, 0, 16, 0, 0);
    sys6(SYS_rt_sigaction, SIGTERM_, (long)sa, 0, 16, 0, 0);
    pid = sys3(SYS_fork, 0, 0, 0);
    if (pid < 0) return 0;			/* fork できなければ、従来どおり単独で動く */
    if (pid == 0) {
        sup_child = 0;
        set_sig(SIGINT_); set_sig(SIGTERM_); set_sig(SIGPIPE_);		/* 親が死んだ通知(SIGTERM)を受ける前に、本来のハンドラへ */
        sys3(SYS_prctl, PR_SET_PDEATHSIG_, SIGTERM_, 0);
        if (sys3(SYS_getppid, 0, 0, 0) != me) sys3(SYS_exit, 1, 0, 0);	/* prctl の前に親が死んでいた(通知は来ない)。まだ何も開いていない */
        return 0;
    }
    sup_child = pid;
    for (;;) {
        long r = sys3(SYS_waitpid, pid, (long)&st, 0);
        if (r == pid) break;
        if (r == -4) continue;			/* EINTR: 転送したシグナルのハンドラから戻ってきた */
        st = 0x100; break;
    }
    *rc = (st & 0x7f) ? 128 + (st & 0x7f) : (st >> 8) & 0xff;
    return 1;
}

int main_c(long *sp) {
    int argc = (int)sp[0], ai, npos = 0, do_scan = 0, no_sup = 0;
    char **argv = (char **)(sp + 1);
    const char *pos[3] = { 0, 0, 0 };
    unsigned long want_sid = 0, freq_hz = 0, dur_ms = 0, port = 0, cli_tsid = 0; int ofd = 1;
    for (ai = 1; ai < argc; ai++) {
        const char *a = argv[ai];
        if (streq(a, "--sid") && ai + 1 < argc) { const char *v = argv[++ai]; want_sid = (v[0] == '0' && (v[1] == 'x' || v[1] == 'X')) ? parse_hex(v + 2) : parse_dec(v); }
        else if (streq(a, "--tsid") && ai + 1 < argc) { const char *v = argv[++ai]; cli_tsid = (v[0] == '0' && (v[1] == 'x' || v[1] == 'X')) ? parse_hex(v + 2) : parse_dec(v); }
        else if (streq(a, "--freq") && ai + 1 < argc) freq_hz = parse_mhz(argv[++ai]);
        else if (streq(a, "--listen") && ai + 1 < argc) port = parse_dec(argv[++ai]);
        else if (streq(a, "--scan")) do_scan = 1;
        else if (streq(a, "--scan-sat")) do_scan = 2;
        else if (streq(a, "--scan-all")) do_scan = 3;
        else if (streq(a, "-v")) verbose = 1;
        else if (streq(a, "-vv")) { verbose = 1; logv = 1; }      /* 行程の節目のログ(待ち受けと同じもの)を標準エラーへ出す。不具合の調査・報告用 */
        else if (streq(a, "--no-supervise")) no_sup = 1;      /* 見張り役を置かず、従来どおり 1 プロセスで動く(SIGKILL への耐性は無くなる。比較・調査用) */
        else if (streq(a, "--h264")) h264_mode = 1;          /* 映像を H.264 にして出す(本体の専用回路で変換)。ワンセグは元から H.264 なので変わらない */
        else if (streq(a, "--cors")) cors = 1;               /* HTTP の応答に Access-Control-Allow-Origin: * を足す */
        else if (streq(a, "--h264-progressive")) h264_mode = h264_prog = 1;
        else if (streq(a, "--h264-listen") && ai + 1 < argc) h264_port = parse_dec(argv[++ai]);	/* --listen と一緒に使う */
        else if (streq(a, "--h264-bitrate") && ai + 1 < argc) {
            h264_mode = 1; h264_bps = parse_dec(argv[++ai]);
            if (h264_bps < H264_BPS_MIN || h264_bps > H264_BPS_MAX) { err("--h264-bitrate は 1000000〜10000000 で指定してください\n"); return 2; }
        }
        else if (streq(a, "--bs-power")) bs_power = 1;       /* 衛星の初期化でアンテナ給電(約15V)を入れる。CATV・ブースターには使わない。既定は OFF */
        else if (streq(a, "--dual-tuner")) dual_mode = 1;       /* 地デジと衛星を同時に使う(試験的)。既定は従来どおり1系統 */
        else if (streq(a, "--device") || streq(a, "--lnb") || streq(a, "--udp") || streq(a, "--port") || streq(a, "--http")) ai++;
        else if (a[0] == '-' && a[1] == '-') { /* --b25 --strip 等の recpt1 オプションは無視 */ }
        else if (npos < 3) pos[npos++] = a;
    }
    if (port) { logv = 1; return listen_port(port); }        /* 待ち受け(親)は既定のシグナル動作のまま。各子プロセスがハンドラを設定する */
    if (!no_sup && (do_scan || npos >= 3 - (freq_hz ? 1 : 0))) { int src = 0; if (supervise(&src)) return src; }	/* 使い方の誤り(下の usage)では見張り役を置かない */
    set_sig(SIGINT_); set_sig(SIGTERM_); set_sig(SIGPIPE_);
    cli_wait = 1;
    if (do_scan) return scan(1, do_scan == 2 ? 1 : do_scan == 3 ? 2 : 0);
    if (npos < 3 - (freq_hz ? 1 : 0)) { err("usage: nasne-recpt1 [--sid N] [--tsid N] [-v] [--dual-tuner] [--h264 | --h264-progressive] [--h264-bitrate BPS] <ch 13-62 | BS1-BS23(奇数。BS15_0 のようにスロット付きも可) | CS2-CS24(偶数) | --freq MHz> <秒数|-> <出力|->\n       nasne-recpt1 --scan [--scan-sat | --scan-all] | --listen <port> [--h264-listen <port>] [--cors]\n"); return 2; }
    {
        const char *chs, *secs, *dst;
        int is_sat = 0; unsigned long freq_val = 0, parsed_tsid = 0;
        if (freq_hz) { secs = pos[0]; dst = pos[1]; chs = 0; freq_val = freq_hz; is_sat = 0; }
        else { chs = pos[0]; secs = pos[1]; dst = pos[2]; }
        if (chs) {
            if (!parse_channel_str(chs, &is_sat, &freq_val, &parsed_tsid)) {
                err("チャンネルは UHF 13〜62、BS1〜BS23、または CS2〜CS24 で指定してください\n");
                return 2;
            }
        }
        if (!cli_tsid) cli_tsid = parsed_tsid;
        dur_ms = streq(secs, "-") ? 0 : parse_dec(secs) * 1000;
        if (!streq(dst, "-")) { ofd = sys3(SYS_creat, (long)dst, 0644, 0); if (ofd < 0) { err("出力ファイルを開けない\n"); return 1; } }
        return session(is_sat, freq_val, cli_tsid, want_sid, dur_ms, ofd, 0);
    }
}

__asm__(".text\n.globl __start\n.ent __start\n__start:\n"
        "move $4,$29\n"
        "subu $29,$29,32\n"
        "jal main_c\n"
        "nop\n"
        "move $4,$2\n"
        "li $2,4001\n"
        "syscall\n"
        ".end __start\n");
