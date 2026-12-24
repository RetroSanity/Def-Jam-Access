/* ---- the picture recorder: saves what is on screen, so scenes and moves can be described later ----
 * access\captures\<date-time> <what>\ holds JPEG pictures named by milliseconds:
 *   - a cutscene or movie with no description: one a second from its start ("000000.jpg" is the start,
 *     the same clock the description files use), until a screen opens, a fight starts, or 4 minutes pass;
 *   - fight moments (a knockout cut-in, a big hit, the right stick): the last 8 seconds before it
 *     ("-004500.jpg") and 12 seconds after ("+001500.jpg"), two a second, with notes.txt saying what happened when.
 * During a fight the last 8 seconds are kept in memory only (nothing is written unless something happens). */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wunused-function"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#include "stb_image_write.h"
#pragma GCC diagnostic pop

#define REC_W     800
#define REC_RING  16
typedef struct { unsigned char *data; int len; DWORD at; } RecFrame;
static RecFrame g_ring[REC_RING];
static int g_ring_head;
static HANDLE g_rec_thread;
static CRITICAL_SECTION g_rec_lock;
static volatile int g_rec_fight;           /* a fight is live: keep the last seconds in memory */
/* requests from the game's threads, taken by the recorder thread */
static char g_rec_req_name[64], g_rec_req_note[160];
static int g_rec_req, g_rec_req_scene, g_rec_req_stop;
static DWORD g_rec_req_ms, g_rec_req_at;

static int g_record = 1;                   /* the mod menu's "picture recorder" */
static void rec_request(const char *name, const char *note, DWORD ms, int scene)
{
    if (!g_rec_thread || !g_record) return;
    if (!strcmp(name, "movies")) return;      /* the fighting-style movie's folder name: a loading screen, not a movie */
    EnterCriticalSection(&g_rec_lock);
    snprintf(g_rec_req_name, sizeof g_rec_req_name, "%s", name);
    snprintf(g_rec_req_note, sizeof g_rec_req_note, "%s", note ? note : name);
    g_rec_req_ms = ms; g_rec_req_scene = scene; g_rec_req_at = GetTickCount(); g_rec_req = 1;
    LeaveCriticalSection(&g_rec_lock);
}
static void rec_scene(const char *name) { rec_request(name, NULL, 4 * 60 * 1000, 1); }
static void rec_moment(const char *name, const char *note) { rec_request(name, note, 12000, 0); }
static void rec_stop_scene(void)
{
    if (!g_rec_thread) return;
    EnterCriticalSection(&g_rec_lock);
    g_rec_req_stop = 1;
    LeaveCriticalSection(&g_rec_lock);
}

static HWND g_rec_hwnd;
static BOOL CALLBACK rec_find_window(HWND h, LPARAM lp)
{
    DWORD pid; RECT r;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    GetClientRect(h, &r);
    LONG *best = (LONG *)lp;
    if (r.right * r.bottom > *best) { *best = r.right * r.bottom; g_rec_hwnd = h; }
    return TRUE;
}

typedef struct { unsigned char *p; int len, cap; } RecBuf;
static void rec_put(void *ctx, void *data, int size)
{
    RecBuf *b = ctx;
    if (b->len + size > b->cap) {
        int cap = (b->len + size) * 2;
        unsigned char *n = realloc(b->p, cap);
        if (!n) return;
        b->p = n; b->cap = cap;
    }
    memcpy(b->p + b->len, data, size);
    b->len += size;
}

/* The game window's own picture, even with other windows over it (PrintWindow with PW_RENDERFULLCONTENT),
   scaled into dst at (x, y, w, h). Falls back to the screen when the window gives nothing. */
