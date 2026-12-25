/*
 * Betrayal at Krondor 日本語化パッチ（実行時部分）
 * DOSBox に winmm.dll の代理として読み込まれる。ゲームのファイルは書き換えない。
 * DOSBox の中の番地は型（sigs.h）で探す。ゲームのコードの差し込み先も、ファイルの中身を型で探して決める。
 *
 * DOSBox がファイルを開くとき（fopen）に、次のファイルは手を入れた写し（%LOCALAPPDATA%\Krondor_JP）を渡す:
 *  - KRONDOR.EXE: 1 文字の描画・文字列の幅・1 文字の幅・文字列の描画・会話の折り返し・本の折り返し・人名の差し込みの
 *    入口に DOSBox のコールバック（FE 38 nn 00）を置き、画面の短い文字列を同じ場所に日本語で書く
 *  - KRONDOR.001 / KRONDOR.RMF: 会話・本・品名などを日本語にしたものに詰め直す（元の中身との差分だけを DLL に持つ）
 * 日本語の字は 2 バイト（1 バイト目 0x80-0xA7 / 0x0E-0x1F, 2 バイト目 0xA8-0xDF）。0xE0 以上はゲームの書式コード。
 * 320x200 の画面では美咲 7x7 で描き、DOSBox が 2 倍以上に拡大した画面に東雲 14 ドットで描き直す（hires.inc）。
 * 本の画面（640x350）では東雲 14 ドットをそのまま描く。
 */
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <stdarg.h>
#include "resource.h"

void proxy_init(void);
#ifdef BK_TEST
void testio_init(void);
#endif

static char g_dir[MAX_PATH];
#ifndef BK_TEST
#define dbg(...) ((void)0)
#else
static FILE *g_log;
static int g_logon;
static void dbg(const char *fmt, ...)
{
    va_list ap;
    if (!g_logon) return;
    if (!g_log) {
        char p[MAX_PATH];
        wsprintfA(p, "%s\\log.txt", g_dir);
        g_log = fopen(p, "a");
        if (!g_log) return;
    }
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fflush(g_log);
}
#endif

#include "dbx.inc"

/* ------------------------------------------------------- パッチデータ
 * 'BKJ1', u32 節の数, 節 {u8 種類, u32 長さ, 中身}
 *  'G' 字形: u32 件数, {u16 符号, u8 禁則（1 行頭に置かない, 2 行末に置かない, 4 半角, 8 続けて使う字）, u8 0, u8 美咲[8], u16 東雲14[14]}
 *  'P' 書き換え（KRONDOR.EXE の文字列）: 名前[16], u32 元の大きさ, u32 件数, {u32 位置, u32 長さ, u32 元の CRC, 中身[長さ]}
 *  'D' 書庫の中のファイルの差分: 名前[16], u32 元の大きさ, u32 元の CRC, u32 新しい大きさ, u32 件数,
 *      {u32 元の位置（0xFFFFFFFF = 中身がすぐ後ろに続く）, u32 長さ, [中身]}
 *  'N' 人名（差し込みのときに置き換える）: u32 件数, {u8 長さ, 英語, u8 長さ, 日本語}。先頭の 6 件は一行の名前
 */
typedef struct { uint8_t m[8]; uint16_t s[14]; uint8_t kin; } glyph_t;
static glyph_t *g_gl;
static int g_ngl;
static uint16_t *g_code2g;          /* 符号 → 字形の番号 + 1 */
static const uint8_t *g_blob;
static uint32_t g_blob_len, g_blob_crc;
#define MAXP 8
#define MAXD 256
#define MAXN 128
static const uint8_t *g_psec[MAXP], *g_dsec[MAXD];
static const uint8_t *g_isec[32];
static int g_npsec, g_ndsec, g_nisec;
static struct { const uint8_t *en, *ja; uint8_t nen, nja; } g_name[MAXN];
static int g_nname;
static int g_enabled;
static CRITICAL_SECTION g_cs;
#define IS_LEAD(c) (((c) >= 0x80 && (c) <= 0xa7) || ((c) >= 0x0e && (c) <= 0x1f))
#define IS_TRAIL(c) ((c) >= 0xa8 && (c) <= 0xdf)
#define IS_CTRL(c) ((c) >= 0xe0)
#define JPW 7                        /* 拡大前の送り */
#define ASCW 4                       /* 英数字の送り（拡大前。2 倍で 8 ドットの枠に東雲 7x14） */
#define BJPW 15                      /* 本の画面の送り */
#define BASCW 8
#define HALF_KIN 4

static uint32_t crc32(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xffffffffu, k;
    while (n--) { c ^= *p++; for (k = 0; k < 8; k++) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1))); }
    return ~c;
}

static int load_blob(HMODULE self)
{
    HRSRC r = FindResourceA(self, MAKEINTRESOURCEA(IDR_PATCH), (LPCSTR)RT_RCDATA);
    const uint8_t *p, *end;
    uint32_t ns, i;
    if (!r) return 0;
    g_blob = (const uint8_t*)LockResource(LoadResource(self, r));
    g_blob_len = SizeofResource(self, r);
    if (!g_blob || g_blob_len < 8 || memcmp(g_blob, "BKJ1", 4)) return 0;
    g_blob_crc = crc32(g_blob, g_blob_len) ^ 0x2u;    /* 末尾の数 = DLL のコードの版（写しを作り直させたいときに変える） */
    ns = *(const uint32_t*)(g_blob + 4);
    p = g_blob + 8; end = g_blob + g_blob_len;
    g_code2g = (uint16_t*)calloc(65536, 2);
    for (i = 0; i < ns && p + 5 <= end; i++) {
        uint8_t t = p[0];
        uint32_t len = *(const uint32_t*)(p + 1), k;
        const uint8_t *d = p + 5;
        if (t == 'G') {
            uint32_t n = *(const uint32_t*)d;
            const uint8_t *q = d + 4;
            g_gl = (glyph_t*)calloc(n + 1, sizeof(glyph_t));
            for (k = 0; k < n; k++, q += 40) {
                uint16_t c = *(const uint16_t*)q;
                memcpy(g_gl[k].m, q + 4, 8);
                memcpy(g_gl[k].s, q + 12, 28);
                g_gl[k].kin = q[2];
                g_code2g[c] = (uint16_t)(k + 1);
            }
            g_ngl = (int)n;
        } else if (t == 'P' && g_npsec < MAXP) g_psec[g_npsec++] = d;
        else if (t == 'D' && g_ndsec < MAXD) g_dsec[g_ndsec++] = d;
        else if (t == 'I' && g_nisec < 32) g_isec[g_nisec++] = d;
        else if (t == 'N') {
            uint32_t n = *(const uint32_t*)d;
            const uint8_t *q = d + 4;
            for (k = 0; k < n && k < MAXN; k++) {
                g_name[k].nen = q[0]; g_name[k].en = q + 1; q += 1 + q[0];
                g_name[k].nja = q[0]; g_name[k].ja = q + 1; q += 1 + q[0];
            }
            g_nname = (int)k;
        }
        p = d + len;
    }
    return g_ngl > 0;
}
static int glyph_of(uint8_t a, uint8_t b)
{
    int g = g_code2g[(a << 8) | b];
    return g ? g - 1 : (g_code2g[0x80a8] ? g_code2g[0x80a8] - 1 : -1);    /* 無い字は表の先頭 */
}

