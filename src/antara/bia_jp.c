/*
 * Betrayal in Antara 日本語化パッチ（実行時部分）
 * ANTARAR.EXE に winmm.dll の代理として読み込まれる。ゲームのファイルは書き換えない。
 * ゲームの中の番地は型（sigs.h）で探す。
 *  - 文字: 幅の表・折り返し・1 文字の描画の 3 か所に割り込み、2 バイトの日本語を東雲フォントで描く
 *  - 文章: 会話・画面の文字列（message リソース）を日本語にしたものを %LOCALAPPDATA%\Antara_JP に作り、
 *          ゲームが「番号.MSG」を探したときにそれを渡す
 *  - 映像: せりふのあるムービーの下の黒い帯に字幕を描く
 */
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#include "resource.h"
#include "sigs.h"

void proxy_init(void);
char g_dir[MAX_PATH];             /* %LOCALAPPDATA%\Antara_JP */
#ifndef BIA_TEST
#define dbg(...) ((void)0)
#else
void testio_init(void);
void testio_frame(const uint32_t *px, int pitch);
static FILE *g_log;
static int g_logon;
void dbg(const char *fmt, ...)
{
    va_list ap;
    if (!g_logon) return;
    { static HANDLE lh; char p[MAX_PATH], t[2048]; int n; DWORD w;
    if (!lh) { wsprintfA(p, "%s\\log.txt", g_dir); lh = CreateFileA(p, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_ALWAYS, 0, NULL); }
    va_start(ap, fmt); n = _vsnprintf(t, sizeof t - 1, fmt, ap); va_end(ap); if (n < 0) n = sizeof t - 1;
    WriteFile(lh, t, n, &w, NULL); }
}
#endif

/* ------------------------------------------------------- パッチデータ（字形）
 * 'BIJ1', u32 節の数, 節 {u8 種類, u32 長さ, 中身}
 *  'G' 字形: u32 件数, {u16 符号, u8 禁則（1 行頭に置かない, 2 行末に置かない, 8 続けて使う字）, u8 0, u8 美咲[8], u16 東雲12[12], 東雲14[14], 東雲16[16]}
 *  'M' 文章: src/msg.inc を見ること
 *  'S' 字幕: src/movie.inc を見ること */
#pragma pack(push, 1)
typedef struct { uint16_t code; uint8_t kin, z; uint8_t m8[8]; uint16_t s12[12], s14[14], s16[16]; } glyph_t;
#pragma pack(pop)
static const uint8_t *g_blob; static uint32_t g_bloblen;
static const glyph_t *g_gl; static uint32_t g_ngl;
static const glyph_t **g_map;     /* 符号 → 字形 */
#define IS_LEAD(c) (((c) >= 0x80 && (c) < 0xa8) || ((c) >= 0x0e && (c) < 0x20))
#define IS_TRAIL(c) ((c) >= 0xa8)
static const uint8_t *section(int k, uint32_t *len)
{
    uint32_t i, n; const uint8_t *p = g_blob + 8;
    if (!g_blob || memcmp(g_blob, "BIJ1", 4)) return NULL;
    n = *(uint32_t*)(g_blob + 4);
    for (i = 0; i < n; i++) { uint32_t l = *(uint32_t*)(p + 1); if (*p == k) { *len = l; return p + 5; } p += 5 + l; }
    return NULL;
}
static const glyph_t *glyph(int a, int b) { return g_map ? g_map[a << 8 | b] : NULL; }
static int load_blob(HMODULE me)
{
    HRSRC r = FindResourceA(me, MAKEINTRESOURCEA(IDR_PATCH), RT_RCDATA);
    uint32_t l, i; const uint8_t *p;
    if (!r) return 0;
    g_blob = (const uint8_t*)LockResource(LoadResource(me, r)); g_bloblen = SizeofResource(me, r);
    p = section('G', &l); if (!p) return 0;
    g_ngl = *(uint32_t*)p; g_gl = (const glyph_t*)(p + 4);
    g_map = (const glyph_t**)calloc(65536, sizeof *g_map);
    for (i = 0; i < g_ngl; i++) g_map[g_gl[i].code] = &g_gl[i];
    return 1;
}

