/*
 * FrameLab Detect: a tiny Windows program that reads the processor, graphics card, RAM and screen resolution
 * and hands them to the FrameLab page that is waiting for them. Nothing to click: it scans, sends, shows the
 * result and closes by itself.
 *
 * How the values reach the page:
 *  - The site names the download FrameLab-Detect-<locale>-<tool>-<code>.exe, where <code> is a random one-time
 *    code the page created (16 characters a-z, 2-7). The program sends the values to
 *    https://framelab-fps.com/api/detect/<code>; the page asks the same address for them and fills them in.
 *    The server keeps them in memory only, for a few minutes, and forgets them once the page has read them.
 *  - Without a code (file renamed, or no internet), it opens the site in the browser with the values in the
 *    address fragment (#...), which browsers never send to the server.
 *
 * Only model names and sizes are read: no serial numbers, MAC addresses, user or computer names, installed
 * software. Nothing is written to disk or the registry.
 *
 * The window is FrameLab's own (since 1.3.0): graphite page, gold accents and four spec tiles, like the site. Buttons
 * stay real Windows controls (keyboard, screen readers), only drawn in these colours; the title bar turns dark where
 * Windows allows it. If the window cannot be created, a plain message box shows the result instead.
 *
 * Statistics: the window has a "Send anonymous hardware statistics" checkbox, ticked by default since 1.4.0
 * (STATS_DEFAULT_ON). While it stays ticked, the same values are sent once more, without the code, to
 * <site>/api/detect-stats when the window closes, also when it closes by itself. Unticking it sends nothing.
 * Touching the checkbox stops the countdown, so there is time to decide.
 *
 * --print      writes the fallback address to standard output instead (testing, support)
 * --site URL   talks to another FrameLab address, e.g. a local development server
 */

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <dxgi.h>
#include <winhttp.h>
#include <wchar.h>

#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif

#define DEFAULT_SITE L"https://framelab-fps.com"
#define MAX_GPUS 3
#define CODE_LEN 16
#define CLOSE_AFTER_MS 8000
#define STATS_DEFAULT_ON 1 /* ticked by default since 1.4.0; the user can untick it before the window closes */
#define USER_AGENT L"FrameLab-Detect/1.4"

typedef enum { L_EN, L_UK, L_DE, L_RU } Lang;

typedef struct {
    const wchar_t *title, *scanning, *sending, *done, *doneBrowser, *failed, *cpu, *gpu, *ram, *res, *unknown,
        *closing, *footer, *privacy, *stats, *close;
} Text;

static const Text TEXT[] = {
    [L_EN] = {
        L"FrameLab Detect", L"Scanning your PC…", L"Sending to FrameLab…",
        L"Done! Your results are on the FrameLab page.", L"Done! FrameLab opened in your browser with your PC.",
        L"Could not reach FrameLab. Please check your internet connection and run the program again.",
        L"Processor", L"Graphics card", L"RAM", L"Screen", L"not detected",
        L"This window closes in %d s.",
        L"Only model names and sizes are sent, no personal data. Nothing is installed or stored.",
        L"Privacy policy",
        L"Send anonymous hardware statistics",
        L"Close",
    },
    [L_UK] = {
        L"FrameLab Detect", L"Скануємо ваш ПК…", L"Передаємо на FrameLab…",
        L"Готово! Результат уже на сторінці FrameLab.", L"Готово! FrameLab відкрито у браузері з вашим ПК.",
        L"Не вдалося з'єднатися з FrameLab. Перевірте інтернет і запустіть програму ще раз.",
        L"Процесор", L"Відеокарта", L"Оперативна пам'ять", L"Екран", L"не визначено",
        L"Вікно закриється через %d с.",
        L"Передаються лише назви моделей і обсяги, без особистих даних. Нічого не встановлюється й не зберігається.",
        L"Політика конфіденційності",
        L"Надсилати анонімну статистику заліза",
        L"Закрити",
    },
    [L_DE] = {
        L"FrameLab Detect", L"Ihr PC wird gescannt…", L"Wird an FrameLab gesendet…",
        L"Fertig! Das Ergebnis steht auf der FrameLab-Seite.", L"Fertig! FrameLab wurde mit Ihrem PC im Browser geöffnet.",
        L"FrameLab ist nicht erreichbar. Bitte prüfen Sie die Internetverbindung und starten Sie das Programm erneut.",
        L"Prozessor", L"Grafikkarte", L"Arbeitsspeicher", L"Bildschirm", L"nicht erkannt",
        L"Dieses Fenster schließt sich in %d s.",
        L"Gesendet werden nur Modellnamen und Größen, keine persönlichen Daten. Nichts wird installiert oder gespeichert.",
        L"Datenschutzerklärung",
        L"Anonyme Hardware-Statistik senden",
        L"Schließen",
    },
    [L_RU] = {
        L"FrameLab Detect", L"Сканируем ваш ПК…", L"Передаём на FrameLab…",
        L"Готово! Результат уже на странице FrameLab.", L"Готово! FrameLab открыт в браузере с вашим ПК.",
        L"Не удалось связаться с FrameLab. Проверьте интернет и запустите программу ещё раз.",
        L"Процессор", L"Видеокарта", L"Оперативная память", L"Экран", L"не определено",
        L"Окно закроется через %d с.",
        L"Передаются только названия моделей и объёмы, без личных данных. Ничего не устанавливается и не сохраняется.",
        L"Политика конфиденциальности",
        L"Отправлять анонимную статистику железа",
        L"Закрыть",
    },
};

static const wchar_t *LOCALE_CODE[] = { [L_EN] = L"en", [L_UK] = L"uk", [L_DE] = L"de", [L_RU] = L"ru" };

