/* EXE の中の文字列: 状態の「%d of %d」と、Windows のメッセージ箱 */
static const struct { const char *en; const wchar_t *ja; } g_box[] = {
    { "Your computer system is currently set", L"画面の色数が 256 色より多く設定されています。このままでも遊べますが、背景の色がおかしくなったり、表示が遅くなったりすることがあります。\n\nこのまま続けますか？" },
    { "Attempting to run multiple Sierra games!", L"Sierra のゲームが、すでに起動しています！" },
    { "The game has not been saved.", L"ゲームが保存されていません。このまま終了しますか？" },
    { "Can't open configuration file", L"設定ファイルを開けません。\nSetup を実行してください。" },
    { "Your current display driver is not supported", L"お使いのディスプレイドライバーは、このゲームに対応していません。256 色を表示できるドライバーが必要です。" },
    { "Please insert a Betrayal in Antara CD", L"『Betrayal in Antara』の CD を CD-ROM ドライブに入れてください。" },
    { "Insufficient memory;", L"メモリが足りません。" },
    { "Out of Memory", L"メモリが足りません。" },
};
static int (WINAPI *o_box)(HWND, LPCSTR, LPCSTR, UINT) = MessageBoxA;
static int WINAPI h_box(HWND w, LPCSTR t, LPCSTR c, UINT f)
{
    size_t i; wchar_t cap[128];
    dbg("box %s\n", t ? t : "");
    if (t) for (i = 0; i < sizeof g_box / sizeof *g_box; i++) if (!strncmp(t, g_box[i].en, strlen(g_box[i].en))) {
        if (!c || !MultiByteToWideChar(CP_ACP, 0, c, -1, cap, 128)) lstrcpyW(cap, L"Betrayal in Antara");
        return MessageBoxW(w, g_box[i].ja, cap, f);
    }
    return o_box(w, t, c, f);
}
/* レバー錠の手がかり: 文字の範囲が英語 4 行分しかない（上 = 高さ/2 + 文字の高さ/2 - 50, 下 = 高さ - 40）ので、上 = 真ん中ぞろえ, 下 = 板の下端までに広げる */
static void hook_clue(void)
{
    uint8_t *p = find_sig("2B 45 FC 31 DB 83 E8 32 53 89 45 D8 8B 45 FC 03 45 D8 83 C0 0A 89 45 E0"); DWORD old;
    dbg("clue %p\n", p);
    if (!p) return;
    VirtualProtect(p, 24, PAGE_EXECUTE_READWRITE, &old);
    p[0] = 0x8b; p[7] = 0;                                  /* mov eax, [余白]; sub eax, 0 */
    p[12] = 0xb8; *(uint32_t*)(p + 13) = 110; p[17] = 0x90; /* mov eax, 110; nop; add eax, 10 */
    VirtualProtect(p, 24, old, &old); FlushInstructionCache(GetCurrentProcess(), p, 24);
}
/* ムービーの読み込みの速さ（量 × 1000 ÷ 時間）を出す計算。速い PC では時間がほぼ 0 になり、
 * 大きいムービーの途中で割り算があふれてゲームが落ちる（元の不具合）。あふれるときは大きい値で止める */
static uint32_t __cdecl h_muldiv(uint32_t a, uint32_t b, uint32_t c)
{
    uint64_t v = (uint64_t)a * b;
    if (!c || v / c > 0x7fffffff) return 0x7fffffff;
    return (uint32_t)(v / c);
}
static void hook_muldiv(void)
{
    uint8_t *p = find_sig("55 89 E5 8B 45 08 F7 65 0C F7 75 10 C9 C3");
    if (p) put_jmp(p, h_muldiv);
    dbg("muldiv %p\n", p);
}
static void hook_exe(HMODULE exe)
{
    hook_muldiv();
    static const char en[] = "%s: %d of %d", ja[] = "%s: %d/%d"; uint8_t *b = (uint8_t*)exe; void *p; int i; uint32_t k;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew); IMAGE_SECTION_HEADER *s = IMAGE_FIRST_SECTION(nt);
    if ((p = patch_iat(exe, "USER32.dll", "MessageBoxA", h_box)) != NULL) *(void**)&o_box = p;
    hook_clue();
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++, s++) {
        uint8_t *q = b + s->VirtualAddress; uint32_t n = s->SizeOfRawData < s->Misc.VirtualSize ? s->SizeOfRawData : s->Misc.VirtualSize; DWORD old;
        if (s->Characteristics & IMAGE_SCN_CNT_CODE) continue;
        for (k = 0; k + sizeof en <= n; k++) if (q[k] == '%' && !memcmp(q + k, en, sizeof en)) {
            VirtualProtect(q + k, sizeof en, PAGE_READWRITE, &old); memcpy(q + k, ja, sizeof ja); VirtualProtect(q + k, sizeof en, old, &old); return;
        }
    }
}