#include "hires.inc"

/* ------------------------------------------------------------ コールバック
 * 関数の入口の 4 バイトを差し替える。IP は 4 バイトの後ろを指しているので、入口 = IP - 4。
 * 関数の中の位置（戻りの retf など）は、差し込むときに型で確かめた差で表す */
enum { CB_CHAR, CB_WIDTHS, CB_CW, CB_STR, CB_WRAP, CB_BRK, CB_NAME, CB_ASK, CB_N };
#define D_CHAR_LCALL 0x1d3          /* 1 文字の描画: 速い描画の lcall */
#define D_CHAR_SLOWRET 0x1ea        /*               遅い描画から戻る所 */
#define D_CHAR_RET 0x200
#define D_CHAR_SLOW (-0x257)        /*               遅い描画の関数の入口 */
#define D_SLOW_GO 0xc0              /* 遅い描画: 字形の番地と大きさが決まった後 */
#define D_WIDTHS_RET 0x62
#define D_CW_RET 0x8a
#define D_WRAP_RET 0x1f2
#define D_BRK_RET 0x1e
#define D_BRK_CUR 0x238             /* 本の折り返し: 今の字を調べる呼び出しから戻る所 */
#define D_BRK_NEXT 0x259
#define NAMEBUF 4                   /* 文字列の幅の関数の本体（使わなくなった所）に一行の日本語名を置く */
static uint16_t v_first, v_count, v_h, v_w, v_style, v_c3, v_fmt, v_wt, v_pos, v_color, v_tab, v_dest;
static uint16_t g_widths_fn;

static int seg_is16(void)
{
    const uint32_t *v32 = (const uint32_t*)(uintptr_t)(A_SEGPHYS - 32);
    return !(v32[1] < 0x10000u && v32[1] * 16u == PHYS_CS);
}
/* Segs.val は 0.74 / 0.74-2 では 32 ビット x 8（phys の 32 バイト前）、0.74-3 では 16 ビット x 8（16 バイト前） */
static uint16_t seg_val(int i)
{
    return seg_is16() ? ((const uint16_t*)(uintptr_t)(A_SEGPHYS - 16))[i] : (uint16_t)((const uint32_t*)(uintptr_t)(A_SEGPHYS - 32))[i];
}
static void set_es(uint16_t v)
{
    if (seg_is16()) ((uint16_t*)(uintptr_t)(A_SEGPHYS - 16))[0] = v;
    else ((uint32_t*)(uintptr_t)(A_SEGPHYS - 32))[0] = v;
    PHYS_ES = (uint32_t)v << 4;
}
/* 今の字体: 1 = 320x200 の本文（GAME.FNT）, 2 = 本（BOOK.FNT）, 3 = 文字錠（PUZZLE.FNT）, 4 = 文字錠の読めない字（ALIEN.FNT）, 0 = そのほか（呪文の絵文字など。元のまま） */
static int font_kind(void)
{
    uint32_t ds = PHYS_DS;
    if (!rb(ds + v_first) && rb(ds + v_h) == 8 && rb(ds + v_count) == 251 && (rw(ds + v_pos) || rw(ds + v_pos + 2))) {
        uint32_t o = ((uint32_t)rw(ds + v_pos + 2) << 4) + rw(ds + v_pos), d = o + 251 * 3;     /* 位置の表、幅の表、字形の順に並ぶ */
        int i, a = rw(o + 'A' * 2), e = rw(o + 'I' * 2), n = 0;
        if (e <= a || e - a > 256) return 0;
        for (i = a; i < e; i++) n += rb(d + i);
        return n == 0x1828 ? 3 : n == 0x1748 ? 4 : 0;
    }
    if (rb(ds + v_first) != 0x20) return 0;
    if (rb(ds + v_h) == 10) return 1;
    if (rb(ds + v_h) == 15) return 2;
    return 0;
}
static int alien_of(uint8_t c) { return 'A' + c % 26; }     /* 読めない字の画面では、かなや漢字も読めない字で出す */
static int half_g(uint8_t c) { return c >= 0x20 && c <= 0x7e ? (int)g_code2g[c] - 1 : -1; }
/* 1 バイトの幅（2 バイトの字は 2 バイト目に幅を持たせる） */
static int byte_width(uint8_t c, int kind)
{
    uint32_t ds = PHYS_DS;
    int k;
    if (IS_CTRL(c)) return 0;
    if (kind) {
        if (IS_LEAD(c)) return 0;
        if (IS_TRAIL(c)) { if (kind == 4) c = (uint8_t)alien_of(c); else return kind == 2 ? BJPW : JPW; }
        else if (kind < 3 && half_g(c) >= 0) return kind == 1 ? ASCW : BASCW;
    }
    if (c == 9) return (int16_t)rw(ds + v_tab);
    k = (int)c - rb(ds + v_first);
    if (k < 0 || k >= rb(ds + v_count)) return 0;
    if (rw(ds + v_pos) || rw(ds + v_pos + 2)) return rb((uint32_t)rw(ds + v_wt + 2) * 16 + (uint16_t)(rw(ds + v_wt) + k));
    return rb(ds + v_w);
}

#ifdef BK_TEST
/* 描いた字を drawn.txt に（tools/drawn.py が読む）: x, y, 符号 */
static void drawn_char(int kind, int x, int y, uint32_t code)
{
    static FILE *f;
    static int on = -1;
    char p[MAX_PATH];
    if (on < 0) on = GetEnvironmentVariableA("BK_DRAWN", p, sizeof p) > 0;
    if (!on) return;
    if (!f) { wsprintfA(p, "%s\\drawn.txt", g_dir); f = fopen(p, "a"); if (!f) { on = 0; return; } }
    fprintf(f, "%d %d %d %x\n", kind, x, y, code);
    fflush(f);
}
#else
#define drawn_char(k, x, y, c) ((void)0)
#endif

#ifdef BK_TEST
/* 試験用: 直近のコールバックの記録（mem.req で ring.txt に書く） */
typedef struct { uint8_t k; uint16_t cs, ip, sp, bp, a[6]; } ring_t;
static ring_t g_ring[256];
static uint32_t g_nring;
static void ring_add(int k)
{
    ring_t *r = &g_ring[g_nring++ & 255];
    int i;
    r->k = (uint8_t)k; r->cs = (uint16_t)(PHYS_CS >> 4); r->ip = (uint16_t)R_IP; r->sp = R_SP; r->bp = R_BP;
    for (i = 0; i < 6; i++) r->a[i] = rw(PHYS_SS + (uint16_t)(R_SP + 2 * i));
}
#else
#define ring_add(k) ((void)0)
#endif