static int rec_window_into(HDC dst, int x, int y, int w, int h)
{
    RECT r; GetClientRect(g_rec_hwnd, &r);
    int cw = r.right, ch = r.bottom;
    if (cw < 64 || ch < 64) return 0;
    HDC scr = GetDC(NULL), full = CreateCompatibleDC(scr);
    HBITMAP fb = CreateCompatibleBitmap(scr, cw, ch);
    int ok = 0;
    if (fb) {
        HGDIOBJ old = SelectObject(full, fb);
        ok = PrintWindow(g_rec_hwnd, full, 0x00000001 | 0x00000002);   /* PW_CLIENTONLY | PW_RENDERFULLCONTENT */
        if (ok) {
            SetStretchBltMode(dst, HALFTONE); SetBrushOrgEx(dst, 0, 0, NULL);
            StretchBlt(dst, x, y, w, h, full, 0, 0, cw, ch, SRCCOPY);
        }
        SelectObject(full, old);
        DeleteObject(fb);
    }
    DeleteDC(full);
    if (!ok) {
        POINT o = {0, 0}; ClientToScreen(g_rec_hwnd, &o);
        SetStretchBltMode(dst, HALFTONE); SetBrushOrgEx(dst, 0, 0, NULL);
        ok = StretchBlt(dst, x, y, w, h, scr, o.x, o.y, cw, ch, SRCCOPY);
    }
    ReleaseDC(NULL, scr);
    return ok;
}

/* the game window's picture as a JPEG in memory (NULL when there is none to take) */
static int g_grab_full;   /* 1: the window's own size, for close-up pictures */
static unsigned char *rec_grab(int *len)
{
    static int warned;
    if (!g_rec_hwnd || !IsWindow(g_rec_hwnd)) { LONG best = 0; g_rec_hwnd = NULL; EnumWindows(rec_find_window, (LPARAM)&best); }
    if (!g_rec_hwnd || IsIconic(g_rec_hwnd)) return NULL;
    RECT r; POINT o = {0, 0};
    GetClientRect(g_rec_hwnd, &r);
    ClientToScreen(g_rec_hwnd, &o);
    int w = r.right, h = r.bottom;
    if (w < 64 || h < 64) return NULL;
    int ow = g_grab_full ? w : REC_W, oh = ow * h / w;
    HDC scr = GetDC(NULL), mem = CreateCompatibleDC(scr);
    BITMAPINFO bi = {0};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = ow; bi.bmiHeader.biHeight = -oh;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void *bits = NULL;
    HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    unsigned char *out = NULL;
    if (bmp && bits) {
        HGDIOBJ old = SelectObject(mem, bmp);
        rec_window_into(mem, 0, 0, ow, oh);
        GdiFlush();
        unsigned char *px = bits, *rgb = malloc((size_t)ow * oh * 3);
        long lit = 0;
        if (rgb) {
            for (int i = 0; i < ow * oh; i++) {
                rgb[i * 3] = px[i * 4 + 2]; rgb[i * 3 + 1] = px[i * 4 + 1]; rgb[i * 3 + 2] = px[i * 4];
                lit += px[i * 4] | px[i * 4 + 1] | px[i * 4 + 2];
            }
            if (!lit && !warned) { warned = 1; logf_("recorder: the picture is all black (the game window may be covered or full screen)"); }
            RecBuf b = {0};
            if (stbi_write_jpg_to_func(rec_put, &b, ow, oh, 3, rgb, 75) && b.len) { out = b.p; *len = b.len; }
            else free(b.p);
            free(rgb);
        }
        SelectObject(mem, old);
        DeleteObject(bmp);
    }
    DeleteDC(mem);
    ReleaseDC(NULL, scr);
    return out;
}

/* For scenes, contact sheets too: every second picture (2 s apart) as a small tile with its time, 4 across
   and 6 down, saved as sheet1.jpg, sheet2.jpg... so a whole scene can be looked at in a few pictures. */