/* ------------------------------------------------------- 差し込みの道具 */
static uint8_t *g_text; static uint32_t g_tlen;
static uint8_t *find_sig(const char *s)
{
    uint8_t v[128]; uint8_t m[128]; int n = 0; uint32_t i; uint8_t *r = NULL;
    while (*s && n < 128) {
        while (*s == ' ') s++;
        if (!*s) break;
        if (*s == '?') { m[n] = 0; v[n++] = 0; } else { m[n] = 1; v[n++] = (uint8_t)strtoul(s, NULL, 16); }
        s += 2;
    }
    for (i = 0; i + n <= g_tlen; i++) {
        int k = 0;
        if (g_text[i] != v[0]) continue;
        while (k < n && (!m[k] || g_text[i + k] == v[k])) k++;
        if (k == n) { if (r) return NULL; r = g_text + i; }     /* 2 か所以上なら使わない */
    }
    return r;
}
static void put_jmp(uint8_t *at, void *to)
{
    DWORD old;
    VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old);
    at[0] = 0xe9; *(int32_t*)(at + 1) = (int32_t)((uint8_t*)to - at - 5);
    VirtualProtect(at, 5, old, &old); FlushInstructionCache(GetCurrentProcess(), at, 5);
}
/* 先頭の n バイト（命令の切れ目、相対の飛び先を含まない）を写して続きへ飛ぶ */
static void *trampoline(uint8_t *at, int n)
{
    uint8_t *t = (uint8_t*)VirtualAlloc(NULL, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    memcpy(t, at, n); t[n] = 0xe9; *(int32_t*)(t + n + 1) = (int32_t)(at + n - (t + n + 5));
    return t;
}
void *patch_iat(HMODULE m, const char *dll, const char *fn, void *hook)
{
    uint8_t *b = (uint8_t*)m; void *orig = NULL;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew);
    IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR*)(b + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    if ((uint8_t*)d == b) return NULL;
    for (; d->Name; d++) {
        IMAGE_THUNK_DATA *ot, *ft;
        if (lstrcmpiA((const char*)(b + d->Name), dll)) continue;
        ot = (IMAGE_THUNK_DATA*)(b + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk)); ft = (IMAGE_THUNK_DATA*)(b + d->FirstThunk);
        for (; ot->u1.AddressOfData; ot++, ft++) {
            DWORD old;
            if (ot->u1.Ordinal & IMAGE_ORDINAL_FLAG) continue;
            if (strcmp((const char*)((IMAGE_IMPORT_BY_NAME*)(b + ot->u1.AddressOfData))->Name, fn)) continue;
            if (ft->u1.Function == (DWORD)(uintptr_t)hook) continue;
            orig = (void*)ft->u1.Function;
            VirtualProtect(&ft->u1.Function, 4, PAGE_READWRITE, &old);
            ft->u1.Function = (DWORD)(uintptr_t)hook;
            VirtualProtect(&ft->u1.Function, 4, old, &old);
        }
    }
    return orig;
}

/* ------------------------------------------------------- 文字
 * ゲームの文字の箱（FontMgr の作業領域）: +0 幅 u16, +2 高さ, +4 色, +0xe 文字列の取っ手, +0x24 フォント番号, +0x40 薄く描く,
 * +0x42 そろえ, +0x44 x, +0x46 y, +0x48 行の高さ, +0x4a 画像の取っ手, +0x4c 最初の字, +0x50 最後の字, +0x54 幅の表[256], +0x154 高さの表[256] */
typedef struct {
    uint16_t w, h, color; uint16_t f6[4]; int16_t text; uint8_t f10[0x14]; int16_t font; uint8_t f26[0x1a];
    uint16_t dim; int16_t align; uint16_t x, y, lineh; int16_t bmp; int32_t first, last; uint8_t cw[256], ch[256];
} box_t;
static void (__fastcall *o_setfont)(box_t *, void *, int, int, const char **);
static void (__fastcall *o_width)(box_t *, void *, int, int, int *, int *);
static void (__fastcall *o_drawch)(box_t *, void *, int);
static uint8_t **g_memmgr;        /* 取っ手 → 番地の表を持つ物へのポインタ（型の中の番地から取る） */
static uint8_t *deref(int h) { return *(uint8_t**)(*(uint8_t**)(*g_memmgr + 8) + h * 32 + 4); }

