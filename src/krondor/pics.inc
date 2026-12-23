/* 画像（BMX / SCX）の中の英字を描き替える: 展開 → 違う画素を書く → 圧縮し直す（'I' 節。元の絵は含まない） */
static uint32_t un_lzw(const uint8_t *s, uint32_t n, uint8_t *o, uint32_t cap)
{
    static uint16_t pre[4096], ln[4096]; static uint8_t ch[4096];
    uint32_t pos = 0, bp = 0, w = 9, cnt = 257, k = 0, i; int old = -1; uint8_t first = 0;
    for (i = 0; i < 256; i++) { pre[i] = 0; ln[i] = 1; ch[i] = (uint8_t)i; }
    while (k < cap && pos + w <= n * 8) {
        uint32_t q = pos >> 3, c = s[q] | (q + 1 < n ? s[q + 1] << 8 : 0) | (q + 2 < n ? s[q + 2] << 16 : 0), l, x;
        c = (c >> (pos & 7)) & ((1u << w) - 1); pos += w; bp += w;
        if (c == 256) { uint32_t m = w * 8; pos += (m - bp % m) % m; bp = 0; w = 9; cnt = 257; old = -1; continue; }
        if (c > cnt || (c == cnt && old < 0)) return 0;
        x = c < cnt ? c : (uint32_t)old; l = ln[x];
        for (i = l; i--; x = pre[x]) { if (k + i < cap) o[k + i] = ch[x]; if (!i) first = ch[x]; }
        k += l;
        if (c == cnt) { if (k < cap) o[k] = first; k++; }
        if (old >= 0 && cnt < 4096) {
            pre[cnt] = (uint16_t)old; ch[cnt] = first; ln[cnt] = (uint16_t)(ln[old] + 1); cnt++;
            if (cnt >= (1u << w) && w < 12) { w++; bp = 0; }
        }
        old = (int)c;
    }
    return k > cap ? cap : k;
}
static uint32_t do_lzw(const uint8_t *s, uint32_t n, uint8_t *o)
{
    uint16_t *kid = (uint16_t*)calloc(4096 * 256, 2); uint32_t pos = 0, bp = 0, w = 9, cnt = 257, enc = 257, i = 0, cur, first = 1;
    if (!kid || !n) { free(kid); return 0; }
#define PUT(v) do { uint32_t v_ = (v), b_; for (b_ = 0; b_ < w; b_++, pos++) { if (!(pos & 7)) o[pos >> 3] = 0; o[pos >> 3] |= (uint8_t)(((v_ >> b_) & 1) << (pos & 7)); } bp += w; } while (0)
    cur = s[i++];
    for (;;) {
        while (i < n && kid[cur * 256 + s[i]]) cur = kid[cur * 256 + s[i++]];
        PUT(cur);
        if (!first && cnt < 4096) { cnt++; if (cnt >= (1u << w) && w < 12) { w++; bp = 0; } }     /* 読む側の表の大きさに合わせる */
        first = 0;
        if (i >= n) break;
        if (enc < 4096) kid[cur * 256 + s[i]] = (uint16_t)enc++;
        cur = s[i++];
        if (cnt >= 4096) {
            uint32_t m = w * 8, e; PUT(256); e = (m - bp % m) % m; while (e--) { if (!(pos & 7)) o[pos >> 3] = 0; pos++; }
            memset(kid, 0, 4096 * 256 * 2); bp = 0; w = 9; cnt = enc = 257; first = 1;
        }
    }
    free(kid); return (pos + 7) >> 3;
}
static uint32_t un_lzss(const uint8_t *s, uint32_t n, uint8_t *o, uint32_t cap)
{
    uint32_t p = 0, k = 0, m = 0, q, l; uint8_t c = 0;
    while (k < cap && p < n) {
        if (!m) { c = s[p++]; m = 1; }
        if (c & m) { if (p >= n) break; o[k++] = s[p++]; }
        else { if (p + 3 > n) break; q = *(const uint16_t*)(s + p); l = s[p + 2] + 5; p += 3; while (l-- && k < cap) { o[k] = q < k ? o[q] : 0; k++; q++; } }
        m = (m << 1) & 255;
    }
    return k;
}
static uint32_t un_rle(const uint8_t *s, uint32_t n, uint8_t *o, uint32_t cap)
{
    uint32_t p = 0, k = 0, c;
    while (k < cap && p < n) {
        c = s[p] & 0x7f;
        if (s[p++] & 0x80) { if (p >= n) break; while (c-- && k < cap) o[k++] = s[p]; p++; }
        else while (c-- && k < cap && p < n) o[k++] = s[p++];
    }
    return k;
}
static uint32_t do_rle(const uint8_t *s, uint32_t n, uint8_t *o)
{
    uint32_t i = 0, k = 0, j, l;
    while (i < n) {
        for (j = i + 1; j < n && j - i < 127 && s[j] == s[i]; j++) ;
        if (j - i >= 3 || j == n) { o[k++] = (uint8_t)(0x80 | (j - i)); o[k++] = s[i]; i = j; continue; }
        for (j = i; j < n && j - i < 127 && !(j + 2 < n && s[j] == s[j + 1] && s[j] == s[j + 2]); j++) ;
        l = j - i; o[k++] = (uint8_t)l; memcpy(o + k, s + i, l); k += l; i = j;
    }
    o[k++] = 0;
    return k;
}
/* 1 コマに違いを書く。戻り: 次の位置 */
static const uint8_t *put_pix(const uint8_t *p, uint8_t *a, uint32_t n)
{
    uint32_t c = *(const uint32_t*)p, o = 0; p += 4;
    while (c--) { uint32_t k = p[2]; o += *(const uint16_t*)p; p += 3; if (o + k <= n) memcpy(a + o, p, k); o += k; p += k; }
    return p;
}
static const uint8_t *isec_for(const char *name)
{
    int i;
    for (i = 0; i < g_nisec; i++) if (!_stricmp(name, (const char*)g_isec[i])) return g_isec[i];
    return NULL;
}
#define ISEC_CAP 0x40000
static uint32_t apply_isec(const uint8_t *x, const uint8_t *b, uint32_t n, uint8_t *dst)
{
    uint32_t cnt, size, h, o = 0; uint8_t *d, *e = NULL, *a = NULL; const uint8_t *p = x + 26, *end;
    if (*(const uint32_t*)(x + 16) != n || *(const uint32_t*)(x + 20) != crc32(b, n)) return 0;
    cnt = *(const uint16_t*)(x + 24);
    if (*(const uint16_t*)b != 0x1066) {        /* SCX */
        h = b[0] == 0xb6 && b[1] == 0x27 ? 7 : 5; size = *(const uint32_t*)(b + h - 4);
        if (size > 0x20000 || !(d = (uint8_t*)malloc(size))) return 0;
        if (un_lzw(b + h, n - h, d, size) == size) { put_pix(p + 2, d, size); memcpy(dst, b, h); o = h + do_lzw(d, size, dst + h); }
        free(d); return o;
    }
    {
        uint32_t comp = b[2], nf = *(const uint16_t*)(b + 4), i, q = 0, k = 0, z; size = *(const uint32_t*)(b + 8); h = 12 + 8 * nf;
        if (size > 0x20000 || h + 5 > n) return 0;
        d = (uint8_t*)malloc(size); e = (uint8_t*)malloc(size * 2 + 0x20000); a = (uint8_t*)malloc(0x20000);
        if (!d || !e || !a) goto out;
        i = comp == 0 ? un_lzw(b + h + 5, n - h - 5, d, size) : comp == 1 ? un_lzss(b + h, n - h, d, size) : un_rle(b + h, n - h, d, size);
        if (i != size) goto out;
        memcpy(dst, b, h); end = p;
        for (i = 0; i < nf; i++) {
            uint16_t *f = (uint16_t*)(dst + 12 + 8 * i); uint32_t sz = f[0], wh = (uint32_t)f[2] * f[3];
            if (q + sz > size) goto out;
            if (cnt && *(const uint16_t*)end == (i | 0x8000)) {      /* 寸法を変えて描き直すコマ */
                f[2] = *(const uint16_t*)(end + 2); f[3] = *(const uint16_t*)(end + 4); z = (uint32_t)f[2] * f[3]; f[0] = (uint16_t)z;
                memset(e + k, 0, z); end = put_pix(end + 6, e + k, z); cnt--; k += z;
            } else if (cnt && *(const uint16_t*)end == i && wh < 0x10000) {
                if (f[1] & 0x80) { memset(a, 0, wh); un_rle(d + q, sz, a, wh); end = put_pix(end + 2, a, wh); z = do_rle(a, wh, e + k); while (z & 7) e[k + z++] = 0; f[0] = (uint16_t)z; }
                else { memcpy(e + k, d + q, sz); end = put_pix(end + 2, e + k, sz); z = sz; }
                cnt--; k += z;
            } else { memcpy(e + k, d + q, sz); k += sz; }
            q += sz;
        }
        z = do_lzw(e, k, dst + h + 5);
        *(uint16_t*)(dst + 2) = 0; *(uint16_t*)(dst + 6) = (uint16_t)z; *(uint32_t*)(dst + 8) = k; dst[h] = 2; *(uint32_t*)(dst + h + 1) = k;
        o = h + 5 + z;
    }
out:
    free(d); free(e); free(a); return o;
}