typedef struct {
    wchar_t cpu[128];
    wchar_t gpu[MAX_GPUS][128];
    int gpuVramMB[MAX_GPUS];
    int gpuCount;
    int ramGB;
    int width, height;
} Specs;

/* ---------- detection ---------- */

static void trim(wchar_t *s) {
    wchar_t *p = s;
    while (*p == L' ' || *p == L'\t') p++;
    if (p != s) memmove(s, p, (wcslen(p) + 1) * sizeof(wchar_t));
    size_t n = wcslen(s);
    while (n > 0 && (s[n - 1] == L' ' || s[n - 1] == L'\t' || s[n - 1] == L'\0')) s[--n] = L'\0';
    /* Collapse runs of spaces (older Intel names pad with them). */
    wchar_t *r = s, *w = s;
    for (; *r; r++) if (!(*r == L' ' && w > s && w[-1] == L' ')) *w++ = *r;
    *w = L'\0';
}

static void detectCpu(Specs *s) {
    DWORD size = sizeof(s->cpu);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString",
                     RRF_RT_REG_SZ, NULL, s->cpu, &size) != ERROR_SUCCESS)
        s->cpu[0] = L'\0';
    trim(s->cpu);
}

/* Real graphics adapters, the one with the most dedicated memory first (the discrete card in gaming laptops). */
static void detectGpus(Specs *s) {
    IDXGIFactory1 *factory = NULL;
    SIZE_T mem[MAX_GPUS] = { 0 };
    if (SUCCEEDED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&factory))) {
        IDXGIAdapter1 *adapter = NULL;
        for (UINT i = 0; IDXGIFactory1_EnumAdapters1(factory, i, &adapter) != DXGI_ERROR_NOT_FOUND; i++) {
            DXGI_ADAPTER_DESC1 d;
            if (SUCCEEDED(IDXGIAdapter1_GetDesc1(adapter, &d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) &&
                d.VendorId != 0x1414 /* Microsoft Basic Render Driver */) {
                int dup = 0;
                for (int k = 0; k < s->gpuCount; k++) if (wcscmp(s->gpu[k], d.Description) == 0) dup = 1;
                if (!dup) {
                    /* Insert sorted by dedicated memory, keeping at most MAX_GPUS. */
                    int pos = s->gpuCount;
                    while (pos > 0 && mem[pos - 1] < d.DedicatedVideoMemory) pos--;
                    if (pos < MAX_GPUS) {
                        int last = s->gpuCount < MAX_GPUS ? s->gpuCount : MAX_GPUS - 1;
                        for (int k = last; k > pos; k--) {
                            mem[k] = mem[k - 1];
                            s->gpuVramMB[k] = s->gpuVramMB[k - 1];
                            wcscpy(s->gpu[k], s->gpu[k - 1]);
                        }
                        mem[pos] = d.DedicatedVideoMemory;
                        s->gpuVramMB[pos] = (int)(d.DedicatedVideoMemory >> 20);
                        lstrcpynW(s->gpu[pos], d.Description, 128);
                        trim(s->gpu[pos]);
                        if (s->gpuCount < MAX_GPUS) s->gpuCount++;
                    }
                }
            }
            IDXGIAdapter1_Release(adapter);
        }
        IDXGIFactory1_Release(factory);
    }
    if (s->gpuCount == 0) {
        /* Fallback without DXGI: the display device the desktop runs on. */
        DISPLAY_DEVICEW dd = { .cb = sizeof(dd) };
        for (DWORD i = 0; EnumDisplayDevicesW(NULL, i, &dd, 0); i++) {
            if (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) {
                lstrcpynW(s->gpu[0], dd.DeviceString, 128);
                trim(s->gpu[0]);
                s->gpuCount = 1;
                break;
            }
        }
    }
}

static void detectRam(Specs *s) {
    ULONGLONG kb = 0;
    /* Installed memory (what the user bought), not the slightly smaller amount Windows can use. */
    if (GetPhysicallyInstalledSystemMemory(&kb) && kb > 0) {
        s->ramGB = (int)((kb + 512 * 1024) / (1024 * 1024));
        return;
    }
    MEMORYSTATUSEX m = { .dwLength = sizeof(m) };
    if (GlobalMemoryStatusEx(&m)) s->ramGB = (int)((m.ullTotalPhys + (512ull << 20)) >> 30);
}

static void detectResolution(Specs *s) {
    DEVMODEW dm = { .dmSize = sizeof(dm) };
    /* The display mode of the primary monitor, independent of Windows scaling. */
    if (EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &dm)) {
        s->width = (int)dm.dmPelsWidth;
        s->height = (int)dm.dmPelsHeight;
    }
}

/* ---------- what the site asked for, from the file name ---------- */

typedef struct {
    Lang lang;
    const wchar_t *path;  /* tool to open in the browser fallback */
    wchar_t code[CODE_LEN + 1];
    wchar_t site[256];
    BOOL print;
} Request;

static Lang langFromSystem(void) {
    switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
    case LANG_UKRAINIAN: return L_UK;
    case LANG_GERMAN: return L_DE;
    case LANG_RUSSIAN: return L_RU;
    default: return L_EN;
    }
}

static BOOL isCode(const wchar_t *t) {
    if (wcslen(t) != CODE_LEN) return FALSE;
    for (; *t; t++) if (!((*t >= L'a' && *t <= L'z') || (*t >= L'2' && *t <= L'7'))) return FALSE;
    return TRUE;
}