static uint8_t g_lead, g_style;
/* 1 文字の描画 far (字, x, y)。戻り AX = 送り */
static uint32_t __cdecl cb_char(void)
{
    int rg_ = (ring_add(CB_CHAR), 0);
    uint16_t fn = (uint16_t)(R_IP - 4), sp = R_SP, buf, ss_v;
    uint32_t ss = PHYS_SS, ds = PHYS_DS;
    uint8_t c = rb(ss + (uint16_t)(sp + 4)), st;
    int x = (int16_t)rw(ss + (uint16_t)(sp + 6)), y = (int16_t)rw(ss + (uint16_t)(sp + 8));
    int kind = font_kind(), g = -1, w, h, r, half = 0;
    if (IS_CTRL(c)) {      /* 書式コード。続けて同じものが来たら 2 回目からは飛ばす（色が変わってしまうため） */
        uint8_t k = c & 15;
        if (k && k == g_style) { SET16(0, 0); SET16(8, fn + D_CHAR_RET); return 0; }
        g_style = k;
    } else if (kind) {
        if (IS_LEAD(c)) { g_lead = c; SET16(0, 0); SET16(8, fn + D_CHAR_RET); return 0; }
        if (kind == 4) { if (IS_TRAIL(c)) ww(ss + (uint16_t)(sp + 4), (uint16_t)alien_of(c)); }
        else if (IS_TRAIL(c)) { g = g_lead ? glyph_of(g_lead, c) : -1; g_lead = 0; }
        else { g = kind == 3 ? -1 : half_g(c); half = 1; g_lead = 0; }
    }
    if (g < 0) {           /* 元の処理: push bp; mov bp,sp; sub sp,12h */
        if (!IS_CTRL(c)) drawn_char(0, x, y, c);
        push16(R_BP); SET16(5, R_SP); SET16(4, R_SP - 0x12);
        SET16(8, fn + 6);
        return 0;
    }
    drawn_char(kind, x, y, half ? c : (uint32_t)(g + 0x10000));
    w = kind != 2 ? (half ? ASCW : JPW) : (half ? BASCW : BJPW);
    h = rb(ds + v_h);
    ss_v = seg_val(2);
    st = rb(ds + v_style);
    /* 入口の枠 */
    push16(R_BP); SET16(5, R_SP);
    SET16(4, R_SP - 0x12 - 48);
    buf = R_SP;
    for (r = 0; r < h && r < 16; r++) {
        if (kind == 3) wb(ss + (uint16_t)(buf + r), g_gl[g].m[r]);
        else if (kind == 1) wb(ss + (uint16_t)(buf + r), r >= 1 && r < 9 ? g_gl[g].m[r - 1] : 0);
        else {
            uint16_t v = r < 14 ? g_gl[g].s[r] : 0;
            wb(ss + (uint16_t)(buf + r * ((w + 7) / 8)), (uint8_t)(v >> 8));
            if (w > 8) wb(ss + (uint16_t)(buf + r * 2 + 1), (uint8_t)v);
        }
    }
    push16(R_SI); push16(R_DI);
    ww(ss + (uint16_t)(R_BP - 6), (uint16_t)w);
    if (kind != 2) rec_add(x, kind == 1 ? y + 1 : y, (uint32_t)g);
    if (kind != 2 && !rb(ds + v_c3)) {      /* 速い描画: es:si 字形, bx 幅, cx 高さ, dx x, bp y */
        uint8_t st1 = st & 1;
        if (st != st1) wb(ds + v_style, st1);
        push16(R_BP); push16(R_SI); push16(R_DI);
        set_es(ss_v);
        SET16(6, buf); SET16(3, w); SET16(1, h); SET16(2, x); SET16(5, y);
        SET16(8, fn + D_CHAR_LCALL);
        return 0;
    }
    /* 遅い描画（1 点ずつ）: 関数の途中（字形が決まった後）から始める */
    if (st & 4) wb(ds + v_style, st & ~4);
    push16((uint16_t)y); push16((uint16_t)x); push16(c);
    push16(seg_val(1)); push16((uint16_t)(fn + D_CHAR_SLOWRET));
    push16(R_BP); SET16(5, R_SP);
    SET16(4, R_SP - 0x16);
    push16(R_SI); push16(R_DI);
    wb(ss + (uint16_t)(R_BP - 5), rb(ds + v_color));
    ww(ss + (uint16_t)(R_BP - 0x10), (uint16_t)w);
    ww(ss + (uint16_t)(R_BP - 0x12), (uint16_t)h);
    ww(ss + (uint16_t)(R_BP - 2), ss_v);
    ww(ss + (uint16_t)(R_BP - 4), buf);
    SET16(7, x); SET16(6, y);
    SET16(8, fn + D_CHAR_SLOW + D_SLOW_GO);
    return 0;
}
/* 文字列の幅 far (off, seg) */
static uint32_t __cdecl cb_widths(void)
{
    int rg_ = (ring_add(CB_WIDTHS), 0);
    uint16_t fn = (uint16_t)(R_IP - 4), sp = R_SP;
    uint16_t off = rw(PHYS_SS + (uint16_t)(sp + 4)), seg = rw(PHYS_SS + (uint16_t)(sp + 6));
    uint32_t b = (uint32_t)seg << 4;
    int kind = font_kind(), w = 0, n, i, k;
    for (n = 0; n < 12 && rb(b + (uint16_t)(off + n)); n++) {}
    if (kind == 1 && n < 12)          /* 一行の名前だけの文字列は日本語名の幅 */
        for (i = 0; i < 6 && i < g_nname; i++) {
            if (g_name[i].nen != n) continue;
            for (k = 0; k < n; k++) if (rb(b + (uint16_t)(off + k)) != g_name[i].en[k]) break;
            if (k == n) { SET16(0, g_name[i].nja / 2 * JPW); SET16(8, fn + D_WIDTHS_RET); return 0; }
        }
    for (i = 0; i < 4096; i++) {
        uint8_t c = rb(b + (uint16_t)(off + i));
        if (!c) break;
        if (c != 9) w += byte_width(c, kind);
    }
    SET16(0, w);
    SET16(8, fn + D_WIDTHS_RET);
    return 0;
}
/* 1 文字の幅と高さ far (字, &幅, &高さ)。戻り 1 = 字がある */
static uint32_t __cdecl cb_cw(void)
{
    int rg_ = (ring_add(CB_CW), 0);
    uint16_t fn = (uint16_t)(R_IP - 4), sp = R_SP;
    uint32_t ss = PHYS_SS, ds = PHYS_DS;
    uint8_t c = rb(ss + (uint16_t)(sp + 4));
    int kind = font_kind();
    if (kind && (IS_LEAD(c) || IS_TRAIL(c) || (kind < 3 && half_g(c) >= 0))) {
        uint16_t pw = rw(ss + (uint16_t)(sp + 6)), ph = rw(ss + (uint16_t)(sp + 8));
        if (pw) ww(ds + pw, (uint16_t)byte_width(c, kind));
        if (ph) ww(ds + ph, rb(ds + v_h));
        SET16(0, 1);
        SET16(8, fn + D_CW_RET);
        return 0;
    }
    push16(R_BP); SET16(5, R_SP); SET16(4, R_SP - 2);
    SET16(8, fn + 6);
    return 0;
}
/* 文字列の描画 far (off, seg, x, y) の入口: 一行の名前だけの文字列は日本語名に差し替える（セーブデータの中の名前は英語のまま） */
static uint32_t __cdecl cb_str(void)
{
    int rg_ = (ring_add(CB_STR), 0);
    uint16_t sp = R_SP;
    uint32_t ss = PHYS_SS;
    uint16_t off = rw(ss + (uint16_t)(sp + 4)), seg = rw(ss + (uint16_t)(sp + 6)), at = (uint16_t)(R_IP - 4 + g_widths_fn + NAMEBUF);
    uint32_t b = (uint32_t)seg << 4;
    int n, i, k;
    g_lead = 0;
    if ((off || seg) && font_kind() == 1) {
        for (n = 0; n < 12 && rb(b + (uint16_t)(off + n)); n++) {}
        for (i = 0; i < 6 && i < g_nname; i++) {
            if (g_name[i].nen == n) {
                for (k = 0; k < n; k++) if (rb(b + (uint16_t)(off + k)) != g_name[i].en[k]) break;
                if (k == n) {
                    ww(ss + (uint16_t)(sp + 4), at);
                    ww(ss + (uint16_t)(sp + 6), seg_val(1));
                    break;
                }
            }
            at = (uint16_t)(at + g_name[i].nja + 1);
        }
    }
    push16(R_BP); SET16(5, R_SP); push16(R_SI);      /* push bp; mov bp,sp; push si（ちょうど 4 バイト） */
    return 0;
}