/* 行の高さから日本語の大きさを決める（英字と同じ箱に収まる大きさ） */
static int face(const box_t *b) { return b->lineh < 12 ? 8 : b->lineh < 14 ? 12 : b->lineh < 18 ? 14 : 16; }
static void fix_table(box_t *b)
{
    int i, s = face(b);
    for (i = 0x0e; i < 0x20; i++) { b->cw[i] = (uint8_t)s; b->ch[i] = (uint8_t)s; }
    for (i = 0x80; i < 0xa8; i++) { b->cw[i] = (uint8_t)s; b->ch[i] = (uint8_t)s; }
    for (i = 0xa8; i < 0x100; i++) { b->cw[i] = 0; b->ch[i] = (uint8_t)s; }
}
static void __fastcall h_setfont(box_t *b, void *e, int font, int h, const char **pp)
{
    o_setfont(b, e, font, h, pp);
#ifdef BIA_TEST
    { static int seen[16], n; int i; for (i = 0; i < n && seen[i] != font; i++); if (i == n && n < 16) { seen[n++] = font; dbg("font %d -> %d line %d box %d x %d\n", font, b->font, b->lineh, b->w, b->h); } }
#endif
    if (b->lineh == 12 && b->font == 2) b->lineh = 13;                       /* 街の説明の 12 ドットの字体（本・品物の一覧も）: 行間を 1 ドット */
    if (b->lineh == 8) b->lineh = 12;                 /* システムの 8 ドットの字: 日本語は 12 ドットで描く */
    if (b->lineh == 14) b->lineh = 16;                               /* 14 ドットの字に行間を 2 ドット */
    fix_table(b);
}
static void draw_jp(box_t *b, const glyph_t *g)
{
    int s = face(b), r, c, yo = 0;
    uint8_t *px = deref(b->bmp) + 0x2e;
    if (b->lineh > s && b->lineh != 16 && b->lineh != 13) yo = (b->lineh - s) / 2;
    for (r = 0; r < s; r++) {
        int y = b->y + yo + r;
        unsigned v = s == 8 ? g->m8[r] << 8 : s == 12 ? g->s12[r] : s == 14 ? g->s14[r] : g->s16[r];
        uint8_t *q;
        if (y < 0 || y >= b->h) continue;
        if (b->dim) v &= (y & 1) ? 0xaaaa : 0x5555;
        q = px + y * b->w + b->x;
        for (c = 0; v; c++, v = (v << 1) & 0xffff) if ((v & 0x8000) && b->x + c < b->w) q[c] = (uint8_t)b->color;
    }
    b->x = (uint16_t)(b->x + s);
}
static void __fastcall h_drawch(box_t *b, void *e, int ch)
{
    static int lead;
    int c = ch & 0xff;
    if (IS_LEAD(c)) { lead = c; return; }
    if (IS_TRAIL(c)) {
        const glyph_t *g = lead ? glyph(lead, c) : NULL;
        lead = 0;
        if (g) draw_jp(b, g);
        return;
    }
    lead = 0;
    if ((b->font < 0 || b->font == 999) && b->lineh == 12) { b->y += 2; o_drawch(b, e, ch); b->y -= 2; } else o_drawch(b, e, ch);
}
/* 折り返し: *pos から始めて 1 行に入るバイト数を返し、*pos を次の行の頭へ進める。
 * 元の処理と同じく、空白で折り返し、\r\n / \n で改行する。日本語は字の間で折り返し、禁則を守る */