#define SH_TW 400
#define SH_TH 225
#define SH_COLS 4
#define SH_ROWS 6
static HDC g_sh_dc; static HBITMAP g_sh_bmp; static unsigned char *g_sh_bits; static int g_sh_n, g_sh_part;
static void sheet_flush(const char *dir)
{
    if (!g_sh_dc || !g_sh_n) return;
    int w = SH_TW * SH_COLS, h = SH_TH * SH_ROWS;
    unsigned char *rgb = malloc((size_t)w * h * 3);
    if (rgb) {
        for (int i = 0; i < w * h; i++) { rgb[i * 3] = g_sh_bits[i * 4 + 2]; rgb[i * 3 + 1] = g_sh_bits[i * 4 + 1]; rgb[i * 3 + 2] = g_sh_bits[i * 4]; }
        RecBuf b = {0};
        if (stbi_write_jpg_to_func(rec_put, &b, w, h, 3, rgb, 70) && b.len) {
            char file[32]; snprintf(file, sizeof file, "sheet%d.jpg", ++g_sh_part);
            char path[MAX_PATH]; snprintf(path, sizeof path, "%s\\%s", dir, file);
            FILE *f = fopen(path, "wb"); if (f) { fwrite(b.p, 1, b.len, f); fclose(f); }
        }
        free(b.p); free(rgb);
    }
    memset(g_sh_bits, 0, (size_t)w * h * 4);
    g_sh_n = 0;
}
static void sheet_add(const char *dir, DWORD ms)
{
    int w = SH_TW * SH_COLS, h = SH_TH * SH_ROWS;
    if (!g_sh_dc) {
        HDC scr = GetDC(NULL);
        g_sh_dc = CreateCompatibleDC(scr);
        ReleaseDC(NULL, scr);
        BITMAPINFO bi = {0};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
        g_sh_bmp = CreateDIBSection(g_sh_dc, &bi, DIB_RGB_COLORS, (void **)&g_sh_bits, NULL, 0);
        if (!g_sh_bmp) { DeleteDC(g_sh_dc); g_sh_dc = NULL; return; }
        SelectObject(g_sh_dc, g_sh_bmp);
        memset(g_sh_bits, 0, (size_t)w * h * 4);
    }
    if (!g_rec_hwnd || !IsWindow(g_rec_hwnd)) return;
    int x = (g_sh_n % SH_COLS) * SH_TW, y = (g_sh_n / SH_COLS) * SH_TH;
    rec_window_into(g_sh_dc, x, y, SH_TW, SH_TH);
    char t[16]; snprintf(t, sizeof t, "%.0fs", ms / 1000.0);
    SetBkMode(g_sh_dc, OPAQUE); SetBkColor(g_sh_dc, RGB(0, 0, 0)); SetTextColor(g_sh_dc, RGB(255, 255, 0));
    TextOutA(g_sh_dc, x + 4, y + 4, t, (int)strlen(t));
    GdiFlush();
    if (++g_sh_n >= SH_COLS * SH_ROWS) sheet_flush(dir);
}

static void rec_save(const char *dir, const char *file, const unsigned char *data, int len)
{
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%s\\%s", dir, file);
    FILE *f = fopen(path, "wb");
    if (f) { fwrite(data, 1, len, f); fclose(f); }
}

static void rec_note(const char *dir, long ms, const char *what)
{
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%s\\notes.txt", dir);
    FILE *f = fopen(path, "a");
    if (f) { fprintf(f, "%+.1f s: %s\n", ms / 1000.0, what); fclose(f); }
}

static void rec_ring_clear(void)
{
    for (int i = 0; i < REC_RING; i++) { free(g_ring[i].data); g_ring[i].data = NULL; }
}

