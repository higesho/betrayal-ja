/* ムービーの字幕: 番号.VMD を開いている間、画面を出す直前に下の黒い帯へ描く
 * 'S': u16 本数, {u16 番号, u16 枚数, {u32 始まり ms, u32 終わり ms, u16 長さ, 日本語（改行は \n）}} */
typedef struct surf surf;
static int (WINAPI *o_create)(void *, int, int, surf **);
static int (WINAPI *o_trig)(void *);
static int (WINAPI *o_peek)(surf *, RECT *, uint32_t **, int *);
static BOOL (WINAPI *o_close)(HANDLE) = CloseHandle;
static surf *g_main;
static HANDLE g_mh; static const uint8_t *g_mv; static int g_mvn, g_mon, g_shown = -1; static DWORD g_mt0; static int g_dirty;
#define BAND_TOP 418
static void movie_open(const char *name, HANDLE h)
{
    const char *b = name, *p; int num = 0, i, n, k; uint32_t l; const uint8_t *s;
    if (h == INVALID_HANDLE_VALUE) return;
    for (p = name; *p; p++) if (*p == '\\' || *p == '/' || *p == ':') b = p + 1;
    for (p = b; *p >= '0' && *p <= '9'; p++) num = num * 10 + *p - '0';
    if (p == b || lstrcmpiA(p, ".vmd")) return;
    g_mv = NULL; g_mon = 0; g_mh = h; g_shown = -1; g_mt0 = 0;
    if (!(s = section('S', &l))) return;
    for (n = *(uint16_t*)s, s += 2, i = 0; i < n; i++) {
        int id = *(uint16_t*)s, c = *(uint16_t*)(s + 2); const uint8_t *q = s + 4;
        for (s = q, k = 0; k < c; k++) s += 10 + *(uint16_t*)(s + 8);
        if (id == num) { g_mv = q; g_mvn = c; }
    }
    g_mon = 1; dbg("movie %d subs %d\n", num, g_mv ? g_mvn : 0);
}
static BOOL WINAPI h_close(HANDLE h)
{
    if (g_mon && h == g_mh) { dbg("movie end %u ms\n", g_mt0 ? GetTickCount() - g_mt0 : 0); g_mon = 0; g_mv = NULL; g_mh = NULL; }
    return o_close(h);
}
static void band_clear(uint32_t *px, int pitch)
{
    int x, y;
    for (y = BAND_TOP; y < 480; y++) for (x = 0; x < 640; x++) ((uint32_t*)((uint8_t*)px + y * pitch * 4))[x] = 0xff000000;
}
static void band_text(uint32_t *px, int pitch, const uint8_t *t, int n)
{
    int lines = 1, i, y, ln, a;
    for (i = 0; i < n; i++) if (t[i] == '\n') lines++;
    y = lines > 2 ? BAND_TOP + 2 : lines == 2 ? BAND_TOP + 8 : BAND_TOP + 18;
    for (a = 0, ln = 0; ln < lines; ln++, y += 20) {
        int e = a, x, r, c;
        while (e < n && t[e] != '\n') e++;
        x = (640 - (e - a) / 2 * 16) / 2;
        for (i = a; i + 1 < e; i += 2, x += 16) {
            const glyph_t *g = glyph(t[i], t[i + 1]);
            if (!g || x < 0 || x > 624) continue;
            for (r = 0; r < 16; r++) for (c = 0; c < 16; c++) if (g->s16[r] & (0x8000 >> c)) ((uint32_t*)((uint8_t*)px + (y + r) * pitch * 4))[x + c] = 0xfff0f0e8;
        }
        a = e + 1;
    }
}
static void movie_frame(uint32_t *px, int pitch)
{
    int i, cur = -1; const uint8_t *q, *hit = NULL; DWORD t;
    if (!g_mv) { if (g_dirty) { band_clear(px, pitch); g_dirty = 0; } return; }
    if (!g_mt0) g_mt0 = GetTickCount() | 1;
    t = GetTickCount() - g_mt0;
#ifdef BIA_TEST
    { static uint8_t old[400]; int k, d = 0;
      for (k = 0; k < 400; k++) { uint32_t v = ((uint32_t*)((uint8_t*)px + (80 + k / 20 * 16) * pitch * 4))[70 + k % 20 * 26]; uint8_t g = (uint8_t)((v & 255) / 4 + (v >> 8 & 255) / 2 + (v >> 16 & 255) / 4); if (abs(g - old[k]) > 24) d++; old[k] = g; }
      if (d > 60) dbg("cut %u %d\n", t, d); }
#endif
    for (q = g_mv, i = 0; i < g_mvn; i++) { if (t >= *(uint32_t*)q && t < *(uint32_t*)(q + 4)) { cur = i; hit = q; } q += 10 + *(uint16_t*)(q + 8); }
    if (cur != g_shown || cur >= 0) { band_clear(px, pitch); if (hit) band_text(px, pitch, hit + 10, *(uint16_t*)(hit + 8)); }
    g_dirty = cur >= 0; g_shown = cur;
}
static int WINAPI h_create(void *c, int w, int h, surf **o)
{
    int r = o_create(c, w, h, o);
    dbg("surface %d x %d = %p (%d)\n", w, h, *o, r);
    if (!r && w == 640 && h == 480 && !g_main) g_main = *o;
    return r;
}
static int WINAPI h_trig(void *c)
{
    uint32_t *px; int pitch;
    if (g_main && o_peek && !o_peek(g_main, NULL, &px, &pitch)) {
        movie_frame(px, pitch);
#ifdef BIA_TEST
        testio_frame(px, pitch);
#endif
    }
    return o_trig(c);
}
static void hook_movie(HMODULE exe, int on)
{
    void *p;
    *(void**)&o_create = patch_iat(exe, "SDirectX.dll", "SDirect3DSurfaceCreate", h_create);
    *(void**)&o_trig = patch_iat(exe, "SDirectX.dll", "SDirect3DUnlockAndTrigger", h_trig);
    *(void**)&o_peek = (void*)GetProcAddress(GetModuleHandleA("SDirectX.dll"), "SDirect3DSurfacePeekBufferPtr");
    if (on && (p = patch_iat(exe, "KERNEL32.dll", "CloseHandle", h_close)) != NULL) *(void**)&o_close = p;
}
