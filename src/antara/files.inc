/* 「番号.MSG」を開くときに、日本語の写しがあればそれを渡す */
static HANDLE (WINAPI *o_cf)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE) = CreateFileA;
static HANDLE (WINAPI *o_ff)(LPCSTR, LPWIN32_FIND_DATAA) = FindFirstFileA;
static DWORD (WINAPI *o_ga)(LPCSTR) = GetFileAttributesA;
static void movie_open(const char *name, HANDLE h);
/* ------------------------------------------------------- 日本語の message を作る
 * ゲームの RESMAP / RESSCI（またはばらの 番号.MSG）を読み、パッチデータの 'M' 節の項目だけを日本語に入れ替えて
 * %LOCALAPPDATA%\\Antara_JP\\msg\\番号.MSG に書く。元のデータはこのパッチには入っていない。
 * 'M': u16 件数, {u16 番号, u8 ばらのファイルか, u16 項目数, {u8 no, ve, co, sq, u32 元の文の CRC, u16 長さ, 日本語}} */
static uint32_t crc32(const uint8_t *p, uint32_t n)
{
    static uint32_t t[256]; uint32_t c = 0xffffffff, i, k;
    if (!t[1]) for (i = 0; i < 256; i++) { for (c = i, k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1; t[i] = c; }
    for (c = 0xffffffff, i = 0; i < n; i++) c = t[(c ^ p[i]) & 255] ^ (c >> 8);
    return ~c;
}
static uint8_t *read_all(const char *path, uint32_t *n)
{
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL); uint8_t *b; DWORD g;
    if (h == INVALID_HANDLE_VALUE) return NULL;
    *n = GetFileSize(h, NULL); b = (uint8_t*)malloc(*n + 8);
    if (b) { ReadFile(h, b, *n, &g, NULL); memset(b + *n, 0, 8); if (g != *n) { free(b); b = NULL; } }
    CloseHandle(h); return b;
}
static void unlzs(const uint8_t *s, uint32_t sn, uint8_t *d, uint32_t n)
{
    uint32_t acc = 0, p = 0, o = 0; int nb = 0;
#define BITS(k) (nb < (k) ? (acc = acc << 8 | (p < sn ? s[p] : 0), p++, nb += 8, nb < (k) ? (acc = acc << 8 | (p < sn ? s[p] : 0), p++, nb += 8) : 0) : 0, nb -= (k), (acc >> nb) & ((1u << (k)) - 1))
    while (o < n) {
        uint32_t off, l, x;
        if (!BITS(1)) { d[o++] = (uint8_t)BITS(8); continue; }
        if (BITS(1)) { off = BITS(7); if (!off) break; } else off = BITS(11);
        l = BITS(2);
        if (l < 3) l += 2; else { l = BITS(2); if (l < 3) l += 5; else { l = 8; do { x = BITS(4); l += x; } while (x == 15); } }
        while (l-- && o < n) { d[o] = o >= off ? d[o - off] : 0; o++; }
    }
}
/* 書庫から message の番号 num を取り出す */
static uint8_t *g_rmap[4]; static HANDLE g_rsci[4];
static uint8_t *from_volume(const char *dir, int type, int num, uint32_t *n)
{
    int v; char p[MAX_PATH + 20]; uint32_t l;
    for (v = 1; v <= 3; v++) {
        uint8_t *m, *t;
        if (!g_rmap[v]) {
            wsprintfA(p, "%sRESMAP.%03d", dir, v); g_rmap[v] = read_all(p, &l);
            wsprintfA(p, "%sRESSCI.%03d", dir, v); g_rsci[v] = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        }
        if (!(m = g_rmap[v]) || g_rsci[v] == INVALID_HANDLE_VALUE) continue;
        for (t = m; *t != 0xff; t += 3) if ((*t & 0x7f) == type) {
            uint8_t *q = m + *(uint16_t*)(t + 1), *e = m + *(uint16_t*)(t + 4);
            for (; q + 6 <= e; q += 6) if (*(uint16_t*)q == num) {
                uint8_t h[13], *c, *u; DWORD g; uint32_t cs, us;
                SetFilePointer(g_rsci[v], *(uint32_t*)(q + 2), NULL, FILE_BEGIN);
                if (!ReadFile(g_rsci[v], h, 13, &g, NULL) || g != 13) return NULL;
                cs = *(uint32_t*)(h + 3); us = *(uint32_t*)(h + 7);
                if (cs > 0x400000 || us > 0x400000 || !(c = (uint8_t*)malloc(cs + 8))) return NULL;
                ReadFile(g_rsci[v], c, cs, &g, NULL); memset(c + cs, 0, 8);
                if (*(uint16_t*)(h + 11) == 0) { *n = us; return c; }
                if (*(uint16_t*)(h + 11) != 0x20 || !(u = (uint8_t*)calloc(us + 8, 1))) { free(c); return NULL; }
                unlzs(c, cs, u, us); free(c); *n = us; return u;
            }
        }
    }
    return NULL;
}
/* res = u32 版, u16 後ろの表の位置 - 6, u16, u16 個数, 11 バイト × 個数, 文字列, 後ろの表（7 バイト × 個数） */
static int build_msg(const uint8_t *r, uint32_t rn, const uint8_t *it, int ni, const char *out)
{
    uint32_t cnt = *(uint16_t*)(r + 8), tail = *(uint16_t*)(r + 4) + 6u, i, o, cap = rn + 64; const uint8_t *q = it; uint8_t *d; int k, ok; HANDLE h; DWORD g;
    if (rn < 10 || tail > rn || 10 + cnt * 11 > tail) return 0;
    for (k = 0; k < ni; k++) { cap += *(uint16_t*)(q + 8) + 1; q += 10 + *(uint16_t*)(q + 8); }
    d = (uint8_t*)malloc(cap + 2); if (!d) return 0;
    d[0] = 0x0f; d[1] = 0; d += 2; o = 10 + cnt * 11; memcpy(d, r, o);
    for (i = 0; i < cnt; i++) {
        const uint8_t *e = r + 10 + i * 11, *s = r + *(uint16_t*)(e + 5); uint32_t l;
        if (s >= r + rn) { free(d - 2); return 0; }
        l = (uint32_t)strlen((const char*)s);
        for (q = it, k = 0; k < ni; k++, q += 10 + *(uint16_t*)(q + 8))
            if (!memcmp(q, e, 4)) { if (*(uint32_t*)(q + 4) == crc32(s, l)) { s = q + 10; l = *(uint16_t*)(q + 8); } break; }
        if (o + l + 1 > 0xffff) { free(d - 2); return 0; }
        *(uint16_t*)(d + 10 + i * 11 + 5) = (uint16_t)o; memcpy(d + o, s, l); d[o + l] = 0; o += l + 1;
    }
    *(uint16_t*)(d + 4) = (uint16_t)(o - 6);
    memcpy(d + o, r + tail, rn - tail); o += rn - tail; d -= 2;
    h = CreateFileA(out, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); ok = h != INVALID_HANDLE_VALUE && WriteFile(h, d, o + 2, &g, NULL) && g == o + 2;
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    free(d); return ok;
}
#include "pics.inc"
static void make_messages(void)
{
    uint32_t l, id[3], old[3] = {0}, n; const uint8_t *p = section('M', &l); int c, i, made = 0; char dir[MAX_PATH], b[MAX_PATH + 40], *q; HANDLE h; DWORD g;
    if (!p) return;
    GetModuleFileNameA(NULL, dir, MAX_PATH); q = strrchr(dir, '\\'); if (!q) return; q[1] = 0;
    /* 前に作った物が今のパッチ・今のゲームのものなら、そのまま使う */
    id[0] = 0x31474d42; id[1] = crc32(p, l) ^ pics_crc(); id[2] = 0;
    for (i = 1; i <= 3; i++) { uint8_t *m; wsprintfA(b, "%sRESMAP.%03d", dir, i); if ((m = read_all(b, &n)) != NULL) { id[2] = id[2] * 31 + crc32(m, n); free(m); } }
    wsprintfA(b, "%s\\msg", g_dir); CreateDirectoryA(b, NULL); lstrcatA(b, "\\ok.bin");
    h = CreateFileA(b, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) { ReadFile(h, old, 12, &g, NULL); CloseHandle(h); }
    if (!memcmp(id, old, 12)) return;
    DeleteFileA(b);
    c = *(uint16_t*)p; p += 2;
    for (i = 0; i < c; i++) {
        int num = *(uint16_t*)p, loose = p[2], ni = *(uint16_t*)(p + 3), k; const uint8_t *it = p + 5; uint8_t *r = NULL, *f = NULL; char o[MAX_PATH + 40];
        for (p = it, k = 0; k < ni; k++) p += 10 + *(uint16_t*)(p + 8);
        wsprintfA(b, "%s%d.MSG", dir, num); wsprintfA(o, "%s\\msg\\%d.MSG", g_dir, num);
        f = read_all(b, &n);                                         /* ばらのファイルがあるものは、ゲームもそちらを使う */
        if (f) { if (n > 12 && f[0] == 0x0f && !f[1]) { r = f + 2; n -= 2; } }
        if (!f != !loose) { free(f); continue; }
        if (!r) r = from_volume(dir, 15, num, &n);
        if (r && build_msg(r, n, it, ni, o)) made++; else { DeleteFileA(o); dbg("msg %d failed\n", num); }
        free(f ? f : r);
    }
    dbg("messages %d / %d\n", made, c);
    make_pics(dir);
    wsprintfA(b, "%s\\msg\\ok.bin", g_dir);
    h = CreateFileA(b, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) { WriteFile(h, id, 12, &g, NULL); CloseHandle(h); }
    for (i = 1; i <= 3; i++) { free(g_rmap[i]); if (g_rsci[i] && g_rsci[i] != INVALID_HANDLE_VALUE) CloseHandle(g_rsci[i]); }
}
static const char *redirect(const char *n, char *buf)
{
    const char *b = n, *p; int d = 0;
    for (p = n; *p; p++) if (*p == '\\' || *p == '/' || *p == ':') b = p + 1;
    for (p = b; *p >= '0' && *p <= '9'; p++) d++;
    if (!d || d > 5 || (lstrcmpiA(p, ".msg") && lstrcmpiA(p, ".v56") && lstrcmpiA(p, ".p56"))) return n;
    wsprintfA(buf, "%s\\msg\\%s", g_dir, b);
    return GetFileAttributesA(buf) != INVALID_FILE_ATTRIBUTES ? buf : n;
}
static HANDLE WINAPI h_cf(LPCSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t)
{
    char b[MAX_PATH + 20]; HANDLE h;
#ifdef BIA_TEST
    /* 試験: jp_movie.txt に書いた番号のムービーを、どのムービーの代わりにも再生する */
    { static char m[MAX_PATH]; size_t l = strlen(n); if (l > 4 && !_stricmp(n + l - 4, ".vmd")) { FILE *q = fopen("jp_movie.txt", "r"); int k; if (q) { if (fscanf(q, "%d", &k) == 1) { const char *z = strrchr(n, '\\'); sprintf(m, "%.*s%d.vmd", z ? (int)(z + 1 - n) : 0, n, k); n = m; } fclose(q); } } }
#endif
    h = o_cf(redirect(n, b), a, s, sa, c, f, t);
    dbg("open %s%s -> %p\n", n, redirect(n, b) == b ? " [JP]" : "", h);
    movie_open(n, h);
    return h;
}
static HANDLE WINAPI h_ff(LPCSTR n, LPWIN32_FIND_DATAA d) { char b[MAX_PATH + 20]; HANDLE h = o_ff(redirect(n, b), d); dbg("find %s -> %p\n", n, h); return h; }
static DWORD WINAPI h_ga(LPCSTR n) { char b[MAX_PATH + 20]; DWORD v = o_ga(redirect(n, b)); dbg("attr %s -> %x\n", n, v); return v; }
static void hook_files(HMODULE exe)
{
    void *p;
    make_messages();
    if ((p = patch_iat(exe, "KERNEL32.dll", "CreateFileA", h_cf)) != NULL) *(void**)&o_cf = p;
    if ((p = patch_iat(exe, "KERNEL32.dll", "FindFirstFileA", h_ff)) != NULL) *(void**)&o_ff = p;
    if ((p = patch_iat(exe, "KERNEL32.dll", "GetFileAttributesA", h_ga)) != NULL) *(void**)&o_ga = p;
}