/* ------------------------------------------------------------ 折り返し */
static int jp_kin(uint32_t a)       /* a の字（1 バイト目）の禁則 */
{
    uint8_t c = rb(a), t = rb(a + 1);
    int g;
    if (!IS_LEAD(c) || !IS_TRAIL(t)) return 0;
    g = glyph_of(c, t);
    return g >= 0 ? g_gl[g].kin : 0;
}
static int asc_nohead(uint8_t n) { return n == '.' || n == ',' || n == '!' || n == '?' || n == ')' || n == ':' || n == ';' || n == '"' || n == '\'' || n == '%'; }
/* a で終わる字（2 バイトの字なら 2 バイト目）の後ろで行を切れるか（日本語が関わる所だけ） */
static int jp_breakable(uint32_t a)
{
    uint8_t c = rb(a), n;
    uint32_t q = a + 1;
    int pj = IS_TRAIL(c) && IS_LEAD(rb(a - 1));
    if (c <= 0x20 && !pj) return 0;
    if (IS_LEAD(c) || IS_CTRL(c)) return 0;
    while (IS_CTRL(rb(q))) q++;
    n = rb(q);
    if (!n || n == ' ' || n == '\n') return pj;
    if (pj) {
        if (jp_kin(a - 1) & 2) return 0;
        if (IS_LEAD(n)) {
            if ((jp_kin(a - 1) & 8) && n == rb(a - 1) && rb(q + 1) == c) return 0;      /* ―― と …… は割らない */
            return !(jp_kin(q) & 1);
        }
        return !asc_nohead(n);
    }
    if (IS_LEAD(n)) return !(jp_kin(q) & 1) && c != '(' && c != '"';
    return 0;
}
/* 会話の折り返し far (off, seg, 幅, 表 near, 最大行数)。表 = [始め, 終わり] x 行、最後に FFFF FFFF。戻り = 行数 */
static uint32_t __cdecl cb_wrap(void)
{
    int rg_ = (ring_add(CB_WRAP), 0);
    uint16_t fn = (uint16_t)(R_IP - 4), sp = R_SP;
    uint32_t ss = PHYS_SS, ds = PHYS_DS;
    uint16_t off = rw(ss + (uint16_t)(sp + 4)), seg = rw(ss + (uint16_t)(sp + 6)), tab = rw(ss + (uint16_t)(sp + 10));
    int width = (int16_t)rw(ss + (uint16_t)(sp + 8)), maxl = (int16_t)rw(ss + (uint16_t)(sp + 12));
    uint32_t b = ((uint32_t)seg << 4) + off;
    int di = 0, lines = 0, kind = font_kind();
    while (lines < maxl && rb(b + di)) {
        int i = di, w = 0, brk = -1;
        for (;;) {
            uint8_t c = rb(b + i);
            int cw;
            if (!c || c == '\n') { brk = i; break; }
            if (IS_LEAD(c) && IS_TRAIL(rb(b + i + 1)) && kind) { cw = byte_width(rb(b + i + 1), kind); }
            else cw = byte_width(c, kind);
            if (w + cw > width && c != ' ' && i > di) {
                if (brk < 0) {      /* 切れる所がない: ここで切る（直前の書式コードは次の行へ） */
                    brk = i;
                    while (brk > di + 1 && IS_CTRL(rb(b + brk - 1))) brk--;
                }
                break;
            }
            w += cw;
            if (IS_LEAD(c) && IS_TRAIL(rb(b + i + 1)) && kind) i++;
            if (c == ' ') {
                if (i > di && rb(b + i - 1) != ' ') brk = i;      /* 空白の前で切る */
            } else if (jp_breakable(b + i)) brk = i + 1;
            i++;
        }
        if (tab) { ww(ds + (uint16_t)(tab + lines * 4), (uint16_t)di); ww(ds + (uint16_t)(tab + lines * 4 + 2), (uint16_t)brk); }
        lines++;
        di = brk;
        if (rb(b + di) == '\n') di++;
        else while (rb(b + di) == ' ') di++;
    }
    if (lines < maxl && tab) { ww(ds + (uint16_t)(tab + lines * 4), 0xffff); ww(ds + (uint16_t)(tab + lines * 4 + 2), 0xffff); }
    SET16(0, lines);
    SET16(8, fn + D_WRAP_RET);
    return 0;
}
/* 本の折り返し: この字は「後ろで切れる字」か。呼び出し側の枠 [bp-4] に今の字の far ptr がある */
static uint32_t __cdecl cb_brk(void)
{
    int rg_ = (ring_add(CB_BRK), 0);
    static int last;
    uint16_t fn = (uint16_t)(R_IP - 4), sp = R_SP, ret = rw(PHYS_SS + sp);
    uint8_t c = rb(PHYS_SS + (uint16_t)(sp + 4));
    int r = c == '-' || c == '.' || c == '\n' || c == '\r';
    uint32_t cur = ((uint32_t)rw(PHYS_SS + (uint16_t)(R_BP - 2)) << 4) + rw(PHYS_SS + (uint16_t)(R_BP - 4));
    if (ret == (uint16_t)(fn + D_BRK_CUR)) {
        last = !r && jp_breakable(cur);
        if (last) r = 1;
    } else if (ret == (uint16_t)(fn + D_BRK_NEXT)) {
        if (last) r = 0;
    }
    SET16(0, r);
    SET16(8, fn + D_BRK_RET);
    return 0;
}
/* 会話の @n に名前を写す所（ds:si = 名前）: push ds; push si; mov ax,[行き先] */
static uint32_t __cdecl cb_name(void)
{
    int rg_ = (ring_add(CB_NAME), 0);
    uint16_t fn = (uint16_t)(R_IP - 4), si = R_SI, at = (uint16_t)(R_BP - 0x42);
    uint32_t ds = PHYS_DS;
    int n, i, k;
    for (n = 0; n < 32 && rb(ds + (uint16_t)(si + n)); n++) {}
    for (i = 0; i < g_nname; i++) {
        if (g_name[i].nen != n) continue;
        for (k = 0; k < n; k++) if (rb(ds + (uint16_t)(si + k)) != g_name[i].en[k]) break;
        if (k < n) continue;
        for (k = 0; k < g_name[i].nja; k++) wb(PHYS_SS + (uint16_t)(at + k), g_name[i].ja[k]);
        wb(PHYS_SS + (uint16_t)(at + k), 0);
        SET16(6, at);
        break;
    }
    push16(seg_val(3));
    push16(R_SI);
    SET16(0, rw(ds + v_dest));
    SET16(8, fn + 5);
    return 0;
}

/* 質疑応答の見出し「(名前)が尋ねた:」を作る所: push word [bp+0Ah]（名前）; lea ax,[bp-52h]; push ax。
 * 名前の写し元を、同じ枠の空いている後ろの方に置いた日本語名に替える */