static void readRequest(Request *r, PWSTR args) {
    wchar_t self[MAX_PATH];
    r->lang = langFromSystem();
    r->path = L"/fps-calculator";
    r->code[0] = L'\0';
    wcscpy(r->site, DEFAULT_SITE);
    r->print = args && wcsstr(args, L"--print") != NULL;
    const wchar_t *site = args ? wcsstr(args, L"--site ") : NULL;
    if (site) {
        site += 7;
        size_t n = wcscspn(site, L" ");
        if (n > 0 && n < ARRAYSIZE(r->site)) {
            wcsncpy(r->site, site, n);
            r->site[n] = L'\0';
            while (n > 0 && r->site[n - 1] == L'/') r->site[--n] = L'\0';
        }
    }

    if (!GetModuleFileNameW(NULL, self, MAX_PATH)) return;
    wchar_t *name = wcsrchr(self, L'\\');
    name = name ? name + 1 : self;
    CharLowerW(name);
    /* Tokens are separated by '-', '_', ' ', '.', '(' or ')'; browsers may add " (1)". */
    wchar_t *end = name + wcslen(name);
    for (wchar_t *p = name; p < end; p++) if (wcschr(L"-_ .()", *p)) *p = L'\0';
    for (wchar_t *t = name; t < end; t += wcslen(t) + 1) {
        if (!*t) continue;
        if (!wcscmp(t, L"uk")) r->lang = L_UK;
        else if (!wcscmp(t, L"en")) r->lang = L_EN;
        else if (!wcscmp(t, L"de")) r->lang = L_DE;
        else if (!wcscmp(t, L"ru")) r->lang = L_RU;
        else if (!wcscmp(t, L"fps")) r->path = L"/fps-calculator";
        else if (!wcscmp(t, L"run")) r->path = L"/what-can-i-run";
        else if (!wcscmp(t, L"psu")) r->path = L"/psu-calculator";
        else if (isCode(t)) wcscpy(r->code, t);
    }
}

/* ---------- the values as "fl-pc&v=1&cpu=…" (address fragment and request body alike) ---------- */

typedef struct { wchar_t buf[2048]; size_t len; } Buf;

static void put(Buf *u, const wchar_t *s) {
    while (*s && u->len + 1 < ARRAYSIZE(u->buf)) u->buf[u->len++] = *s++;
    u->buf[u->len] = L'\0';
}

/* Percent-encodes UTF-8, keeping only unreserved characters as they are. */
static void putEncoded(Buf *u, const wchar_t *s) {
    char utf8[512];
    int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, utf8, sizeof(utf8), NULL, NULL);
    static const wchar_t HEX[] = L"0123456789ABCDEF";
    for (int i = 0; i < n - 1; i++) {
        unsigned char c = (unsigned char)utf8[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
            c == '_' || c == '~') {
            wchar_t one[2] = { (wchar_t)c, 0 };
            put(u, one);
        } else {
            wchar_t three[4] = { L'%', HEX[c >> 4], HEX[c & 15], 0 };
            put(u, three);
        }
    }
}

static void putSpecs(Buf *u, const Specs *s) {
    wchar_t num[32];
    put(u, L"fl-pc&v=1");
    if (s->cpu[0]) { put(u, L"&cpu="); putEncoded(u, s->cpu); }
    for (int i = 0; i < s->gpuCount; i++) {
        put(u, L"&gpu=");
        putEncoded(u, s->gpu[i]);
        /* Dedicated video memory in MB, same order: tells apart variants such as Arc A770 8GB / 16GB. */
        swprintf(num, 32, L"&vram=%d", s->gpuVramMB[i]);
        put(u, num);
    }
    if (s->ramGB > 0) { swprintf(num, 32, L"&ram=%d", s->ramGB); put(u, num); }
    if (s->width > 0 && s->height > 0) { swprintf(num, 32, L"&res=%dx%d", s->width, s->height); put(u, num); }
}

static void browserUrl(Buf *u, const Specs *s, const Request *r) {
    u->len = 0;
    put(u, r->site);
    put(u, L"/");
    put(u, LOCALE_CODE[r->lang]);
    put(u, r->path);
    put(u, L"#");
    putSpecs(u, s);
}

/* ---------- sending to the waiting page ---------- */

/* POST <site><path> with a form-encoded body; TRUE on a 2xx answer. */
static BOOL postTo(const Request *r, const wchar_t *path, const wchar_t *body) {
    wchar_t host[256] = L"";
    URL_COMPONENTS uc = { .dwStructSize = sizeof(uc), .lpszHostName = host, .dwHostNameLength = ARRAYSIZE(host) };
    if (!WinHttpCrackUrl(r->site, 0, 0, &uc)) return FALSE;
    BOOL secure = uc.nScheme == INTERNET_SCHEME_HTTPS;

    char data[2048];
    int len = WideCharToMultiByte(CP_UTF8, 0, body, -1, data, sizeof(data), NULL, NULL) - 1;
    if (len <= 0) return FALSE;

    BOOL ok = FALSE;
    HINTERNET session = WinHttpOpen(USER_AGENT, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) /* before Windows 8.1 */
        session = WinHttpOpen(USER_AGENT, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return FALSE;
    WinHttpSetTimeouts(session, 5000, 8000, 8000, 8000);
    HINTERNET connect = WinHttpConnect(session, host, uc.nPort, 0);
    HINTERNET req = connect ? WinHttpOpenRequest(connect, L"POST", path, NULL, WINHTTP_NO_REFERER,
                                                 WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0)
                            : NULL;
    if (req && WinHttpSendRequest(req, L"Content-Type: application/x-www-form-urlencoded\r\n", (DWORD)-1L, data,
                                  (DWORD)len, (DWORD)len, 0) &&
        WinHttpReceiveResponse(req, NULL)) {
        DWORD status = 0, size = sizeof(status);
        if (WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                &status, &size, WINHTTP_NO_HEADER_INDEX))
            ok = status >= 200 && status < 300;
    }
    if (req) WinHttpCloseHandle(req);
    if (connect) WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return ok;
}