typedef BOOL (WINAPI *set_dpi_ctx_fn)(void *);
typedef void *(WINAPI *set_thread_dpi_fn)(void *);
static DWORD WINAPI rec_thread(void *arg)
{
    (void)arg;
    /* real pixels, whatever the game's own DPI setting */
    set_thread_dpi_fn sd = (set_thread_dpi_fn)GetProcAddress(GetModuleHandleA("user32.dll"), "SetThreadDpiAwarenessContext");
    if (sd) sd((void *)(intptr_t)-4);
    char base[MAX_PATH];
    snprintf(base, sizeof base, "%scaptures", g_access);
    char dir[MAX_PATH] = "";
    int active = 0, scene = 0, shots = 0;
    DWORD start = 0, until = 0, next = 0, ring_next = 0;
    while (!g_unloading && !g_closing) {
        Sleep(50);
        DWORD now = GetTickCount();
        char name[64], note[160]; int req, stop, rscene; DWORD rms, rat;
        EnterCriticalSection(&g_rec_lock);
        req = g_rec_req; stop = g_rec_req_stop; rscene = g_rec_req_scene; rms = g_rec_req_ms; rat = g_rec_req_at;
        memcpy(name, g_rec_req_name, sizeof name); memcpy(note, g_rec_req_note, sizeof note);
        g_rec_req = g_rec_req_stop = 0;
        LeaveCriticalSection(&g_rec_lock);
        if (stop && active && scene) { sheet_flush(dir); logf_("recorder: %d pictures in %s", shots, dir); active = 0; }
        if (req) {
            if (active && !scene && !rscene) {          /* another moment in the same stretch: keep going, note it */
                rec_note(dir, (long)(rat - start), note);
                if (rat + rms > until) until = rat + rms;
            } else {
                if (active) { if (scene) sheet_flush(dir); logf_("recorder: %d pictures in %s", shots, dir); }
                SYSTEMTIME t; GetLocalTime(&t);
                CreateDirectoryA(base, NULL);
                snprintf(dir, sizeof dir, "%s\\%04d-%02d-%02d %02d%02d%02d %s", base, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, name);
                CreateDirectoryA(dir, NULL);
                active = 1; scene = rscene; shots = 0; g_sh_n = 0; g_sh_part = 0;
                start = rat; until = rat + rms; next = now;
                rec_note(dir, 0, note);
                if (!scene) {                             /* what led up to it */
                    for (int i = 0; i < REC_RING; i++) {
                        RecFrame *fr = &g_ring[(g_ring_head + i) % REC_RING];
                        if (!fr->data || start - fr->at > 9000 || (LONG)(start - fr->at) < 0) continue;
                        char file[32]; snprintf(file, sizeof file, "-%06lu.jpg", (unsigned long)(start - fr->at));
                        rec_save(dir, file, fr->data, fr->len); shots++;
                    }
                }
                logf_("recorder: recording %s", dir);
            }
        }
        if (active) {
            if ((LONG)(now - until) >= 0) { if (scene) sheet_flush(dir); logf_("recorder: %d pictures in %s", shots, dir); active = 0; continue; }
            if ((LONG)(now - next) < 0) continue;
            next += scene ? 1000 : 500;
            if ((LONG)(now - next) > 0) next = now + (scene ? 1000 : 500);
            int len = 0;
            unsigned char *jpg = rec_grab(&len);
            if (!jpg) continue;
            char file[32];
            if (scene) snprintf(file, sizeof file, "%06lu.jpg", (unsigned long)(now - start));
            else snprintf(file, sizeof file, "+%06lu.jpg", (unsigned long)(now - start));
            rec_save(dir, file, jpg, len); shots++;
            free(jpg);
            if (scene && shots % 2 == 1) sheet_add(dir, now - start);
        } else if (g_rec_fight) {
            if ((LONG)(now - ring_next) < 0) continue;
            ring_next = now + 500;
            int len = 0;
            unsigned char *jpg = rec_grab(&len);
            if (!jpg) continue;
            RecFrame *fr = &g_ring[g_ring_head];
            free(fr->data);
            fr->data = jpg; fr->len = len; fr->at = now;
            g_ring_head = (g_ring_head + 1) % REC_RING;
        }
    }
    if (active) logf_("recorder: %d pictures in %s", shots, dir);
    rec_ring_clear();
    return 0;
}

static void rec_start(void)
{
    InitializeCriticalSection(&g_rec_lock);
    g_rec_thread = CreateThread(NULL, 0, rec_thread, NULL, 0, NULL);
    logf_("recorder %s", g_rec_thread ? "ready" : "could not start");
}

static void rec_end(void)
{
    if (!g_rec_thread) return;
    WaitForSingleObject(g_rec_thread, 3000);
    CloseHandle(g_rec_thread);
    g_rec_thread = NULL;
}

/* files the game opens, for screens that show a picture instead of words */
static char g_last_file[260];
static void on_file(const char *path)
{
    const char *b = strrchr(path, '\\');
    snprintf(g_last_file, sizeof g_last_file, "%s", b ? b + 1 : path);
}

/* "delcaptures": remove the recorded pictures (access\captures and everything in it) once they are described. */
static void delete_tree(const char *dir)
{
    char pat[MAX_PATH], path[MAX_PATH];
    WIN32_FIND_DATAA fd;
    snprintf(pat, sizeof pat, "%s\\*", dir);
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
            snprintf(path, sizeof path, "%s\\%s", dir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) delete_tree(path); else DeleteFileA(path);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryA(dir);
}
static void delete_captures(void)
{
    char dir[MAX_PATH];
    snprintf(dir, sizeof dir, "%scaptures", g_access);
    delete_tree(dir);
    logf_("recorder: pictures deleted");
}