static uint32_t __cdecl cb_ask(void)
{
    uint16_t src = rw(PHYS_SS + (uint16_t)(R_BP + 0x0a)), at = (uint16_t)(R_BP - 0x22), fn = (uint16_t)(R_IP - 4);
    uint32_t ds = PHYS_DS, ss = PHYS_SS;
    int n, i, k;
    ring_add(CB_ASK);
    for (n = 0; n < 12 && rb(ds + (uint16_t)(src + n)); n++) {}
    for (i = 0; i < 6 && i < g_nname; i++) {
        if (g_name[i].nen != n || g_name[i].nja > 0x1e) continue;
        for (k = 0; k < n; k++) if (rb(ds + (uint16_t)(src + k)) != g_name[i].en[k]) break;
        if (k < n) continue;
        for (k = 0; k < g_name[i].nja; k++) wb(ss + (uint16_t)(at + k), g_name[i].ja[k]);
        wb(ss + (uint16_t)(at + k), 0);
        src = at;
        break;
    }
    push16(src);
    push16((uint16_t)(R_BP - 0x52));
    SET16(0, R_BP - 0x52);
    SET16(8, fn + 7);
    return 0;
}

static int g_cb_base = -1;
/* 空いているコールバックの番号を続けて取る（写しを作る前に決める） */
static int pick_callbacks(void)
{
    uint32_t *tab = (uint32_t*)A_CB_HANDLERS;
    int b, i;
    if (g_cb_base >= 0) return 1;
    for (b = 0x60; b + CB_N <= 0x100; b++) {
        for (i = 0; i < CB_N; i++) if (tab[b + i] != A_CB_ILLEGAL) break;
        if (i == CB_N) break;
    }
    if (b + CB_N > 0x100) { dbg("no free callback slots\n"); return 0; }
    g_cb_base = b;
    dbg("callbacks %02x-%02x\n", b, b + CB_N - 1);
    return 1;
}
static int install_callbacks(void)
{
    uint32_t *tab = (uint32_t*)A_CB_HANDLERS;
    static const void *fn[CB_N] = {cb_char, cb_widths, cb_cw, cb_str, cb_wrap, cb_brk, cb_name, cb_ask};
    int i;
    if (!pick_callbacks()) return 0;
    for (i = 0; i < CB_N; i++) tab[g_cb_base + i] = (uint32_t)(uintptr_t)fn[i];
    return 1;
}
static void put_cb(uint8_t *p, int k) { p[0] = 0xfe; p[1] = 0x38; p[2] = (uint8_t)(g_cb_base + k); p[3] = 0; }

/* ------------------------------------------------------------ 型で探す */
static int find_pat(const uint8_t *b, uint32_t n, const short *pat, int len, uint32_t from, uint32_t to)
{
    uint32_t k;
    int j, hit = -1, cnt = 0;
    if (to > n) to = n;
    for (k = from; k + len <= to; k++) {
        for (j = 0; j < len; j++) if (pat[j] >= 0 && b[k + j] != (uint8_t)pat[j]) break;
        if (j == len) { hit = (int)k; cnt++; }
    }
    return cnt == 1 ? hit : -1;
}
#define PAT(...) static const short __VA_ARGS__

#define FIND(P) find_pat(b, n, P, sizeof P / 2, 0, n)
/* KRONDOR.EXE に差し込む。どれか 1 つでも見つからなければ何もしない。成功で 1 */
static int patch_krondor(uint8_t *b, uint32_t n)
{
    PAT(P_CHAR[]) = {0x55,0x8b,0xec,0x83,0xec,0x12,0x56,0x57,0x8a,0x46,0x06,0xb4,0x00,0x89,0x46,0xfe,0x25,0xf0,0x00};
    PAT(P_SLOW[]) = {0x55,0x8b,0xec,0x83,0xec,0x16,0x56,0x57,0x8b,0x7e,0x08,0x8b,0x76,0x0a,0xa0,-1,-1,0x88,0x46,0xfb,0x8a,0x46,0x06};
    PAT(P_WIDTHS[]) = {0x55,0x8b,0xec,0x83,0xec,0x02,0x33,0xc9,0x66,0x83,0x3e,-1,-1,0x00,0x74,0x05,0xb8,0x01,0x00,0xeb,0x02};
    PAT(P_CW[]) = {0x55,0x8b,0xec,0x83,0xec,0x02,0x56,0x57,0x8b,0x4e,0x06,0x8b,0x76,0x08,0x8b,0x7e,0x0a,0xc7,0x46,0xfe,0x00,0x00,0xa0};
    PAT(P_STR[]) = {0x55,0x8b,0xec,0x56,0x8b,0x76,0x0a,0xa0,-1,-1,0xa2,-1,-1,0x66,0x6a,0x00,0x6a,0xf0,0x0e,0xe8};
    PAT(P_WRAP[]) = {0x55,0x8b,0xec,0x83,0xec,0x0a,0x56,0x57,0x33,0xff,0xc7,0x46,0xfa,0x00,0x00,0xe9,0x89,0x01,0x8b,0xf7};
    PAT(P_BRK[]) = {0x55,0x8b,0xec,0x8a,0x46,0x06,0x3c,0x2d,0x74,0x0c,0x3c,0x2e,0x74,0x08,0x3c,0x0a,0x74,0x04,0x3c,0x0d};
    PAT(P_NAME[]) = {0x1e,0x56,0xa1,-1,-1,0x03,0x46,0xf6,0xff,0x36,-1,-1,0x50,0x9a};
    PAT(P_ASK[]) = {0xff,0x76,0x0a,0x8d,0x46,0xae,0x50,0x9a,-1,-1,-1,-1,0x83,0xc4,0x04,0x68,-1,-1,0x8d,0x46,0xae,0x50,0x9a};
    int a, sl, w, c, s, r, k, m, i, q;
    uint8_t *p;
    if (n < 0x40000 || b[0] != 'M' || b[1] != 'Z' || !pick_callbacks()) return 0;
    a = FIND(P_CHAR); sl = FIND(P_SLOW); w = FIND(P_WIDTHS); c = FIND(P_CW); s = FIND(P_STR); r = FIND(P_WRAP); k = FIND(P_BRK); m = FIND(P_NAME); q = FIND(P_ASK);
    dbg("krondor: %x %x %x %x %x %x %x %x\n", a, sl, w, c, s, r, k, m);
    if (a < 0 || sl < 0 || w < 0 || c < 0 || s < 0 || r < 0 || k < 0 || m < 0) return 0;
    if (sl - a != D_CHAR_SLOW || b[sl + D_SLOW_GO] != 0x3b || b[sl + D_SLOW_GO + 1] != 0x3e || b[a + D_CHAR_LCALL] != 0xff || b[a + D_CHAR_LCALL + 1] != 0x1e ||
        b[a + D_CHAR_SLOWRET] != 0x83 || b[a + D_CHAR_RET] != 0xcb || b[w + D_WIDTHS_RET] != 0xcb || b[c + D_CW_RET] != 0xcb ||
        b[r + D_WRAP_RET] != 0xcb || b[k + D_BRK_RET] != 0xcb || b[k + D_BRK_CUR - 3] != 0xe8 || b[k + D_BRK_NEXT - 3] != 0xe8) { dbg("krondor: inner check failed\n"); return 0; }
#define W16(o) (*(const uint16_t*)(b + (o)))
    v_first = W16(a + 0x142); v_h = W16(a + 0x163); v_w = W16(a + 0x10c); v_style = W16(a + 0x115); v_c3 = W16(a + 0x11e);
    v_fmt = W16(a + 0x12a); v_wt = W16(a + 0x155); v_pos = W16(a + 0x14e); v_color = W16(a + 0x4b); v_count = W16(w + 0x36);
    v_tab = W16(c + 0x39); v_dest = W16(m + 3);
    dbg("vars first %x h %x w %x style %x c3 %x fmt %x wt %x pos %x color %x count %x tab %x dest %x\n", v_first, v_h, v_w, v_style, v_c3, v_fmt, v_wt, v_pos, v_color, v_count, v_tab, v_dest);
    put_cb(b + a, CB_CHAR); put_cb(b + w, CB_WIDTHS); put_cb(b + c, CB_CW); put_cb(b + s, CB_STR);
    put_cb(b + r, CB_WRAP); put_cb(b + k, CB_BRK); put_cb(b + m, CB_NAME);
    if (q >= 0) put_cb(b + q, CB_ASK);      /* 見つからなくても名前が英語になるだけ */
    /* 一行の日本語名を、使わなくなった関数の本体に置く */
    p = b + w + NAMEBUF;
    for (i = 0; i < 6 && i < g_nname; i++) {
        if (p + g_name[i].nja + 1 > b + w + D_WIDTHS_RET) return 0;
        memcpy(p, g_name[i].ja, g_name[i].nja);
        p += g_name[i].nja;
        *p++ = 0;
    }
    /* 文字列の描画の関数との差（同じ区画の中なので変わらない） */
    g_widths_fn = (uint16_t)(w - s);
    return 1;
}