/* POST <site>/api/detect/<code>: the waiting page. */
static BOOL postToSite(const Request *r, const wchar_t *body) {
    wchar_t path[64];
    swprintf(path, ARRAYSIZE(path), L"/api/detect/%ls", r->code);
    return postTo(r, path, body);
}

static BOOL postWithRetry(const Request *r, const wchar_t *body) {
    for (int attempt = 0; attempt < 3; attempt++) {
        if (postToSite(r, body)) return TRUE;
        Sleep(1000u << attempt);
    }
    return FALSE;
}

/* ---------- window: FrameLab's own dark window (graphite, gold, spec tiles), updated by a worker thread ---------- */

#define ID_STATS 101
#define ID_CLOSE 102
#define ID_PRIVACY 103
#define WM_APP_UPDATE (WM_APP + 1)
#define TIMER_TICK 1

/* FrameLab colours (site redesign 2026-12) */
#define C_PAGE RGB(12, 13, 16)
#define C_TILE RGB(22, 24, 29)
#define C_TILE_LINE RGB(34, 37, 44)
#define C_TEXT RGB(242, 242, 238)
#define C_SOFT RGB(199, 202, 208)
#define C_MUTED RGB(154, 159, 168)
#define C_GOLD RGB(232, 185, 49)
#define C_GOLD_HOT RGB(240, 199, 84)
#define C_INK RGB(12, 13, 16)
#define C_TRACK RGB(34, 37, 44)
#define C_BOX RGB(91, 96, 107)
#define C_ERROR RGB(255, 138, 122)

typedef enum { S_SCANNING, S_SENDING, S_DONE, S_FAILED } State;

typedef struct {
    Request req;
    const Text *t;
    Specs specs;
    HWND hwnd, stats, closeBtn, privacy;
    HICON icon, iconSmall, logo;
    HFONT fBrand, fHeading, fLabel, fValue, fBody, fButton;
    int dpi;
    volatile LONG state;
    volatile LONG haveSpecs;
    volatile LONG finishedAt; /* tick count when the work ended, 0 while running */
    volatile LONG holdOpen;   /* the user touched the statistics checkbox: no automatic closing */
    BOOL statsChecked;        /* read when the window closes */
    const wchar_t *heading;
    int marquee;              /* moving part of the progress bar while scanning, 0..1000 */
    int height;               /* client height for the current layout */
    RECT rHeading, rBar, rTiles, rNote, rFooter;
    wchar_t note[128];
    wchar_t privacyUrl[300];
} App;

static App app;

static void line(wchar_t *out, size_t cap, const wchar_t *label, const wchar_t *value) {
    size_t n = wcslen(out);
    swprintf(out + n, cap - n, L"%ls: %ls\n", label, value);
}

/* Plain-text summary for the message-box fallback. */
static void describe(wchar_t *out, size_t cap, const Specs *s, const Text *t) {
    wchar_t value[64];
    out[0] = L'\0';
    line(out, cap, t->cpu, s->cpu[0] ? s->cpu : t->unknown);
    if (s->gpuCount == 0) line(out, cap, t->gpu, t->unknown);
    for (int i = 0; i < s->gpuCount; i++) line(out, cap, t->gpu, s->gpu[i]);
    if (s->ramGB > 0) swprintf(value, 64, L"%d GB", s->ramGB); else wcscpy(value, t->unknown);
    line(out, cap, t->ram, value);
    if (s->width > 0) swprintf(value, 64, L"%d × %d", s->width, s->height); else wcscpy(value, t->unknown);
    line(out, cap, t->res, value);
}

static int S(int px) { return MulDiv(px, app.dpi, 96); }

static int windowDpi(HWND hwnd) {
    typedef UINT(WINAPI * GetDpiForWindowFn)(HWND);
    GetDpiForWindowFn fn = (GetDpiForWindowFn)(void (*)(void))GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    if (fn && hwnd) return (int)fn(hwnd);
    HDC dc = GetDC(NULL);
    int dpi = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(NULL, dc);
    return dpi > 0 ? dpi : 96;
}

