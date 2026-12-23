/* 画像（VIEW / PIC）の中の英字を日本語に描き替えた写しを作る。手順は tools/pics.py の先頭を見ること */
static uint32_t pics_crc(void) { uint32_t l; const uint8_t *p = section('V', &l); return p ? crc32(p, l) * 3 : 0; }
#define U16(p) (*(const uint16_t*)(p))
#define U32(p) (*(const uint32_t*)(p))
typedef struct { uint32_t off; int w, h, skip, comp; uint8_t *px; } cel_t;
static int cel_load(const uint8_t *d, uint32_t n, uint32_t off, cel_t *c)
{
    uint32_t rle, lit, row; int x, y;
    if (off + 42 > n) return 0;
    c->off = off; c->w = U16(d + off); c->h = U16(d + off + 2); c->skip = d[off + 8]; c->comp = d[off + 9];
    rle = U32(d + off + 24); lit = U32(d + off + 28); row = U32(d + off + 32);
    if (!(c->px = (uint8_t*)malloc(c->w * c->h + 256))) return 0;
    memset(c->px, c->skip, c->w * c->h);
    if (!c->comp) { if (rle + c->w * c->h > n) return 0; memcpy(c->px, d + rle, c->w * c->h); return 1; }
    if (c->comp != 138 || row + 8u * c->h > n) return 0;
    for (y = 0; y < c->h; y++) {
        uint32_t p = rle + U32(d + row + 4 * y), q = lit + U32(d + row + 4 * c->h + 4 * y); uint8_t *o = c->px + y * c->w;
        for (x = 0; x < c->w;) {
            int k, m, b; if (p >= n) return 0;
            b = d[p++]; k = b & 0x3f;
            if (b & 0x80) { m = k < c->w - x ? k : c->w - x; if (!(b & 0x40)) { if (q >= n) return 0; memset(o + x, d[q++], m); } x += k; if (!k) return 0; }
            else { k = b; m = k < c->w - x ? k : c->w - x; if (q + k > n || !k) return 0; memcpy(o + x, d + q, m); q += k; x += k; }
        }
    }
    return 1;
}
/* 末尾に書き足して、コマの見出しの位置を付け替える */
static void cel_store(uint8_t *d, uint32_t *n, const cel_t *c)
{
    uint8_t *h = d + c->off, *ctl, *lt; uint32_t *row, nc = 0, nl = 0, base; int x, y;
    if (!c->comp) { memcpy(d + U32(h + 24), c->px, c->w * c->h); return; }
    ctl = (uint8_t*)malloc(c->w * c->h * 2 + 64); lt = (uint8_t*)malloc(c->w * c->h + 64); row = (uint32_t*)malloc(c->h * 8);
    for (y = 0; y < c->h; y++) {
        const uint8_t *s = c->px + y * c->w; row[y] = nc; row[c->h + y] = nl;
        for (x = 0; x < c->w;) {
            int k = 1;
            while (x + k < c->w && k < 63 && s[x + k] == s[x]) k++;
            if (s[x] == c->skip) { ctl[nc++] = (uint8_t)(0xc0 | k); x += k; continue; }
            if (k >= 3) { ctl[nc++] = (uint8_t)(0x80 | k); lt[nl++] = s[x]; x += k; continue; }
            for (k = 1; x + k < c->w && k < 63; k++) if (s[x + k] == c->skip || (x + k + 2 < c->w && s[x + k] == s[x + k + 1] && s[x + k] == s[x + k + 2])) break;
            ctl[nc++] = (uint8_t)k; memcpy(lt + nl, s + x, k); nl += k; x += k;
        }
    }
    base = *n = (*n + 3) & ~3u;
    memcpy(d + base, row, c->h * 8); memcpy(d + base + c->h * 8, ctl, nc); memcpy(d + base + c->h * 8 + nc, lt, nl);
    *(uint32_t*)(h + 12) = nc + nl; *(uint32_t*)(h + 16) = nc;
    *(uint32_t*)(h + 24) = base + c->h * 8; *(uint32_t*)(h + 28) = base + c->h * 8 + nc; *(uint32_t*)(h + 32) = base;
    *n = base + c->h * 8 + nc + nl;
    free(ctl); free(lt); free(row);
}
static void erase(cel_t *c, const uint8_t *q)
{
    int x = U16(q), y = U16(q + 2), w = U16(q + 4), h = U16(q + 6), dil = q[8], i, j, t; uint32_t r = 12345; const uint8_t *set = q + 9;
    uint8_t *m = (uint8_t*)calloc(w * h, 1), *k = (uint8_t*)malloc(w * h), *s = (uint8_t*)malloc(w * h);
    for (j = 0; j < h; j++) for (i = 0; i < w; i++) { int v = c->px[(y + j) * c->w + x + i]; s[j * w + i] = (uint8_t)v; m[j * w + i] = set[v >> 3] >> (v & 7) & 1; }
    while (dil--) {
        memcpy(k, m, w * h);
        for (j = 0; j < h; j++) for (i = 0; i < w; i++) if (k[j * w + i]) {
            int a, b; for (b = j - 1; b <= j + 1; b++) for (a = i - 1; a <= i + 1; a++) if (a >= 0 && b >= 0 && a < w && b < h) m[b * w + a] = 1;
        }
    }
    for (j = 0; j < h; j++) for (i = 0; i < w; i++) if (m[j * w + i]) for (t = 0; t < 160; t++) {
        int p = t < 24 ? 6 : t < 64 ? 16 : 40, u = t < 24 ? 4 : t < 64 ? 9 : 20, a, b;
        r = r * 1103515245u + 12345; a = i + (int)((r >> 16 & 0x7fff) % (2 * p + 1)) - p;
        r = r * 1103515245u + 12345; b = j + (int)((r >> 16 & 0x7fff) % (2 * u + 1)) - u;
        if (a >= 0 && b >= 0 && a < w && b < h && !m[b * w + a]) { c->px[(y + j) * c->w + x + i] = s[b * w + a]; break; }
    }
    free(m); free(k); free(s);
}
/* 番号ごとに 1 つ作る。成功したら 1 */
static uint32_t cel_at(const uint8_t *d, uint32_t n, int pic, int l, int k)
{
    uint32_t o;
    if (pic) { if (n < 14 || k >= d[2]) return 0; return U16(d) + (uint32_t)k * U16(d + 4); }
    if (n < 18 || l >= d[2]) return 0;
    o = U16(d) + 2u + (uint32_t)l * d[12]; if (o + 16 > n || k >= d[o + 2]) return 0;
    return U32(d + o + 12) + (uint32_t)k * d[13];
}
static const uint8_t *skip_op(const uint8_t *q)
{
    switch (*q) { case 1: return q + 42; case 2: return q + 10; case 3: return q + 11; default: return q + 12 + (U16(q + 5) + 3) / 4 * U16(q + 7); }
}
static void make_pics(const char *dir)
{
    static const uint8_t vh[26] = {0x80, 0x84, 0, 0, 0x40, 1, 0xc8, 0, 5, 0, 6, 0, 0, 1, 32, 32, 32, 32, 32, 32, 32, 32, 32, 0, 0, 0}, ph[4] = {0x81, 0x81, 0, 0};
    uint32_t l, n; const uint8_t *p = section('V', &l); int c, i, made = 0; char b[MAX_PATH + 40];
    if (!p) return;
    c = U16(p); p += 2;
    for (i = 0; i < c; i++) {
        int num = U16(p), pic = p[2], nc = U16(p + 3), k, j, ok; uint32_t cap; uint8_t *r, *f, *d = NULL; HANDLE h; DWORD g;
        p += 5; f = NULL; ok = 0;
        wsprintfA(b, "%s%d.%s", dir, num, pic ? "P56" : "V56");
        r = GetFileAttributesA(b) == INVALID_FILE_ATTRIBUTES ? from_volume(dir, pic, num, &n) : NULL;     /* ばらのファイルを自分で置いている人のものは触らない */
        if (r) { for (cap = n, j = 0; j < 1; j++) cap += 0x400000; d = (uint8_t*)calloc(cap, 1); if (d) { memcpy(d, r, n); ok = 1; } free(r); }
        for (k = 0; k < nc; k++) {
            int cl = p[0], cc = p[1], w = U16(p + 2), h2 = U16(p + 4), no = p[6]; cel_t t = {0}; uint32_t o = ok ? cel_at(d, n, pic, cl, cc) : 0;
            int good = o && cel_load(d, n, o, &t) && t.w == w && t.h == h2;
            for (p += 7, j = 0; j < no; j++, p = skip_op(p)) if (good) {
                int x = U16(p + (*p == 3 ? 3 : 1)), y = U16(p + (*p == 3 ? 5 : 3)), ww = U16(p + (*p == 3 ? 7 : 5)), hh = U16(p + (*p == 3 ? 9 : 7)), a, q;
                if (x + ww > w || y + hh > h2) continue;
                if (*p == 1) erase(&t, p + 1);
                else if (*p == 2) { for (q = 0; q < hh; q++) memset(t.px + (y + q) * w + x, p[9], ww); }
                else if (*p == 3) {
                    cel_t s = {0}; uint32_t so = cel_at(d, n, pic, p[1], p[2]);
                    if (so && cel_load(d, n, so, &s) && s.w == w && s.h == h2) for (q = 0; q < hh; q++) memcpy(t.px + (y + q) * w + x, s.px + (y + q) * w + x, ww);
                    free(s.px);
                } else {
                    const uint8_t *m = p + 12; int st = (ww + 3) / 4;
                    for (q = 0; q < hh; q++, m += st) for (a = 0; a < ww; a++) { int v = m[a >> 2] >> (a & 3) * 2 & 3; if (v) t.px[(y + q) * w + x + a] = p[8 + v]; }
                }
            }
            if (good && n + t.w * t.h * 3u + 0x1000 < cap) cel_store(d, &n, &t); else if (ok) { dbg("pic %d %d.%d failed\n", num, cl, cc); }
            free(t.px);
        }
        if (ok) {
            wsprintfA(b, "%s\\msg\\%d.%s", g_dir, num, pic ? "P56" : "V56");
            h = CreateFileA(b, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
            if (h != INVALID_HANDLE_VALUE) {
                ok = WriteFile(h, pic ? ph : vh, pic ? 4 : 26, &g, NULL) && WriteFile(h, d, n, &g, NULL) && g == n; CloseHandle(h);
                if (ok) made++; else DeleteFileA(b);
            }
        }
        free(d); (void)f;
    }
    dbg("pics %d / %d\n", made, c);
}