/* ------------------------------------------------------------ 'P' 節（文字列などの書き換え） */
static void apply_psec(const uint8_t *x, uint8_t *b, uint32_t n)
{
    uint32_t cnt = *(const uint32_t*)(x + 20), i, moved = 0, miss = 0;
    const uint8_t *p = x + 24;
    for (i = 0; i < cnt; i++) {
        uint32_t off = *(const uint32_t*)p, len = *(const uint32_t*)(p + 4), crc = *(const uint32_t*)(p + 8), k, found = 0xffffffffu;
        const uint8_t *nw = p + 12;
        p += 12 + len;
        if (off + len <= n && crc32(b + off, len) == crc) { memcpy(b + off, nw, len); continue; }
        /* 位置が違う（別の版）: 同じ長さ・同じ CRC の所を探す */
        if (len >= 4 && len <= 512)
            for (k = 0; k + len <= n; k++) if (crc32(b + k, len) == crc) { found = k; break; }
        if (found != 0xffffffffu) { memcpy(b + found, nw, len); moved++; }
        else miss++;
    }
    dbg("%s: %u patches, %u moved, %u missing\n", (const char*)x, cnt, moved, miss);
    (void)moved; (void)miss;
}


/* ------------------------------------------------------------ 書庫（KRONDOR.001 / KRONDOR.RMF）を作る */
static const uint8_t *dsec_for(const char *name)
{
    int i;
    for (i = 0; i < g_ndsec; i++) if (!_stricmp(name, (const char*)g_dsec[i])) return g_dsec[i];
    return NULL;
}
/* 差分を当てる。元の大きさと CRC が合わなければ 0 */
static uint32_t apply_dsec(const uint8_t *x, const uint8_t *src, uint32_t n, uint8_t *dst)
{
    uint32_t cnt = *(const uint32_t*)(x + 28), i, o = 0;
    const uint8_t *p = x + 32;
    if (*(const uint32_t*)(x + 16) != n || *(const uint32_t*)(x + 20) != crc32(src, n)) return 0;
    for (i = 0; i < cnt; i++) {
        uint32_t off = *(const uint32_t*)p, len = *(const uint32_t*)(p + 4);
        p += 8;
        if (off == 0xffffffffu) { memcpy(dst + o, p, len); p += len; }
        else memcpy(dst + o, src + off, len);
        o += len;
    }
    return o;
}
#include "pics.inc"
/* ------------------------------------------------------------ ファイルを作る */
typedef FILE *(__cdecl *fopen_t)(const char *, const char *);
static fopen_t real_fopen;
static uint8_t *read_all(const char *path, uint32_t *len)
{
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD n, got;
    uint8_t *b;
    if (h == INVALID_HANDLE_VALUE) return NULL;
    n = GetFileSize(h, NULL);
    b = (uint8_t*)malloc(n ? n : 1);
    if (!ReadFile(h, b, n, &got, NULL) || got != n) { CloseHandle(h); free(b); return NULL; }
    CloseHandle(h);
    *len = n;
    return b;
}
static int write_all(const char *path, const uint8_t *b, uint32_t n)
{
    char tmp[MAX_PATH];
    HANDLE h;
    DWORD w;
    wsprintfA(tmp, "%s.tmp", path);
    h = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    if (!WriteFile(h, b, n, &w, NULL) || w != n) { CloseHandle(h); return 0; }
    CloseHandle(h);
    DeleteFileA(path);
    return MoveFileA(tmp, path);
}
static const char *base_name(const char *p)
{
    const char *b = p, *q;
    for (q = p; *q; q++) if (*q == '\\' || *q == '/' || *q == ':') b = q + 1;
    return b;
}