static HFONT font(int px, int weight) {
    return CreateFontW(-S(px), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

static void makeFonts(void) {
    HFONT *all[] = { &app.fBrand, &app.fHeading, &app.fLabel, &app.fValue, &app.fBody, &app.fButton };
    for (size_t i = 0; i < ARRAYSIZE(all); i++) if (*all[i]) DeleteObject(*all[i]);
    app.fBrand = font(15, FW_BOLD);
    app.fHeading = font(21, FW_BOLD);
    app.fLabel = font(12, FW_NORMAL);
    app.fValue = font(14, FW_SEMIBOLD);
    app.fBody = font(13, FW_NORMAL);
    app.fButton = font(14, FW_SEMIBOLD);
    if (app.logo) DestroyIcon(app.logo);
    app.logo = (HICON)LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, S(22), S(22), LR_DEFAULTCOLOR);
    SendMessageW(app.stats, WM_SETFONT, (WPARAM)app.fBody, FALSE);
    SendMessageW(app.closeBtn, WM_SETFONT, (WPARAM)app.fButton, FALSE);
    SendMessageW(app.privacy, WM_SETFONT, (WPARAM)app.fBody, FALSE);
}

static int textHeight(HFONT f, const wchar_t *s, int width) {
    HDC dc = GetDC(app.hwnd);
    HGDIOBJ old = SelectObject(dc, f);
    RECT r = { 0, 0, width, 0 };
    DrawTextW(dc, s, -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(app.hwnd, dc);
    return r.bottom;
}

static int textWidth(HFONT f, const wchar_t *s) {
    HDC dc = GetDC(app.hwnd);
    HGDIOBJ old = SelectObject(dc, f);
    SIZE sz = { 0, 0 };
    GetTextExtentPoint32W(dc, s, (int)wcslen(s), &sz);
    SelectObject(dc, old);
    ReleaseDC(app.hwnd, dc);
    return sz.cx;
}

/* Places everything for the current text and DPI; the window grows or shrinks with the heading. */
static void layout(BOOL resize) {
    const int W = S(460), pad = S(20), inner = W - 2 * pad;
    int y = S(60);
    int h = textHeight(app.fHeading, app.heading, inner);
    SetRect(&app.rHeading, pad, y, W - pad, y + h);
    y += h + S(14);
    SetRect(&app.rBar, pad, y, W - pad, y + S(6));
    y += S(6) + S(16);
    SetRect(&app.rTiles, pad, y, W - pad, y + 2 * S(54) + S(8));
    y = app.rTiles.bottom + S(14);
    SetRect(&app.rNote, pad, y, W - pad, y + textHeight(app.fBody, L"0", inner));
    y = app.rNote.bottom + S(14);

    const int btnW = textWidth(app.fButton, app.t->close) + S(40), btnH = S(40);
    MoveWindow(app.closeBtn, W - pad - btnW, y, btnW, btnH, FALSE);
    MoveWindow(app.stats, pad, y, inner - btnW - S(12), btnH, FALSE);
    y += btnH + S(14);
    wchar_t foot[512];
    swprintf(foot, ARRAYSIZE(foot), L"%ls", app.t->footer);
    int fh = textHeight(app.fBody, foot, inner);
    SetRect(&app.rFooter, pad, y, W - pad, y + fh);
    y += fh + S(4);
    int lw = textWidth(app.fBody, app.t->privacy) + S(4);
    MoveWindow(app.privacy, pad, y, lw, S(22), FALSE);
    y += S(22) + S(18);
    app.height = y;

    if (resize) {
        RECT wr = { 0, 0, W, app.height };
        DWORD style = (DWORD)GetWindowLongPtrW(app.hwnd, GWL_STYLE), ex = (DWORD)GetWindowLongPtrW(app.hwnd, GWL_EXSTYLE);
        AdjustWindowRectEx(&wr, style, FALSE, ex);
        SetWindowPos(app.hwnd, NULL, 0, 0, wr.right - wr.left, wr.bottom - wr.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    InvalidateRect(app.hwnd, NULL, FALSE);
}

static void fillRound(HDC dc, const RECT *r, int radius, COLORREF fill, COLORREF line) {
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, 1, line);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, r->left, r->top, r->right, r->bottom, radius, radius);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);
}

static void outline(HDC dc, const RECT *r, int radius, COLORREF line) {
    HPEN p = CreatePen(PS_SOLID, S(2), line);
    HGDIOBJ op = SelectObject(dc, p), ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    RoundRect(dc, r->left, r->top, r->right, r->bottom, radius, radius);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(p);
}

static void text(HDC dc, HFONT f, COLORREF c, const wchar_t *s, RECT *r, UINT flags) {
    SelectObject(dc, f);
    SetTextColor(dc, c);
    DrawTextW(dc, s, -1, r, flags | DT_NOPREFIX);
}

/* Shorter names for the tiles: "AMD Ryzen 5 8400F 6-Core Processor" -> "Ryzen 5 8400F", "NVIDIA GeForce RTX 4060" ->
   "GeForce RTX 4060". Only the window shows these; FrameLab still receives the full names. */
static void cutWord(wchar_t *s, const wchar_t *w) {
    wchar_t *p;
    size_t n = wcslen(w);
    while ((p = wcsstr(s, w)) != NULL) memmove(p, p + n, (wcslen(p + n) + 1) * sizeof(wchar_t));
}

static void shortName(wchar_t *out, size_t cap, const wchar_t *in) {
    wcsncpy(out, in, cap - 1);
    out[cap - 1] = L'\0';
    cutWord(out, L"(R)");
    cutWord(out, L"(TM)");
    cutWord(out, L"(tm)");
    wchar_t *p = wcsstr(out, L"-Core Processor");
    if (p) { while (p > out && p[-1] != L' ') p--; *p = L'\0'; }
    if ((p = wcsstr(out, L" Processor")) != NULL) *p = L'\0';
    if ((p = wcsstr(out, L" CPU @")) != NULL) *p = L'\0';
    if ((p = wcsstr(out, L" with Radeon")) != NULL) *p = L'\0';
    if ((p = wcsstr(out, L" w/ Radeon")) != NULL) *p = L'\0';
    if ((p = wcsstr(out, L"Gen Intel ")) != NULL) memmove(out, p + 10, (wcslen(p + 10) + 1) * sizeof(wchar_t));
    if (wcsstr(out, L"Arc") && (p = wcsstr(out, L" Graphics")) != NULL && p[9] == L'\0') *p = L'\0';
    const wchar_t *vendors[] = { L"AMD ", L"NVIDIA ", L"Intel " };
    for (int i = 0; i < 3; i++) {
        size_t n = wcslen(vendors[i]);
        if (wcsncmp(out, vendors[i], n) == 0 && out[n]) memmove(out, out + n, (wcslen(out + n) + 1) * sizeof(wchar_t));
    }
    size_t len = wcslen(out);
    while (len && out[len - 1] == L' ') out[--len] = L'\0';
    if (!len) { wcsncpy(out, in, cap - 1); out[cap - 1] = L'\0'; }
}

static void tile(HDC dc, int x, int y, int w, const wchar_t *label, const wchar_t *value, BOOL ready) {
    RECT r = { x, y, x + w, y + S(54) };
    fillRound(dc, &r, S(14), C_TILE, C_TILE_LINE);
    RECT l = { x + S(14), y + S(9), x + w - S(12), y + S(26) };
    text(dc, app.fLabel, C_MUTED, label, &l, DT_SINGLELINE | DT_END_ELLIPSIS);
    RECT v = { x + S(14), y + S(26), x + w - S(12), y + S(48) };
    text(dc, app.fValue, ready ? C_TEXT : C_BOX, value, &v, DT_SINGLELINE | DT_END_ELLIPSIS);
}

static void paint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC wdc = BeginPaint(hwnd, &ps);
    RECT cr;
    GetClientRect(hwnd, &cr);
    HDC dc = CreateCompatibleDC(wdc);
    HBITMAP bmp = CreateCompatibleBitmap(wdc, cr.right, cr.bottom);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    HBRUSH page = CreateSolidBrush(C_PAGE);
    FillRect(dc, &cr, page);
    DeleteObject(page);
    SetBkMode(dc, TRANSPARENT);
    const Text *t = app.t;
    const int pad = S(20);

    /* Brand row: the flask icon, "Frame" + gold "Lab" + " Detect" */
    if (app.logo) DrawIconEx(dc, pad, S(18), app.logo, S(22), S(22), 0, NULL, DI_NORMAL);
    int x = pad + S(32);
    const wchar_t *parts[] = { L"Frame", L"Lab", L" Detect" };
    COLORREF colours[] = { C_TEXT, C_GOLD, C_TEXT };
    for (int i = 0; i < 3; i++) {
        RECT r = { x, S(18), x + S(200), S(40) };
        text(dc, app.fBrand, colours[i], parts[i], &r, DT_SINGLELINE | DT_VCENTER);
        x += textWidth(app.fBrand, parts[i]);
    }

    LONG state = app.state;
    text(dc, app.fHeading, state == S_FAILED ? C_ERROR : C_TEXT, app.heading, &app.rHeading, DT_WORDBREAK);

    /* Progress: a moving gold segment while scanning, full when done, red when it failed */
    fillRound(dc, &app.rBar, S(6), C_TRACK, C_TRACK);
    RECT fill = app.rBar;
    int bw = app.rBar.right - app.rBar.left;
    if (state == S_SCANNING || state == S_SENDING) {
        int seg = bw * 35 / 100;
        fill.left = app.rBar.left + (bw + seg) * app.marquee / 1000 - seg;
        fill.right = fill.left + seg;
        if (fill.left < app.rBar.left) fill.left = app.rBar.left;
        if (fill.right > app.rBar.right) fill.right = app.rBar.right;
    }
    if (fill.right > fill.left) fillRound(dc, &fill, S(6), state == S_FAILED ? C_ERROR : C_GOLD, state == S_FAILED ? C_ERROR : C_GOLD);

    /* Spec tiles, 2 × 2 */
    BOOL ready = app.haveSpecs != 0;
    const Specs *s = &app.specs;
    wchar_t gpu[400] = L"", cpu[128], one[128], ram[32], res[48];
    for (int i = 0; i < s->gpuCount; i++) {
        if (i) wcscat(gpu, L" + ");
        shortName(one, ARRAYSIZE(one), s->gpu[i]);
        wcsncat(gpu, one, 127);
    }
    shortName(cpu, ARRAYSIZE(cpu), s->cpu);
    if (s->ramGB > 0) swprintf(ram, ARRAYSIZE(ram), L"%d GB", s->ramGB); else wcscpy(ram, t->unknown);
    if (s->width > 0) swprintf(res, ARRAYSIZE(res), L"%d × %d", s->width, s->height); else wcscpy(res, t->unknown);
    int tw = (app.rTiles.right - app.rTiles.left - S(8)) / 2, ty = app.rTiles.top, tx = app.rTiles.left;
    tile(dc, tx, ty, tw, t->cpu, ready ? (s->cpu[0] ? cpu : t->unknown) : L"…", ready);
    tile(dc, tx + tw + S(8), ty, tw, t->gpu, ready ? (gpu[0] ? gpu : t->unknown) : L"…", ready);
    tile(dc, tx, ty + S(62), tw, t->ram, ready ? ram : L"…", ready);
    tile(dc, tx + tw + S(8), ty + S(62), tw, t->res, ready ? res : L"…", ready);

    text(dc, app.fBody, C_SOFT, app.note, &app.rNote, DT_SINGLELINE | DT_END_ELLIPSIS);
    text(dc, app.fBody, C_MUTED, t->footer, &app.rFooter, DT_WORDBREAK);

    BitBlt(wdc, 0, 0, cr.right, cr.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    EndPaint(hwnd, &ps);
}

/* Buttons keep their real controls (keyboard, screen readers, checkbox state) and are only drawn in FrameLab colours. */
static LRESULT drawButton(NMCUSTOMDRAW *cd) {
    if (cd->dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
    HDC dc = cd->hdc;
    RECT r = cd->rc;
    BOOL hot = (cd->uItemState & CDIS_HOT) != 0, focus = (cd->uItemState & CDIS_FOCUS) != 0;
    /* Focus shows only after keyboard use (Windows hides it after a mouse click), as a gold outline, never the XOR dots. */
    if (focus && (SendMessageW(cd->hdr.hwndFrom, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) focus = FALSE;
    HBRUSH page = CreateSolidBrush(C_PAGE);
    FillRect(dc, &r, page);
    DeleteObject(page);
    SetBkMode(dc, TRANSPARENT);
    wchar_t label[256];
    GetWindowTextW(cd->hdr.hwndFrom, label, ARRAYSIZE(label));
    UINT id = (UINT)cd->hdr.idFrom;
    if (id == ID_CLOSE) {
        COLORREF c = hot ? C_GOLD_HOT : C_GOLD;
        fillRound(dc, &r, S(12), c, c);
        text(dc, app.fButton, C_INK, label, &r, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        if (focus) { InflateRect(&r, -S(3), -S(3)); outline(dc, &r, S(10), C_INK); }
    } else if (id == ID_STATS) {
        BOOL on = SendMessageW(cd->hdr.hwndFrom, BM_GETCHECK, 0, 0) == BST_CHECKED;
        int box = S(18), top = r.top + (r.bottom - r.top - box) / 2;
        RECT b = { r.left, top, r.left + box, top + box };
        fillRound(dc, &b, S(6), on ? C_GOLD : C_PAGE, on ? C_GOLD : (hot ? C_MUTED : C_BOX));
        if (on) {
            HPEN p = CreatePen(PS_SOLID, S(2), C_INK);
            HGDIOBJ op = SelectObject(dc, p);
            MoveToEx(dc, b.left + S(4), b.top + S(9), NULL);
            LineTo(dc, b.left + S(7), b.top + S(12));
            LineTo(dc, b.left + S(14), b.top + S(5));
            SelectObject(dc, op);
            DeleteObject(p);
        }
        RECT tr = { b.right + S(10), r.top, r.right, r.bottom };
        int th = textHeight(app.fBody, label, tr.right - tr.left);
        if (th < tr.bottom - tr.top) tr.top += (tr.bottom - tr.top - th) / 2;
        text(dc, app.fBody, C_TEXT, label, &tr, DT_WORDBREAK);
        if (focus) { RECT o = b; InflateRect(&o, S(3), S(3)); outline(dc, &o, S(9), C_GOLD); }
    } else if (id == ID_PRIVACY) {
        text(dc, app.fBody, hot ? C_GOLD_HOT : C_GOLD, label, &r, DT_SINGLELINE | DT_VCENTER);
        if (focus) { RECT u = { r.left, r.bottom - S(2), r.right, r.bottom }; HBRUSH g = CreateSolidBrush(C_GOLD); FillRect(dc, &u, g); DeleteObject(g); }
    }
    return CDRF_SKIPDEFAULT;
}

static void setState(State s, const wchar_t *heading) {
    app.heading = heading;
    InterlockedExchange(&app.state, (LONG)s);
    if (app.hwnd) PostMessageW(app.hwnd, WM_APP_UPDATE, 0, 0);
}

static DWORD WINAPI work(LPVOID unused) {
    (void)unused;
    const Text *t = app.t;
    BOOL online = app.req.code[0] != L'\0';
    /* The page switches to "scanning" as soon as it hears from the program. */
    if (online) online = postToSite(&app.req, L"fl-pc&v=1&status=scanning");

    detectCpu(&app.specs);
    detectGpus(&app.specs);
    detectRam(&app.specs);
    detectResolution(&app.specs);
    Sleep(700); /* long enough to read the window */
    InterlockedExchange(&app.haveSpecs, 1);

    Buf body = { .len = 0 };
    putSpecs(&body, &app.specs);
    put(&body, L"&status=done");
    BOOL sent = FALSE, failed = FALSE;
    if (online) {
        setState(S_SENDING, t->sending);
        sent = postWithRetry(&app.req, body.buf);
    }
    if (!sent) {
        /* No waiting page (or it cannot be reached): open FrameLab with the values in the address fragment. */
        Buf url = { .len = 0 };
        browserUrl(&url, &app.specs, &app.req);
        if ((INT_PTR)ShellExecuteW(NULL, L"open", url.buf, NULL, NULL, SW_SHOWNORMAL) <= 32) failed = TRUE;
    }
    InterlockedExchange(&app.finishedAt, (LONG)GetTickCount());
    setState(failed ? S_FAILED : S_DONE, failed ? t->failed : sent ? t->done : t->doneBrowser);
    return 0;
}

static void onTick(void) {
    LONG state = app.state;
    if (state == S_SCANNING || state == S_SENDING) {
        app.marquee = (app.marquee + 18) % 1000;
        InvalidateRect(app.hwnd, &app.rBar, FALSE);
        return;
    }
    LONG finished = app.finishedAt;
    if (finished && state == S_DONE && !app.holdOpen) {
        DWORD elapsed = GetTickCount() - (DWORD)finished;
        if (elapsed >= CLOSE_AFTER_MS) {
            PostMessageW(app.hwnd, WM_CLOSE, 0, 0);
            return;
        }
        wchar_t note[128];
        swprintf(note, ARRAYSIZE(note), app.t->closing, (int)((CLOSE_AFTER_MS - elapsed + 999) / 1000));
        if (wcscmp(note, app.note) != 0) {
            wcscpy(app.note, note);
            InvalidateRect(app.hwnd, &app.rNote, FALSE);
        }
    }
}

static void darkTitleBar(HWND hwnd) {
    typedef HRESULT(WINAPI * SetAttr)(HWND, DWORD, LPCVOID, DWORD);
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    SetAttr set = (SetAttr)(void (*)(void))GetProcAddress(dwm, "DwmSetWindowAttribute");
    if (set) {
        BOOL dark = TRUE;
        if (FAILED(set(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark))))
            set(hwnd, 19 /* the same before Windows 10 20H1 */, &dark, sizeof(dark));
        COLORREF caption = C_PAGE, captionText = C_TEXT;
        set(hwnd, 35 /* DWMWA_CAPTION_COLOR, Windows 11 */, &caption, sizeof(caption));
        set(hwnd, 36 /* DWMWA_TEXT_COLOR, Windows 11 */, &captionText, sizeof(captionText));
    }
}

static LRESULT CALLBACK onWindow(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        app.hwnd = hwnd;
        app.dpi = windowDpi(hwnd);
        HINSTANCE inst = ((CREATESTRUCTW *)lParam)->hInstance;
        app.stats = CreateWindowW(L"BUTTON", app.t->stats, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX | BS_MULTILINE,
                                  0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_STATS, inst, NULL);
        app.closeBtn = CreateWindowW(L"BUTTON", app.t->close, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                     0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_CLOSE, inst, NULL);
        app.privacy = CreateWindowW(L"BUTTON", app.t->privacy, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                    0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_PRIVACY, inst, NULL);
        if (STATS_DEFAULT_ON) SendMessageW(app.stats, BM_SETCHECK, BST_CHECKED, 0);
        makeFonts();
        layout(TRUE);
        darkTitleBar(hwnd);
        SetTimer(hwnd, TIMER_TICK, 30, NULL);
        SetFocus(app.closeBtn);
        HANDLE thread = CreateThread(NULL, 0, work, NULL, 0, NULL);
        if (thread) CloseHandle(thread);
        return 0;
    }
    case WM_APP_UPDATE:
        if (app.state == S_FAILED || app.state == S_DONE) app.note[0] = L'\0';
        layout(TRUE);
        return 0;
    case WM_TIMER:
        onTick();
        return 0;
    case WM_COMMAND:
        if (LOWORD(wParam) == ID_CLOSE || LOWORD(wParam) == IDCANCEL) {
            DestroyWindow(hwnd);
        } else if (LOWORD(wParam) == ID_STATS && HIWORD(wParam) == BN_CLICKED) {
            /* Deciding about the statistics takes a moment: stop the countdown. */
            InterlockedExchange(&app.holdOpen, 1);
            app.note[0] = L'\0';
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (LOWORD(wParam) == ID_PRIVACY) {
            ShellExecuteW(NULL, L"open", app.privacyUrl, NULL, NULL, SW_SHOWNORMAL);
        }
        return 0;
    case WM_NOTIFY: {
        NMHDR *h = (NMHDR *)lParam;
        if (h->code == NM_CUSTOMDRAW && (h->idFrom == ID_STATS || h->idFrom == ID_CLOSE || h->idFrom == ID_PRIVACY))
            return drawButton((NMCUSTOMDRAW *)lParam);
        break;
    }
    case WM_SETCURSOR:
        if ((HWND)wParam == app.privacy || (HWND)wParam == app.closeBtn) {
            SetCursor(LoadCursorW(NULL, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_DPICHANGED: {
        app.dpi = HIWORD(wParam);
        makeFonts();
        RECT *r = (RECT *)lParam;
        SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        layout(TRUE);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint(hwnd);
        return 0;
    case WM_CTLCOLORBTN: {
        static HBRUSH page;
        if (!page) page = CreateSolidBrush(C_PAGE);
        return (LRESULT)page;
    }
    case WM_DESTROY:
        app.statsChecked = SendMessageW(app.stats, BM_GETCHECK, 0, 0) == BST_CHECKED;
        KillTimer(hwnd, TIMER_TICK);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static BOOL runWindow(HINSTANCE inst) {
    WNDCLASSEXW wc = {
        .cbSize = sizeof(wc), .lpfnWndProc = onWindow, .hInstance = inst,
        .hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0),
        .hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0),
        .hCursor = LoadCursorW(NULL, IDC_ARROW), .hbrBackground = NULL, .lpszClassName = L"FrameLabDetect",
    };
    if (!RegisterClassExW(&wc)) return FALSE;
    app.heading = app.t->scanning;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, app.t->title, style, CW_USEDEFAULT, CW_USEDEFAULT, 480, 480,
                                NULL, NULL, inst, NULL);
    if (!hwnd) return FALSE;
    /* Centre on the monitor under the mouse, where the browser that downloaded us usually is. */
    POINT pt;
    GetCursorPos(&pt);
    MONITORINFO mi = { .cbSize = sizeof(mi) };
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY), &mi);
    RECT wr;
    GetWindowRect(hwnd, &wr);
    int w = wr.right - wr.left, h = wr.bottom - wr.top;
    SetWindowPos(hwnd, NULL, (mi.rcWork.left + mi.rcWork.right - w) / 2, (mi.rcWork.top + mi.rcWork.bottom - h) / 2, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER);
    ShowWindow(hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!IsWindow(hwnd)) break;
    }
    return TRUE;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR args, int show) {
    (void)prev; (void)show;
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    readRequest(&app.req, args);
    app.t = &TEXT[app.req.lang];
    const Text *t = app.t;

    if (app.req.print) {
        detectCpu(&app.specs);
        detectGpus(&app.specs);
        detectRam(&app.specs);
        detectResolution(&app.specs);
        Buf url = { .len = 0 };
        browserUrl(&url, &app.specs, &app.req);
        char out[4096];
        int n = WideCharToMultiByte(CP_UTF8, 0, url.buf, -1, out, sizeof(out) - 1, NULL, NULL);
        if (n > 0) {
            out[n - 1] = '\n';
            DWORD written;
            WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), out, (DWORD)n, &written, NULL);
        }
        CoUninitialize();
        return 0;
    }

    swprintf(app.privacyUrl, ARRAYSIZE(app.privacyUrl), L"%ls/%ls/privacy", app.req.site, LOCALE_CODE[app.req.lang]);

    if (runWindow(inst)) {
        /* Statistics only with the box ticked (read before the window went away), and only once the scan has finished. */
        if (app.statsChecked && app.finishedAt) {
            Buf body = { .len = 0 };
            putSpecs(&body, &app.specs);
            postTo(&app.req, L"/api/detect-stats", body.buf);
        }
    } else {
        /* The window could not be created: do the work, then a plain message box. */
        work(NULL);
        wchar_t content[2048];
        describe(content, ARRAYSIZE(content), &app.specs, t);
        wchar_t text[2600];
        swprintf(text, ARRAYSIZE(text), L"%ls\n\n%ls\n%ls: %ls", content, t->footer, t->privacy, app.privacyUrl);
        MessageBoxW(NULL, text, app.state == S_FAILED ? t->failed : t->title, MB_OK | (app.state == S_FAILED ? MB_ICONWARNING : MB_ICONINFORMATION));
    }
    CoUninitialize();
    return 0;
}