static int16_t __fastcall h_wrap(box_t *b, void *e, int *pos, int maxw)
{
#ifdef BIA_TEST
    { static int on = -1; char v[4]; if (on < 0) on = GetEnvironmentVariableA("BIA_STACK", v, 4) > 0;
      if (on) { uint32_t *q = (uint32_t*)&pos; int k; dbg("wrap w%d h%d max%d:", b->w, b->h, maxw); for (k = -4; k < 400; k++) if (q[k] > 0x401000 && q[k] < 0x48f000 && ((uint8_t*)q[k])[-5] == 0xe8) dbg(" %x", q[k]); dbg("\n"); } }
#endif
    const uint8_t *t = deref(b->text) + *pos;
    int i = 0, w = 0, brk = 0, next = 0, font = b->font, pk = 0, started = 0, r = 0;
    uint16_t col = b->color; int16_t al = b->align;
    for (;;) {
        int c = t[i], n = 1, cw, k = 0;
        if (!c) { r = i; next = i; break; }
        if (c == '\r' || c == '\n') {
            r = i; next = i + 1;
            if (c == '\r' && t[i + 1] == '\n') next++;
            else if (c == '\n' && t[i + 1] == '\r' && t[i + 2] != '\n') next++;
            break;
        }
        if (c == '|') {                                             /* 書式 |f番号| |c色| |aそろえ| */
            int j = i + 1, kind = t[j], v = 0;
            if (kind == 'f' || kind == 'c' || kind == 'a') {
                for (j++; t[j] >= '0' && t[j] <= '9'; j++) v = v * 10 + t[j] - '0';
                if (kind == 'f') h_setfont(b, 0, v, 0, NULL);
            }
            while (t[j] && t[j] != '|') j++;
            i = t[j] ? j + 1 : j;
            continue;
        }
        if (c == ' ') { if (started) { brk = i; next = i; while (t[next] == ' ') next++; } w += b->cw[' ']; i++; pk = 2; if (w > maxw && brk) { r = brk; break; } continue; }
        if (IS_LEAD(c) && IS_TRAIL(t[i + 1])) {
            const glyph_t *g = glyph(c, t[i + 1]);
            n = 2; k = 4 | (g ? g->kin : 0);
        }
        cw = b->cw[c];
        /* 直前の字とこの字の間で折れるか */
        if (started && ((k & 4) || (pk & 4)) && !(k & 1) && !(pk & 2) && !((k & 8) && (pk & 8)) && !(!(k & 4) && (c == '.' || c == ',' || c == '!' || c == '?' || c == ')' || c == '%'))) { brk = i; next = i; }
        if (w + cw > maxw) {
            if (brk) { r = brk; break; }
            if (started) { r = i; next = i; break; }                 /* 折れる所がない: その場で切る */
        }
        w += cw; i += n; pk = k; started = 1;
    }
    if (b->font != font) h_setfont(b, 0, font, 0, NULL);
    b->color = col; b->align = al;
    *pos += next;
    return (int16_t)r;
}
static int hook_text(void)
{
    uint8_t *sf = find_sig(SIG_SETFONT), *wd = find_sig(SIG_WIDTH), *dc = find_sig(SIG_DRAWCH), *wr = find_sig(SIG_WRAP), *p;
    int i;
    dbg("setfont %p width %p drawch %p wrap %p\n", sf, wd, dc, wr);
    if (!sf || !wd || !dc || !wr) return 0;
    for (p = wd, i = 0; i < 0x40; i++) if (p[i] == 0xa1 && p[i + 5] == 0x8b) { g_memmgr = *(uint8_t***)(p + i + 1); break; }   /* mov eax,[memmgr] */
    if (!g_memmgr) return 0;
    *(void**)&o_setfont = trampoline(sf, 6);      /* push ebp; mov ebp,esp; sub esp,8 */
    *(void**)&o_width = (void*)wd;
    *(void**)&o_drawch = trampoline(dc, 6);
    put_jmp(sf, (void*)h_setfont); put_jmp(dc, (void*)h_drawch); put_jmp(wr, (void*)h_wrap);
    return 1;
}

#include "files.inc"
#include "movie.inc"
#include "exe.inc"

BOOL WINAPI DllMain(HINSTANCE me, DWORD why, LPVOID r)
{
    (void)r;
    if (why == DLL_PROCESS_ATTACH) {
        HMODULE exe = GetModuleHandleA(NULL); uint8_t *b = (uint8_t*)exe;
        IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew);
        IMAGE_SECTION_HEADER *s = IMAGE_FIRST_SECTION(nt);
        wchar_t up[MAX_PATH]; char v[8];
        DisableThreadLibraryCalls(me);
        proxy_init();
        g_text = b + s->VirtualAddress; g_tlen = s->Misc.VirtualSize;
        if (!GetEnvironmentVariableW(L"LOCALAPPDATA", up, MAX_PATH - 20)) return TRUE;
        { wchar_t sp[MAX_PATH]; if (GetShortPathNameW(up, sp, MAX_PATH - 20)) lstrcpyW(up, sp); }     /* 日本語のユーザー名でも A 系の関数で開けるように */
        WideCharToMultiByte(CP_ACP, 0, up, -1, g_dir, MAX_PATH - 20, NULL, NULL);
        lstrcatA(g_dir, "\\Antara_JP"); CreateDirectoryA(g_dir, NULL);
#ifdef BIA_TEST
        if (GetEnvironmentVariableA("BIA_LOG", v, sizeof v)) g_logon = v[0] - '0';
        testio_init();
        if (GetEnvironmentVariableA("BIA_NOJP", v, sizeof v)) { hook_movie(exe, 0); return TRUE; }
#endif
        (void)v;
        if (!load_blob(me) || !hook_text()) { dbg("no hook\n"); return TRUE; }
        hook_files(exe);
        hook_movie(exe, 1);
        hook_exe(exe);
    }
#ifdef BIA_TEST
    else if (why == DLL_PROCESS_DETACH) { uint32_t *q = (uint32_t*)&me; int k; dbg("%u detach:", GetTickCount()); for (k = 0; k < 600; k++) if (q[k] > 0x401000 && q[k] < 0x48f000) dbg(" %x", q[k]); dbg("\n"); }
#endif
    return TRUE;
}
