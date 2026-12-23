/*
 * テスト用（build.bat test のときだけ組み込む）: 画面の絵を BMP に書き出し、入力をゲームの窓に送る。環境変数 BIA_TEST=1 のときだけ動く。
 * 共有メモリ "BIA_TESTIO": magic, req, ack, frame, path[260], ereq, eack, ev[4], mx, my
 * ウィンドウには固有の題名「BIAJP-TEST <pid>」を付け、前面に出さない。マウスの実物は動かさない（GetCursorPos だけ差し替える）
 */
#include <windows.h>
#pragma comment(lib, "advapi32.lib")
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint32_t magic; volatile int32_t req, ack, frame; char path[260]; volatile int32_t ereq, eack; int32_t ev[4]; volatile int32_t mx, my; } shm_t;
void *patch_iat(HMODULE m, const char *dll, const char *fn, void *hook);
void dbg(const char *fmt, ...);
static shm_t *g_shm; static HWND g_wnd;
static const uint32_t *g_px; static int g_pitch;
static void save(const uint32_t *px, int pitch)
{
    BITMAPFILEHEADER fh = {0}; BITMAPINFOHEADER ih = {0}; FILE *o = fopen(g_shm->path, "wb"); int y;
    if (!o) return;
    fh.bfType = 0x4d42; fh.bfOffBits = sizeof fh + sizeof ih; fh.bfSize = fh.bfOffBits + 640 * 480 * 4;
    ih.biSize = sizeof ih; ih.biWidth = 640; ih.biHeight = -480; ih.biPlanes = 1; ih.biBitCount = 32;
    fwrite(&fh, sizeof fh, 1, o); fwrite(&ih, sizeof ih, 1, o);
    for (y = 0; y < 480; y++) fwrite(px + y * pitch, 4, 640, o);
    fclose(o);
}
void testio_frame(const uint32_t *px, int pitch)
{
    if (!g_shm) return;
    g_px = px; g_pitch = pitch; g_shm->frame++;
}
static HWND (WINAPI *o_cw)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
static HWND WINAPI h_cw(DWORD ex, LPCSTR cls, LPCSTR t, DWORD st, int x, int y, int w, int h, HWND p, HMENU m, HINSTANCE i, LPVOID l)
{
    char b[200]; HWND r; int sci = (uintptr_t)cls > 0xffff && !strcmp(cls, "SciWin");
    dbg("window %s %s %x %d,%d %dx%d\n", (uintptr_t)cls > 0xffff ? cls : "#", t ? t : "", st, x, y, w, h);
    if (sci) { wsprintfA(b, "BIAJP-TEST %u | %s", GetCurrentProcessId(), t ? t : ""); t = b; ex |= WS_EX_NOACTIVATE; ex &= ~WS_EX_TOPMOST; st &= ~WS_VISIBLE; st &= ~WS_MAXIMIZE; }
    r = o_cw(ex, cls, t, st, x, y, w, h, p, m, i, l);
    if (sci) { g_wnd = r; ShowWindow(r, SW_SHOWNOACTIVATE); SetWindowPos(r, HWND_BOTTOM, -9000, 0, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);   /* 画面の外に置く */ }
    return r;
}
static BOOL (WINAPI *o_sw)(HWND, int);
static BOOL WINAPI h_sw(HWND h, int c) { if (c == SW_SHOW || c == SW_SHOWNORMAL || c == SW_SHOWMAXIMIZED || c == SW_RESTORE) c = SW_SHOWNOACTIVATE; return o_sw(h, c); }
static HWND WINAPI h_none(HWND h) { return h; }
static BOOL WINAPI h_true(HWND h) { (void)h; return TRUE; }
static HWND WINAPI h_focus(void) { return g_wnd; }
static BOOL WINAPI h_scp(int x, int y) { (void)x; (void)y; return TRUE; }
static BOOL WINAPI h_clip(const RECT *r) { (void)r; return TRUE; }
static BOOL WINAPI h_swp(HWND h, HWND a, int x, int y, int w, int t, UINT f) { (void)a; return SetWindowPos(h, HWND_BOTTOM, x, y, w, t, f | SWP_NOACTIVATE); }
/* ゲームの座標（640x480）→ 窓の座標（ゲームは窓いっぱいの絵として割り戻す） */
static void tow(int gx, int gy, POINT *p)
{
    RECT r; int w, h, dw, dh; GetClientRect(g_wnd, &r); w = r.right; h = r.bottom;
    if (w * 3 > h * 4) { dh = h; dw = h * 4 / 3; } else { dw = w; dh = w * 3 / 4; }
    p->x = (w - dw) / 2 + (gx * dw + dw / 2) / 640; p->y = (h - dh) / 2 + (gy * dh + dh / 2) / 480;
}
static BOOL WINAPI h_gcp(LPPOINT p) { if (!g_wnd) return GetCursorPos(p); tow(g_shm->mx, g_shm->my, p); return TRUE; }
/* 地図の引き金の番号を処理する関数（この版だけの番地。試験用）を窓のスレッドで呼ぶ: 31000〜 部屋, 20000〜 戦闘, 9501〜 本・錠, 40000〜 会話, 47001〜 宝, 56000〜 出来事, 11510〜 章 */
static WNDPROC g_owp;
static LRESULT CALLBACK twp(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_APP + 77) {
        static uint8_t obj[64]; void *o = obj; uint32_t id = (uint32_t)w; void *f = (void*)0x457885;
        if (*(uint8_t*)f == 0x83 && w < 65536) { dbg("trig %u\n", id); __asm { mov ecx, o
            push id
            call f } }
        return 0;
    }
    if (m == WM_CLOSE || m == WM_DESTROY || m == WM_SYSCOMMAND || m == WM_ACTIVATEAPP || m == WM_KEYDOWN || m == WM_LBUTTONDOWN) dbg("%u msg %x %x %x\n", GetTickCount(), m, w, l);
    return CallWindowProcA(g_owp, h, m, w, l);
}
static LONG CALLBACK veh(EXCEPTION_POINTERS *e) { DWORD c = e->ExceptionRecord->ExceptionCode; if (c >= 0xc0000000 && c < 0xd0000000) dbg("exc %x at %p\n", c, e->ExceptionRecord->ExceptionAddress); return 0; }
static DWORD WINAPI th(LPVOID q)
{
    (void)q;
    for (;;) {
        Sleep(10);
        if (g_wnd && !g_owp) g_owp = (WNDPROC)SetWindowLongA(g_wnd, GWL_WNDPROC, (LONG)twp);
        if (g_shm->req != g_shm->ack && g_px) { int r = g_shm->req; save(g_px, g_pitch); g_shm->ack = r; }
        if (g_shm->ereq != g_shm->eack && g_wnd) {
            int t = g_shm->ev[0], a = g_shm->ev[1], b = g_shm->ev[2]; POINT p;
            if (t == 1) PostMessageA(g_wnd, a >> 16 ? WM_CHAR : WM_KEYDOWN, a & 0xffff, b << 16 | 1);
            if (t == 2) PostMessageA(g_wnd, WM_KEYUP, a, b << 16 | 0xc0000001);
            if (t == 9) { if (!g_owp) g_owp = (WNDPROC)SetWindowLongA(g_wnd, GWL_WNDPROC, (LONG)twp); PostMessageA(g_wnd, WM_APP + 77, a, 0); }
            else if (t >= 3) {
                g_shm->mx = a; g_shm->my = b; tow(a, b, &p);
                PostMessageA(g_wnd, t == 3 ? WM_MOUSEMOVE : t == 4 ? WM_LBUTTONDOWN : t == 5 ? WM_LBUTTONUP : t == 6 ? WM_RBUTTONDOWN : t == 7 ? WM_RBUTTONUP : WM_LBUTTONDBLCLK,
                    t == 4 || t == 8 ? MK_LBUTTON : t == 6 ? MK_RBUTTON : 0, MAKELPARAM(p.x, p.y));
            }
            g_shm->eack = g_shm->ereq;
        }
    }
}
/* Steam の初回起動が書くレジストリ（ゲームの場所）がなくても動くように、試験のときだけ実行ファイルの場所を返す */
static LONG WINAPI h_rop(HKEY k, LPCSTR n, DWORD o, REGSAM s, PHKEY r)
{ if (n && strstr(n, "Betrayal in Antara")) { *r = (HKEY)(uintptr_t)0xb1a; return 0; } return RegOpenKeyExA(k, n, o, s, r); }
static LONG WINAPI h_rqv(HKEY k, LPCSTR n, LPDWORD z, LPDWORD t, LPBYTE d, LPDWORD c)
{
    char b[MAX_PATH], *q; DWORD l;
    if (k != (HKEY)(uintptr_t)0xb1a) return RegQueryValueExA(k, n, z, t, d, c);
    GetModuleFileNameA(NULL, b, MAX_PATH); q = strrchr(b, '\\'); q[1] = 0; l = (DWORD)strlen(b) + 1;
    if (t) *t = REG_SZ;
    if (d) { if (*c < l) { *c = l; return ERROR_MORE_DATA; } memcpy(d, b, l); }
    *c = l; return 0;
}
static LONG WINAPI h_rcl(HKEY k) { return k == (HKEY)(uintptr_t)0xb1a ? 0 : RegCloseKey(k); }
void testio_init(void)
{
    char v[8]; HANDLE h; HMODULE e = GetModuleHandleA(NULL);
    if (!GetEnvironmentVariableA("BIA_TEST", v, sizeof v) || v[0] != '1') return;
    AddVectoredExceptionHandler(1, veh);
    h = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 4096, "BIA_TESTIO");
    if (!h || !(g_shm = (shm_t*)MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(shm_t)))) return;
    memset(g_shm, 0, sizeof *g_shm); g_shm->mx = 320; g_shm->my = 240; g_shm->magic = 0x54534554;
    *(void**)&o_cw = patch_iat(e, "USER32.dll", "CreateWindowExA", h_cw);
    *(void**)&o_sw = patch_iat(e, "USER32.dll", "ShowWindow", h_sw);
    patch_iat(e, "USER32.dll", "GetCursorPos", h_gcp);
    patch_iat(e, "USER32.dll", "SetCursorPos", h_scp); patch_iat(e, "USER32.dll", "ClipCursor", h_clip);
    patch_iat(e, "USER32.dll", "SetFocus", h_none); patch_iat(e, "USER32.dll", "SetForegroundWindow", h_true); patch_iat(e, "USER32.dll", "BringWindowToTop", h_true);
    patch_iat(e, "USER32.dll", "GetFocus", h_focus); patch_iat(e, "USER32.dll", "GetActiveWindow", h_focus); patch_iat(e, "USER32.dll", "GetForegroundWindow", h_focus);
    patch_iat(e, "USER32.dll", "SetWindowPos", h_swp);
    patch_iat(e, "USER32.dll", "SetCapture", h_none);
    patch_iat(e, "ADVAPI32.dll", "RegOpenKeyExA", h_rop); patch_iat(e, "ADVAPI32.dll", "RegQueryValueExA", h_rqv); patch_iat(e, "ADVAPI32.dll", "RegCloseKey", h_rcl);
    patch_iat(GetModuleHandleA("GAMESYSR.DLL"), "ADVAPI32.dll", "RegOpenKeyExA", h_rop); patch_iat(GetModuleHandleA("GAMESYSR.DLL"), "ADVAPI32.dll", "RegQueryValueExA", h_rqv); patch_iat(GetModuleHandleA("GAMESYSR.DLL"), "ADVAPI32.dll", "RegCloseKey", h_rcl);
    CreateThread(NULL, 0, th, NULL, 0, NULL);
}