static const uint8_t *psec_for(const char *bn)
{
    int i;
    for (i = 0; i < g_npsec; i++) if (!_stricmp(bn, (const char*)g_psec[i])) return g_psec[i];
    return NULL;
}
/* 書庫の組: 索引 xxx.RMF と中身 xxx.001。中身のファイルを順に写しながら差分を当て、索引の位置を直す */
static int build_archive(const char *rmf_path, const char *dat_path, const char *out_rmf, const char *out_dat)
{
    uint32_t rn, dn, i, k, cnt, cap, o = 0, done = 0;
    uint8_t *r = read_all(rmf_path, &rn), *d = read_all(dat_path, &dn), *w = NULL, *moved = NULL;
    int ok = 0;
    if (!r || !d || rn < 21) goto out;
    cnt = *(const uint16_t*)(r + 19);
    if (21 + cnt * 8 > rn) goto out;
    cap = dn + 0x400000;
    w = (uint8_t*)malloc(cap);
    moved = (uint8_t*)calloc(cnt + 1, 1);
    if (!w || !moved) goto out;
    for (;;) {      /* 元の位置の順に */
        uint32_t best = 0xffffffffu, bi = 0, off, len, nl = 0;
        const uint8_t *x, *y;
        char name[14];
        for (i = 0; i < cnt; i++) {
            off = *(const uint32_t*)(r + 21 + i * 8 + 4);
            if (!moved[i] && off < best) { best = off; bi = i; }
        }
        if (best == 0xffffffffu) break;
        off = best;
        if (off + 17 > dn) goto out;
        memcpy(name, d + off, 13); name[13] = 0;
        len = *(const uint32_t*)(d + off + 13);
        if (off + 17 + len > dn) goto out;
        x = dsec_for(name); y = x ? NULL : isec_for(name);
        if (o + 17 + len + (x ? *(const uint32_t*)(x + 24) : 0) + (y ? ISEC_CAP : 0) > cap) goto out;
        memcpy(w + o, d + off, 17);
        if (x) nl = apply_dsec(x, d + off + 17, len, w + o + 17);
        if (y) nl = apply_isec(y, d + off + 17, len, w + o + 17);
        if (nl) { *(uint32_t*)(w + o + 13) = nl; done++; }
        else {
            if (x || y) dbg("%s: original differs\n", name);
            memcpy(w + o + 17, d + off + 17, len); nl = len;
        }
        for (k = 0; k < cnt; k++)
            if (!moved[k] && *(const uint32_t*)(r + 21 + k * 8 + 4) == off && k != bi) { *(uint32_t*)(r + 21 + k * 8 + 4) = o; moved[k] = 1; }
        *(uint32_t*)(r + 21 + bi * 8 + 4) = o; moved[bi] = 1;
        o += 17 + nl;
    }
    dbg("archive: %u of %d files replaced, %u -> %u bytes\n", done, g_ndsec, dn, o);
    ok = done && write_all(out_dat, w, o) && write_all(out_rmf, r, rn);
out:
    free(r); free(d); free(w); free(moved);
    return ok;
}
static int is_archive(const char *bn) { return !_stricmp(bn, "KRONDOR.RMF") || !_stricmp(bn, "KRONDOR.001"); }
static int handled_name(const char *bn) { return !_stricmp(bn, "KRONDOR.EXE") || (g_ndsec && is_archive(bn)); }
static uint32_t file_size(const char *p)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    return GetFileAttributesExA(p, GetFileExInfoStandard, &a) ? a.nFileSizeLow : 0;
}
/* 前の版のパッチで作った写しを消す */
static void drop_old(const char *bn, const char *cur)
{
    char pat[MAX_PATH], old[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE fh;
    wsprintfA(pat, "%s\\????????_*_%s", g_dir, bn);
    fh = FindFirstFileA(pat, &fd);
    if (fh == INVALID_HANDLE_VALUE) return;
    do {
        if (_strnicmp(fd.cFileName, cur, 9)) { wsprintfA(old, "%s\\%s", g_dir, fd.cFileName); DeleteFileA(old); }
    } while (FindNextFileA(fh, &fd));
    FindClose(fh);
}
/* 写しの名前は「パッチの CRC とコールバック番号から作る値_元の大きさ_元の名前」。コードの差し込み先は写しを作るときに決まるので、
 * 写しが既にあるときも元のファイルから型を探し直す */
static const char *patched_path(const char *orig_path, char *buf)
{
    const char *bn = base_name(orig_path);
    char cur[16];
    uint32_t n, key;
    uint8_t *b;
    int ok;
    if (!pick_callbacks()) return NULL;
    if (is_archive(bn)) {
        char rmf[MAX_PATH], dat[MAX_PATH], orm[MAX_PATH], oda[MAX_PATH];
        int l = (int)(bn - orig_path);
        static int bad;
        if (bad || l > 200) return NULL;
        memcpy(rmf, orig_path, l); lstrcpyA(rmf + l, "KRONDOR.RMF");
        memcpy(dat, orig_path, l); lstrcpyA(dat + l, "KRONDOR.001");
        n = file_size(dat) ^ file_size(rmf);
        wsprintfA(orm, "%s\\%08X_%u_KRONDOR.RMF", g_dir, g_blob_crc, n);
        wsprintfA(oda, "%s\\%08X_%u_KRONDOR.001", g_dir, g_blob_crc, n);
        if (!file_size(orm) || !file_size(oda)) {
            wsprintfA(cur, "%08X_", g_blob_crc);
            drop_old("KRONDOR.RMF", cur); drop_old("KRONDOR.001", cur);
            if (!build_archive(rmf, dat, orm, oda)) { bad = 1; dbg("archive build failed\n"); return NULL; }
        }
        lstrcpyA(buf, !_stricmp(bn, "KRONDOR.RMF") ? orm : oda);
        return buf;
    }
    key = g_blob_crc ^ ((uint32_t)g_cb_base * 0x9e3779b1u);
    b = read_all(orig_path, &n);
    if (!b) return NULL;
#ifdef BK_TEST
    {   /* 試験用: 本体に残っている CHEAT CENTRAL（移動の画面で ` キー）を、設定とキーの組み合わせなしで出す */
        char v[8];
        PAT(P_CHEAT[]) = {0x83,0x3e,0xcf,0x08,0x00,0x74,0x35,0x6a,0x2a};
        int a = find_pat(b, n, P_CHEAT, sizeof P_CHEAT / 2, 0, n);
        if (a >= 0 && GetEnvironmentVariableA("BK_CHEAT", v, sizeof v) > 0) {
            static const uint8_t at[] = {5, 0x11, 0x1d, 0x29, 0x35};
            int i;
            for (i = 0; i < 5; i++) b[a + at[i]] = b[a + at[i] + 1] = 0x90;
            key ^= 0xc4ea7;
        }
    }
#endif
    wsprintfA(buf, "%s\\%08X_%u_%s", g_dir, key, n, bn);
    ok = patch_krondor(b, n);
    if (ok && !file_size(buf)) {
        wsprintfA(cur, "%08X_", key);
        drop_old(bn, cur);
        if (psec_for(bn)) apply_psec(psec_for(bn), b, n);
        ok = write_all(buf, b, n);
    }
    free(b);
    return ok ? buf : NULL;
}

/* ------------------------------------------------------------ DOSBox の設定ファイル
 * 12 ドット表示は拡大後の画面が 200 x 倍率（2 / 3 倍）行のときに働く。縦横比の補正（aspect=true）は、出力が overlay / opengl
 * のとき（表示のときに伸ばすので拡大後は 400 行のまま）だけそのまま。ほかの出力では DOSBox が拡大のときに行を足すので false にした写しを渡す。
 * 拡大なし（scaler=none）は normal2x にする。元のファイルはそのまま */
static char g_cf_output[16] = "surface";
static int g_cf_aspect;
static void lower_word(const char *s, char *d, int n)
{
    int i = 0;
    while (*s == ' ' || *s == '\t') s++;
    while (*s && *s != ' ' && *s != '\t' && *s != '\r' && *s != '\n' && *s != '#' && i < n - 1) d[i++] = (char)tolower((unsigned char)*s++);
    d[i] = 0;
}
static const char *conf_path(const char *orig, char *buf)
{
    uint32_t n, i;
    uint8_t *b = read_all(orig, &n);
    char *o, sect[32] = "", key[32], val[32];
    uint32_t on = 0;
    int changed = 0, asp_line = -1, ln_start;
    if (!b) return NULL;
    o = (char*)malloc(n * 2 + 256);
    for (i = 0; i < n;) {
        uint32_t e = i, k;
        const char *line = (const char*)b + i, *eq;
        char tmp[512];
        while (e < n && b[e] != '\n') e++;
        k = e - i < sizeof tmp - 1 ? e - i : sizeof tmp - 1;
        memcpy(tmp, line, k); tmp[k] = 0;
        ln_start = (int)on;
        lower_word(tmp, key, sizeof key);
        if (key[0] == '[') { char *q = strchr(key, ']'); if (q) *q = 0; lstrcpynA(sect, key + 1, sizeof sect); }
        eq = strchr(tmp, '=');
        if (eq && key[0] != '#' && key[0] != '[') {
            char *q = strchr(key, '=');
            if (q) *q = 0;
            lower_word(eq + 1, val, sizeof val);
            if (!strcmp(sect, "sdl") && !strcmp(key, "output")) lstrcpynA(g_cf_output, val, sizeof g_cf_output);
            if (!strcmp(sect, "render") && !strcmp(key, "aspect")) { g_cf_aspect = !strcmp(val, "true"); asp_line = ln_start; }
            if (!strcmp(sect, "render") && !strcmp(key, "scaler") && !strcmp(val, "none")) {
                on += (uint32_t)wsprintfA(o + on, "scaler=normal2x\r\n");
                changed = 1;
                i = e < n ? e + 1 : e;
                continue;
            }
        }
        memcpy(o + on, line, (e < n ? e + 1 : e) - i);
        on += (e < n ? e + 1 : e) - i;
        i = e < n ? e + 1 : e;
    }
    if (g_cf_aspect && !(!strcmp(g_cf_output, "overlay") || !strncmp(g_cf_output, "opengl", 6))) {
        if (asp_line >= 0) {
            char *p = o + asp_line, *q = p;
            uint32_t len;
            while (q < o + on && *q != '\n') q++;
            if (q < o + on) q++;
            len = (uint32_t)(o + on - q);
            memmove(p + 14, q, len);
            memcpy(p, "aspect=false\r\n", 14);
            on = (uint32_t)(p + 14 + len - o);
        } else on += (uint32_t)wsprintfA(o + on, "\r\n[render]\r\naspect=false\r\n");
        g_cf_aspect = 0;
        changed = 1;
    }
    free(b);
    if (!changed) { free(o); return NULL; }
    wsprintfA(buf, "%s\\conf_%08X.conf", g_dir, crc32((const uint8_t*)orig, lstrlenA(orig)));
    if (!write_all(buf, (const uint8_t*)o, on)) { free(o); return NULL; }
    free(o);
    dbg("conf %s -> %s\n", orig, buf);
    return buf;
}

static int g_exe_ok;         /* KRONDOR.EXE に差し込めた */
static FILE *__cdecl hook_fopen(const char *name, const char *mode)
{
    char buf[MAX_PATH];
    const char *pp;
    FILE *f;
    int ln = name ? lstrlenA(name) : 0;
    /* 本体の差し込みができたときだけ書庫も差し替える */
    if (g_hires && ln > 5 && !_stricmp(name + ln - 5, ".conf") && mode && mode[0] == 'r' && !strchr(mode, '+')) {
        pp = conf_path(name, buf);
        if (pp && (f = real_fopen(pp, mode)) != NULL) return f;
        return real_fopen(name, mode);
    }
#ifdef BK_TEST
    if (name && g_logon > 1) dbg("fopen %s (%s)\n", name, mode ? mode : "");
#endif
    if (!name || !g_enabled || (mode && (strchr(mode, 'w') || strchr(mode, 'a')))) return real_fopen(name, mode);
    if (!handled_name(base_name(name))) return real_fopen(name, mode);
#ifdef BK_TEST
    { char sk[64]; if (GetEnvironmentVariableA("BK_SKIPF", sk, sizeof sk) > 0 && strstr(sk, base_name(name))) return real_fopen(name, mode); }
#endif
    EnterCriticalSection(&g_cs);
    if (is_archive(base_name(name)) && !g_exe_ok) pp = NULL;
    else pp = patched_path(name, buf);
    if (!is_archive(base_name(name))) g_exe_ok = pp != NULL;
    if (pp && !install_callbacks()) pp = NULL;
    LeaveCriticalSection(&g_cs);
    if (pp) {
        f = real_fopen(pp, (mode && strchr(mode, '+')) ? "rb" : mode);
        if (f) { dbg("redirect %s -> %s (%s)\n", name, pp, mode); return f; }
    }
    return real_fopen(name, mode);
}
static int hook_iat(void)
{
    uint8_t *base = (uint8_t*)GetModuleHandleA(NULL);
    IMAGE_DOS_HEADER *dh = (IMAGE_DOS_HEADER*)base;
    IMAGE_NT_HEADERS *nh = (IMAGE_NT_HEADERS*)(base + dh->e_lfanew);
    IMAGE_DATA_DIRECTORY *dd = &nh->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    IMAGE_IMPORT_DESCRIPTOR *id = (IMAGE_IMPORT_DESCRIPTOR*)(base + dd->VirtualAddress);
    int done = 0;
    for (; id->Name; id++) {
        const char *dll = (const char*)(base + id->Name);
        IMAGE_THUNK_DATA *ot, *ft;
        if (_stricmp(dll, "msvcrt.dll")) continue;
        ot = (IMAGE_THUNK_DATA*)(base + (id->OriginalFirstThunk ? id->OriginalFirstThunk : id->FirstThunk));
        ft = (IMAGE_THUNK_DATA*)(base + id->FirstThunk);
        for (; ot->u1.AddressOfData; ot++, ft++) {
            IMAGE_IMPORT_BY_NAME *ibn;
            DWORD old;
            if (ot->u1.Ordinal & IMAGE_ORDINAL_FLAG) continue;
            ibn = (IMAGE_IMPORT_BY_NAME*)(base + ot->u1.AddressOfData);
            if (strcmp((const char*)ibn->Name, "fopen")) continue;
            VirtualProtect(&ft->u1.Function, 4, PAGE_READWRITE, &old);
            ft->u1.Function = (DWORD)(uintptr_t)hook_fopen;
            VirtualProtect(&ft->u1.Function, 4, old, &old);
            done = 1;
        }
    }
    return done;
}

#ifdef BK_TEST
#include "testdbg.inc"
#endif

static void init(HMODULE self)
{
    char la[MAX_PATH];
#ifdef BK_TEST
    char v[8];
#endif
    HMODULE crt;
    InitializeCriticalSection(&g_cs);
    if (!GetEnvironmentVariableA("LOCALAPPDATA", la, MAX_PATH)) return;
    wsprintfA(g_dir, "%s\\Krondor_JP", la);
    CreateDirectoryA(g_dir, NULL);
#ifdef BK_TEST
    g_logon = GetEnvironmentVariableA("BK_LOG", v, sizeof v) > 0 ? (v[0] == '2' ? 2 : 1) : 0;
    g_nohi = GetEnvironmentVariableA("BK_NOHI", v, sizeof v) > 0;
#endif
    if (!find_dosbox()) { dbg("unknown DOSBox build\n"); return; }
    crt = GetModuleHandleA("msvcrt.dll");
    if (!crt) return;
    real_fopen = (fopen_t)GetProcAddress(crt, "fopen");
    if (!real_fopen) return;
#ifdef BK_TEST
    if (GetEnvironmentVariableA("BK_NOJP", v, sizeof v) > 0) { testdbg_init(); real_fopen = (fopen_t)GetProcAddress(crt, "fopen"); return; }
#endif
    if (!load_blob(self)) { dbg("no patch data\n"); return; }
    if (!hook_iat()) { dbg("fopen import not found\n"); return; }
#ifdef BK_TEST
    testdbg_init();
    if (GetEnvironmentVariableA("BK_NOJP", v, sizeof v) > 0) return;
#endif
    g_enabled = 1;
    hires_init();
    dbg("Krondor JP active, blob %08X, %d glyphs\n", g_blob_crc, g_ngl);
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID r)
{
    (void)r;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        proxy_init();
        init(h);
#ifdef BK_TEST
        testio_init();
#endif
    }
    return TRUE;
}
