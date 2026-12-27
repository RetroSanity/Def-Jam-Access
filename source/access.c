/* Def Jam Access: a screen reader mod for Def Jam: Fight for NY - Recompiled.
 *
 * This is access\core.dll. The loader (proxy.c, which the game loads as xinput1_4.dll) starts it with
 * core_start and stops it with core_stop, and swaps in a new core.dll while the game runs.
 *
 * What it does:
 *   - speaks through Prism (the running screen reader, or the system voice)
 *   - listens to the game's own log lines (its fprintf, through the import table) for the
 *     front-end screens, the movies it opens and the Story scenes it loads
 *   - plays timed audio descriptions for each movie and scene from access\descriptions\<name>.txt
 *   - names each front-end screen from access\screens.txt
 *   - hooks the game's string lookup (MinHook, addresses from defjam_recomp.map) and logs every
 *     string the game fetches, for reading menus
 *
 * Files, beside defjam_recomp.exe:  access\prism.dll, access\screens.txt, access\descriptions\*.txt;
 * it writes access\access.log.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "MinHook.h"

#define MOD_VERSION "1.4"     /* also in mod\\access\\version.txt; the release and update.txt are made from it */

/* ---- paths and the log ------------------------------------------------------------------------- */

static HANDLE g_single;               /* held while this copy runs: only one copy at a time */
static int __cdecl hook_vfprintf(unsigned __int64, FILE *, const char *, _locale_t, va_list);
static void *g_vfprintf_slot;         /* the game's import slot for its fprintf */
static char g_access[MAX_PATH];       /* <game>\access\ */
static void scenes_queue(const char *arg);
static void scenes_tick(void);
static char g_dir[MAX_PATH];          /* the game's folder, with a trailing backslash */
static FILE *g_log;
static CRITICAL_SECTION g_log_lock;

static void logf_(const char *fmt, ...)
{
    if (!g_log) return;
    EnterCriticalSection(&g_log_lock);
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(g_log, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a;
    va_start(a, fmt);
    vfprintf(g_log, fmt, a);
    va_end(a);
    fputc('\n', g_log);
    fflush(g_log);
    LeaveCriticalSection(&g_log_lock);
}

/* ---- test input: the loader's pad-0 buttons (access\inject.txt presses them) -------------------- */

static volatile WORD g_no_inject;
static volatile WORD *g_inject = &g_no_inject;
#define g_inject_buttons (*g_inject)

/* ---- speech (Prism) ---------------------------------------------------------------------------- */

typedef void *(*prism_init_fn)(void *);
typedef void *(*prism_best_fn)(void *);
typedef int (*prism_output_fn)(void *, const char *, bool);
typedef int (*prism_stop_fn)(void *);
typedef const char *(*prism_name_fn)(void *);
static void *g_backend;
static prism_output_fn g_output, g_speak;
static prism_stop_fn g_stop;
static volatile LONG g_closing;     /* the game is shutting down: say nothing more */
static volatile LONG g_unloading;   /* a new copy of the mod is replacing this one */
static HANDLE g_closed;             /* set by the worker once speech is stopped */

typedef void *(*prism_create_fn)(void *, uint64_t);
typedef int (*prism_init_backend_fn)(void *);
typedef void (*prism_free_fn)(void *);
typedef int (*prism_rate_fn)(void *, float);
static void *g_prism_ctx;
static prism_best_fn g_prism_best;
static prism_create_fn g_prism_create;
static prism_init_backend_fn g_prism_initb;
static prism_free_fn g_prism_free;
static prism_rate_fn g_prism_rate;
static prism_name_fn g_prism_name;
/* The voice the mod menu asks for: 0 the screen reader (Prism's best), 1 SAPI, 2 Windows OneCore voices.
 * Speed (0-100) applies to the two Windows voices. Changed by the menu, applied by the worker. */
static volatile int g_voice_want, g_voice_have = -1, g_voice_rate = 50, g_voice_rate_have = -1;
static const char *voice_name(int v) { return v == 1 ? "Windows SAPI voice" : v == 2 ? "Windows natural voice (OneCore)" : "Screen reader"; }

static void speech_select(int voice)
{
    if (!g_prism_ctx) return;
    if (g_backend && g_stop) g_stop(g_backend);
    if (g_backend && g_prism_free) g_prism_free(g_backend);
    g_backend = NULL;
    uint64_t id = voice == 1 ? 0x1D6DF72422CEEE66ull : voice == 2 ? 0x6797D32F0D994CB4ull : 0;
    if (id && g_prism_create) {
        g_backend = g_prism_create(g_prism_ctx, id);
        if (g_backend && g_prism_initb && g_prism_initb(g_backend) != 0) logf_("speech: %s did not start", voice_name(voice));
    }
    if (!g_backend && g_prism_best) g_backend = g_prism_best(g_prism_ctx);
    g_voice_have = voice;
    g_voice_rate_have = -1;
    logf_("speech: %s (%s asked)", g_backend && g_prism_name ? g_prism_name(g_backend) : "none", voice_name(voice));
}

static void speech_start(void)
{
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%sprism.dll", g_access);
    HMODULE m = LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!m) { logf_("speech: %s could not be loaded (%lu)", path, GetLastError()); return; }
    prism_init_fn init = (prism_init_fn)GetProcAddress(m, "prism_init");
    g_prism_best = (prism_best_fn)GetProcAddress(m, "prism_registry_create_best");
    g_prism_create = (prism_create_fn)GetProcAddress(m, "prism_registry_create");
    g_prism_initb = (prism_init_backend_fn)GetProcAddress(m, "prism_backend_initialize");
    g_prism_free = (prism_free_fn)GetProcAddress(m, "prism_backend_free");
    g_prism_rate = (prism_rate_fn)GetProcAddress(m, "prism_backend_set_rate");
    g_prism_name = (prism_name_fn)GetProcAddress(m, "prism_backend_name");
    g_output = (prism_output_fn)GetProcAddress(m, "prism_backend_output");
    g_speak = (prism_output_fn)GetProcAddress(m, "prism_backend_speak");
    g_stop = (prism_stop_fn)GetProcAddress(m, "prism_backend_stop");
    g_prism_ctx = init ? init(NULL) : NULL;
    speech_select(g_voice_want);
}

/* In the worker, between things said: a voice or speed the menu changed. */
static void speech_settings(void)
{
    if (g_prism_ctx && g_voice_want != g_voice_have) speech_select(g_voice_want);
    if (g_backend && g_voice_have && g_voice_rate != g_voice_rate_have && g_prism_rate) {
        g_voice_rate_have = g_voice_rate;
        g_prism_rate(g_backend, g_voice_rate / 100.0f);
    }
}

/* Speech goes through one thread (the worker), so the game's threads never wait on it. */
typedef struct Say { char *text; int interrupt; struct Say *next; } Say;
static Say *g_say_head, *g_say_tail;
static CRITICAL_SECTION g_say_lock;
static HANDLE g_wake;

static void say(const char *text, int interrupt)
{
    if (!text || !*text) return;
    Say *s = (Say *)calloc(1, sizeof *s);
    s->text = _strdup(text);
    /* "DP.. 1 of 82": two full stops where one text ended with one and the next began (not "...") */
    for (char *c = s->text; c[0]; c++)
        if (c[0] == '.' && c[1] == '.' && c[2] != '.' && (c == s->text || c[-1] != '.')) memmove(c + 1, c + 2, strlen(c + 2) + 1);
    /* The game's font draws & as ^, and an email's sender starts with @ (its envelope picture): "@Jacob ^ Co." */
    for (char *c = s->text; *c; c++) {
        if (*c == '^') *c = '&';
        else if (*c == '@' && (c == s->text || c[-1] == ' ') && isalpha((unsigned char)c[1])) { memmove(c, c + 1, strlen(c + 1) + 1); c--; }
    }
    s->interrupt = interrupt;
    EnterCriticalSection(&g_say_lock);
    if (g_say_tail) g_say_tail->next = s; else g_say_head = s;
    g_say_tail = s;
    LeaveCriticalSection(&g_say_lock);
    SetEvent(g_wake);
}

static void speak_now(const char *text, int interrupt)
{
    if (g_closing) return;
    logf_("say%s: %s", interrupt ? "" : "+", text);
    if (!g_backend) return;
    int err = g_output ? g_output(g_backend, text, interrupt != 0) : 1;
    if (err && g_speak) g_speak(g_backend, text, interrupt != 0);
}

/* ---- events from the game's threads ----------------------------------------------------------- */

enum { EV_SCREEN = 1, EV_MOVIE, EV_SCENE, EV_FUNCCALL, EV_STRING, EV_FILE };
typedef struct Event { int kind; char text[1024]; char name[64]; uint32_t key; DWORD at; struct Event *next; } Event;
static Event *g_ev_head, *g_ev_tail;
static CRITICAL_SECTION g_ev_lock;

static void post(int kind, const char *text)
{
    Event *e = (Event *)calloc(1, sizeof *e);
    e->kind = kind;
    e->at = GetTickCount();
    snprintf(e->text, sizeof e->text, "%s", text ? text : "");
    EnterCriticalSection(&g_ev_lock);
    if (g_ev_tail) g_ev_tail->next = e; else g_ev_head = e;
    g_ev_tail = e;
    LeaveCriticalSection(&g_ev_lock);
    SetEvent(g_wake);
}

/* The game's fprintf, through its import table: its log lines name what it is doing. */
typedef int (__cdecl *vfprintf_fn)(unsigned __int64, FILE *, const char *, _locale_t, va_list);
static vfprintf_fn g_vfprintf;

static int __cdecl hook_vfprintf(unsigned __int64 options, FILE *stream, const char *format, _locale_t locale, va_list args)
{
    va_list copy;
    va_copy(copy, args);
    int r = g_vfprintf(options, stream, format, locale, args);
    if (g_closing) { va_end(copy); return r; }
    if (format && (strstr(format, "[CRASH]") || strstr(format, "window closed") || strstr(format, "HalReturnToFirmware"))) {
        char line[300];
        va_list c2; va_copy(c2, copy);
        vsnprintf(line, sizeof line, format, c2);
        va_end(c2);
        line[strcspn(line, "\r\n")] = 0;
        logf_("game: %s", line);     /* why the game ended, for a report */
    }
    if (format && strstr(format, "window closed")) {
        /* The game is closing and will end itself in a moment (TerminateProcess: no clean-up runs after
         * it). The worker stops speech, since Prism must only be used from one thread; wait for it. */
        InterlockedExchange(&g_closing, 1);
        SetEvent(g_wake);
        if (g_closed) WaitForSingleObject(g_closed, 1000);
        va_end(copy);
        return r;
    }
    if (format && format[0]) {
        const char *f = format;
        while (*f == ' ') f++;
        if (!strncmp(f, "[FUNCCALL] %s", 13)) {
            const char *s = va_arg(copy, const char *);
            post(EV_FUNCCALL, s);
        } else if (!strncmp(f, "[FILE] %s (disp %u opts", 23)) {
            const char *s = va_arg(copy, const char *);
            if (s && (strstr(s, "\\movies\\") || strstr(s, "\\MOVIES\\"))) post(EV_MOVIE, s);
            else if (s) post(EV_FILE, s);
        } else if (!strncmp(f, "[SCENE] loading %s", 18)) {
            const char *s = va_arg(copy, const char *);
            post(EV_SCENE, s);
        }
    }
    va_end(copy);
    return r;
}

static struct { void **slot; void *original; } g_slots[16];   /* to put back when the mod is unloaded */
static int g_nslots;

static int hook_import(HMODULE module, const char *dll, const char *name, void *hook, void **original)
{
    BYTE *base = (BYTE *)module;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return 0;
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress); d->Name; d++) {
        if (_stricmp((const char *)(base + d->Name), dll)) continue;
        IMAGE_THUNK_DATA *names = (IMAGE_THUNK_DATA *)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA *slots = (IMAGE_THUNK_DATA *)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, slots++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            IMAGE_IMPORT_BY_NAME *n = (IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData);
            if (strcmp((const char *)n->Name, name)) continue;
            DWORD old;
            VirtualProtect(&slots->u1.Function, sizeof(void *), PAGE_READWRITE, &old);
            *original = (void *)slots->u1.Function;
            if (g_nslots < 16) { g_slots[g_nslots].slot = (void **)&slots->u1.Function; g_slots[g_nslots++].original = *original; }
            slots->u1.Function = (ULONG_PTR)hook;
            if (hook == (void *)hook_vfprintf) g_vfprintf_slot = &slots->u1.Function;
            VirtualProtect(&slots->u1.Function, sizeof(void *), old, &old);
            return 1;
        }
    }
    return 0;
}

/* ---- the game's symbols (defjam_recomp.map) and its memory ------------------------------------- */

typedef struct Sym { char name[64]; uint64_t addr; } Sym;
static Sym *g_syms; static int g_nsyms;

static void load_map(void)
{
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%sdefjam_recomp.map", g_dir);
    FILE *f = fopen(path, "r");
    if (!f) { logf_("map: %s not found", path); return; }
    static const char *want[] = {"g_xbox_mem_offset", "_tls_index", "_tls_start", "g_eax", "g_ecx", "g_esp",
                                 "sub_00045180", "sub_000DA8A0", "sub_0013B9A0", "sub_00087700", "sub_001DC908",
                                 "scene_launcher_request", "scene_launcher_playing", "scene_launcher_find", "dev_module_request", "dev_module_active", "dev_module_leave",
                                 "funccall_hook.printed", NULL};
    char line[1024];
    g_syms = (Sym *)calloc(64, sizeof(Sym));
    while (fgets(line, sizeof line, f)) {
        char seg[32], name[512]; unsigned long long addr;
        if (sscanf(line, " %31s %511s %llx", seg, name, &addr) != 3 || !strchr(seg, ':')) continue;
        for (int i = 0; want[i]; i++)
            if (!strcmp(name, want[i]) && g_nsyms < 64) {
                snprintf(g_syms[g_nsyms].name, sizeof g_syms[0].name, "%s", name);
                g_syms[g_nsyms++].addr = addr;
            }
    }
    fclose(f);
    logf_("map: %d symbols", g_nsyms);
}

static uint64_t sym(const char *name)
{
    for (int i = 0; i < g_nsyms; i++) if (!strcmp(g_syms[i].name, name)) return g_syms[i].addr;
    return 0;
}

static intptr_t *g_mem_offset;        /* &g_xbox_mem_offset */
static DWORD *g_tls_index;
static uint64_t g_tls_start, g_reg_esp, g_reg_eax, g_reg_ecx;

static uint8_t *guest(uint32_t va) { return (uint8_t *)((uintptr_t)va + *g_mem_offset); }
static uint32_t *reg(uint64_t var)    /* a register variable of the calling game thread */
{
    void **slots = (void **)__readgsqword(0x58);
    return (uint32_t *)((uint8_t *)slots[*g_tls_index] + (var - g_tls_start));
}

/* UTF-16 text in guest memory as UTF-8. */
static void guest_text16(uint32_t va, char *out, int cap)
{
    wchar_t w[512];
    int n = 0;
    while (va && n < 511) {
        uint16_t u = *(uint16_t *)guest(va + 2u * n);
        if (!u) break;
        w[n++] = u;
    }
    w[n] = 0;
    out[0] = 0;
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cap, NULL, NULL);
}

/* The game's string lookup (thiscall, one argument, the string's key; returns the text). */
typedef void (*guest_fn)(void);
static guest_fn g_lookup;
static int readable(uint32_t va);
static volatile LONG g_probe;
static uint64_t g_reg_edx, g_reg_ebx, g_reg_esi, g_reg_edi, g_reg_ebp;
/* Research: which register or stack slot holds the text key ("~CMN_YES") when a string is looked up. */
static void probe_slot(uint32_t key, const char *where, uint32_t v)
{
    for (int off = 0; off <= 8; off += 8) {
        uint32_t p = v + off;
        if (!((p >= 0x00010000u && p < 0x04000000u) || (p >= 0x80000000u && p < 0x84000000u))) continue;
        if (!readable(p) || !readable(p + 32)) continue;
        const uint8_t *c = guest(p);
        int n = 0;
        while (n < 40 && c[n] >= 32 && c[n] < 127) n++;
        if (n >= 3 && c[n] == 0 && (c[0] == '~' || (c[0] >= 'A' && c[0] <= 'Z')))
            logf_("probe %08X: %s -> +%d \"%.*s\"", key, where, off, n, (const char *)c);
    }
}
static void hook_lookup(void)
{
    uint32_t key = *(uint32_t *)guest(*reg(g_reg_esp) + 4);
    if (g_probe > 0) {
        InterlockedDecrement(&g_probe);
        const char *rn[] = {"eax", "ecx", "edx", "ebx", "esi", "edi", "ebp"};
        uint64_t rv[] = {g_reg_eax, g_reg_ecx, g_reg_edx, g_reg_ebx, g_reg_esi, g_reg_edi, g_reg_ebp};
        for (int i = 0; i < 7; i++) if (rv[i]) probe_slot(key, rn[i], *reg(rv[i]));
        uint32_t sp = *reg(g_reg_esp);
        for (uint32_t o = 0; o < 0x200; o += 4) {
            char w[24]; snprintf(w, sizeof w, "esp+%X", o);
            if (readable(sp + o)) probe_slot(key, w, *(uint32_t *)guest(sp + o));
        }
    }
    /* The text key ("~CMN_YES") the game is translating, when a text field asks: kept with the words. */
    uint32_t keyname = *(uint32_t *)guest(*reg(g_reg_esp) + 8);
    g_lookup();
    uint32_t text = *reg(g_reg_eax);
    if (g_closing) return;
    /* The same string asked for again within a moment is the same thing on screen, fetched twice. */
    static struct { uint32_t key; DWORD at; } recent[256];
    static LONG lock;
    DWORD now = GetTickCount();
    while (InterlockedExchange(&lock, 1)) Sleep(0);
    int i, fresh = 1, oldest = 0;
    for (i = 0; i < 256; i++) {
        if (recent[i].key == key && now - recent[i].at < 400) { fresh = 0; recent[i].at = now; break; }
        if (recent[i].at < recent[oldest].at) oldest = i;
    }
    if (fresh) { recent[oldest].key = key; recent[oldest].at = now; }
    InterlockedExchange(&lock, 0);
    if (!fresh || !text) return;
    Event *e = (Event *)calloc(1, sizeof *e);
    e->kind = EV_STRING;
    e->key = key;
    e->at = now;
    guest_text16(text, e->text, sizeof e->text);
    if (keyname >= 0x80000000u && keyname < 0x84000000u && readable(keyname) && readable(keyname + 63) && *guest(keyname) == '~') {
        const char *k = (const char *)guest(keyname);
        int n = 0;
        while (n < 63 && k[n] > 32 && k[n] < 127) n++;
        if (!k[n]) memcpy(e->name, k, n);
    }
    EnterCriticalSection(&g_ev_lock);
    if (g_ev_tail) g_ev_tail->next = e; else g_ev_head = e;
    g_ev_tail = e;
    LeaveCriticalSection(&g_ev_lock);
    SetEvent(g_wake);
}

/* The movie player's clock (sub_0013B9A0 returns the playing position in ms, once a frame). */
static guest_fn g_movie_clock_fn;
static volatile LONG g_movie_ms = -1;
static volatile DWORD g_movie_ms_at;
static void hook_movie_clock(void)
{
    g_movie_clock_fn();
    g_movie_ms = (LONG)*reg(g_reg_eax);
    g_movie_ms_at = GetTickCount();
}

/* ---- descriptions ------------------------------------------------------------------------------ */

typedef struct Line { double at; char text[600]; } Line;
static Line g_lines[400];
static int g_nlines, g_next;
static DWORD g_started;
static char g_playing[64];
static double g_offset;
static int g_follow_movie, g_movie_locked;
static DWORD g_text_busy_until;      /* the game's own text is probably still being spoken until then */

static int descriptions_enabled(void);
static void rec_scene(const char *name);
static void on_file(const char *path);
static void rec_stop_scene(void);
static void stop_description(const char *why)
{
    if (g_playing[0] && g_next < g_nlines) logf_("description %s stopped (%s)", g_playing, why);
    g_nlines = g_next = 0;
    g_playing[0] = 0;
}

/* When each line of a scene's dialogue is spoken (the game's subtitle files, assets/subtitle.viv,
   in 30ths of a second): dialogue.txt, "<scene> <start> <end>" in seconds. A description line that falls
   on a line of dialogue waits for it to end, up to a second and a half. */
static struct { char scene[12]; float from, to; } g_dlg[512];
static int g_ndlg, g_dlg_loaded;
static void load_dialogue(void)
{
    if (g_dlg_loaded) return;
    g_dlg_loaded = 1;
    char path[MAX_PATH], line[128]; snprintf(path, sizeof path, "%sdialogue.txt", g_access);
    FILE *f = fopen(path, "r");
    while (f && fgets(line, sizeof line, f) && g_ndlg < 512)
        if (sscanf(line, "%11s %f %f", g_dlg[g_ndlg].scene, &g_dlg[g_ndlg].from, &g_dlg[g_ndlg].to) == 3) g_ndlg++;
    if (f) fclose(f);
}
static double dialogue_until(const char *scene, double t)   /* end of the dialogue line at t, or 0 */
{
    for (int i = 0; i < g_ndlg; i++)
        if (!strcmp(g_dlg[i].scene, scene) && t >= g_dlg[i].from - 0.2 && t < g_dlg[i].to) return g_dlg[i].to;
    return 0;
}

/* access\descriptions\<name>.txt: "<seconds> <words>" a line; # starts a comment. */
static int start_description(const char *name)
{
    char path[MAX_PATH], line[800];
    stop_description("another started");
    g_offset = 0;
    snprintf(path, sizeof path, "%sdescriptions\\%s.txt", g_access, name);
    rec_stop_scene();
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) {   /* none yet: keep pictures to write one from */
        logf_("no description for %s", name);
        rec_scene(name);
        return 0;
    }
    if (!descriptions_enabled()) { logf_("description %s: turned off in the mod menu", name); return 0; }
    FILE *f = fopen(path, "r");
    if (!f) { logf_("no description for %s", name); return 0; }
    while (fgets(line, sizeof line, f) && g_nlines < 400) {
        char *p = line, *end;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || *p == '\r' || !*p) continue;
        if (!strncmp(p, "offset", 6)) { g_offset = strtod(p + 6, NULL); continue; }
        double at = strtod(p, &end);
        if (end == p) continue;
        while (*end == ' ' || *end == '\t') end++;
        size_t n = strcspn(end, "\r\n");
        if (!n) continue;
        g_lines[g_nlines].at = at;
        snprintf(g_lines[g_nlines].text, sizeof g_lines[0].text, "%.*s", (int)n, end);
        g_nlines++;
    }
    fclose(f);
    g_next = 0;
    g_started = GetTickCount();
    snprintf(g_playing, sizeof g_playing, "%s", name);
    logf_("description %s: %d lines", name, g_nlines);
    return 1;
}

static void tick_description(void)
{
    if (!g_playing[0]) return;
    DWORD t = GetTickCount();
    double now = (t - g_started) / 1000.0;
    const char *clock = "time";
    if (g_follow_movie) {
        /* Once the new movie's clock is seen running from its start, it is the time: a late start,
         * a pause or a stutter in the movie moves the descriptions with it. */
        LONG ms = g_movie_ms;
        int fresh = ms >= 0 && t - g_movie_ms_at < 400;
        if (fresh && !g_movie_locked && ms < 3000 && t - g_started < 6000) g_movie_locked = 1;
        if (g_movie_locked) {
            if (!fresh) return;                  /* paused or between frames: wait */
            now = ms / 1000.0;
            clock = "movie";
        } else if (t - g_started < 1500) {
            return;                              /* give the movie a moment to start its clock */
        }
    }
    load_dialogue();
    while (g_next < g_nlines && g_lines[g_next].at + g_offset <= now) {
        double due = g_lines[g_next].at + g_offset, until = dialogue_until(g_playing, now);
        if (until > now && now - due < 1.5) break;      /* someone is talking: wait for the end of the line */
        /* A line waits for the one before it to finish (lines cut short were hard to follow), and the
         * game's own words (cast names, messages) are never cut off. Only a scene's first line may cut
         * off what was being said before it. */
        int interrupt = g_next == 0 && t >= g_text_busy_until;
        logf_("description %s at %.2fs (%s clock): line %d", g_playing, now, clock, g_next);
        say(g_lines[g_next].text, interrupt);
        g_next++;
    }
    if (g_next >= g_nlines) g_playing[0] = 0;
}

/* ---- menus drawn as pictures: the movie clips that change frame with the highlight ---------------- */

/* A Flash movie clip in the game's heap: its vtable, -1, and at +0x18 the frame it shows. */
#define CLIP_VTABLE 0x002BFF0Cu
static uint32_t g_clip[8192];
static int32_t g_clip_frame[8192];
static int g_nclip;
static DWORD g_menu_check_at, g_screen_at;
static char g_screen[128];
/* The game names one screen with different letter cases ("story/msgCentr.swf", "story/msgcentr.swf"). */
static const char *stristr(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    for (; *hay; hay++) if (!_strnicmp(hay, needle, n)) return hay;
    return n ? NULL : hay;
}
static DWORD g_table_said_at;           /* an item was described from items.txt */
static DWORD g_current_at;
static char g_current_item[256];        /* the item said last, for "can't go further" */

static int readable(uint32_t va)
{
    MEMORY_BASIC_INFORMATION mbi;
    return VirtualQuery(guest(va), &mbi, sizeof mbi) && mbi.State == MEM_COMMIT &&
           (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE));
}

static void scan_clips(void)
{
    g_nclip = 0;
    for (uint32_t page = 0x81000000u; page < 0x84000000u; page += 0x10000) {
        if (!readable(page)) continue;
        uint32_t *w = (uint32_t *)guest(page);
        for (uint32_t i = 0; i + 1 < 0x4000 && g_nclip < 8192; i++)
            if (w[i] == CLIP_VTABLE && w[i + 1] == 0xFFFFFFFFu && i + 6 < 0x4000) {
                g_clip[g_nclip] = page + i * 4;
                g_clip_frame[g_nclip++] = (int32_t)w[i + 6];
            }
    }
}

/* The menu table (access\menus.txt): a [screen] line, then "<item number>=<words>". */
static char g_menu_items[64][400];
static int g_menu_count, g_menu_start;

static void load_menu(const char *screen)
{
    char path[MAX_PATH], line[600];
    snprintf(path, sizeof path, "%smenus.txt", g_access);
    g_menu_count = 0;
    g_menu_start = -1;
    FILE *f = fopen(path, "r");
    int in = 0;
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '[') { char *e = strchr(line, ']'); if (e) *e = 0; in = !_stricmp(line + 1, screen); continue; }
        if (!in || line[0] == '#') continue;
        if (!strncmp(line, "start=", 6)) { g_menu_start = atoi(line + 6); continue; }
        int n; char *eq = strchr(line, '=');
        if (!eq || sscanf(line, "%d", &n) != 1 || n < 0 || n >= 64) continue;
        snprintf(g_menu_items[n], sizeof g_menu_items[0], "%s", eq + 1);
        if (n + 1 > g_menu_count) g_menu_count = n + 1;
    }
    if (f) fclose(f);
}

static void check_menu(void)
{
    if (!g_nclip) { scan_clips(); logf_("menu: %d clips", g_nclip); return; }
    int votes[64] = {0}, changed = 0;
    for (int i = 0; i < g_nclip; i++) {
        uint32_t *w = (uint32_t *)guest(g_clip[i]);
        if (w[0] != CLIP_VTABLE) continue;
        int32_t f = (int32_t)w[6];
        if (f != g_clip_frame[i]) {
            changed++;
            if (f >= 0 && f < 64) votes[f]++;
            g_clip_frame[i] = f;
        }
    }
    int best = -1;
    for (int v = 0; v < 64; v++) if (votes[v] && (best < 0 || votes[v] > votes[best])) best = v;
    logf_("menu: %d clips changed, item %d (%d votes)", changed, best, best >= 0 ? votes[best] : 0);
    if (best >= 0 && best < g_menu_count && g_menu_items[best][0]) {
        say(g_menu_items[best], 1);
        snprintf(g_current_item, sizeof g_current_item, "%s", g_menu_items[best]); g_current_at = GetTickCount();
    }
    /* New clips may have been made since the scan (a sub-menu opening): look again next time. */
    if (!changed) g_nclip = 0;
}



/* ---- data tables: access\creator.txt ("<key> = <words>") and access\items.txt ([screen] name=words) ---- */

static int table_lookup(const char *file, const char *key, char *out, int cap)
{
    char path[MAX_PATH], line[700];
    snprintf(path, sizeof path, "%s%s", g_access, file);
    FILE *f = fopen(path, "r");
    out[0] = 0;
    size_t kn = strlen(key);
    while (f && fgets(line, sizeof line, f)) {
        if (line[0] == '#') continue;
        if (!strncmp(line, key, kn) && !strncmp(line + kn, " = ", 3)) {
            snprintf(out, cap, "%.*s", (int)strcspn(line + kn + 3, "\r\n"), line + kn + 3);
            break;
        }
    }
    if (f) fclose(f);
    return out[0] != 0;
}

static int item_lookup(const char *screen, const char *name, char *out, int cap)
{
    char path[MAX_PATH], line[700];
    snprintf(path, sizeof path, "%sitems.txt", g_access);
    FILE *f = fopen(path, "r");
    int in = 0;
    out[0] = 0;
    size_t nn = strlen(name);
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '[') { char *e = strchr(line, ']'); if (e) *e = 0; in = !_stricmp(line + 1, screen); continue; }
        if (in && !strncmp(line, name, nn) && line[nn] == '=') { snprintf(out, cap, "%s", line + nn + 1); break; }
    }
    if (f) fclose(f);
    return out[0] != 0;
}

/* The sketch artist's choices, as the game reports them, and what each row shows now. */
static char g_part_words[32][300];       /* by part; 30 is hair colour */
static char g_value_words[300];          /* said shortly, unless a row move says it with its row */
static DWORD g_value_at;

/* The crib's four shops (clothes, barber, tattoos, jewellery): grids of pictures read by check_shop_grid. */
static int is_shop_screen(void)
{
    return stristr(g_screen, "clothing") || stristr(g_screen, "barber") || stristr(g_screen, "tattoo") || stristr(g_screen, "jewel");
}

static void creator_value(int part, const char *key)
{
    char words[300];
    if (!table_lookup("creator.txt", key, words, sizeof words)) {
        /* The clothes shop picks parts too, and shows their names itself: nothing to say for it. */
        if (is_shop_screen()) {
            logf_("creator: %s (in a shop, not said)", key); return;
        }
        snprintf(words, sizeof words, "option %s", strrchr(key, ' ') + 1);
    }
    if (part >= 0 && part < 32) snprintf(g_part_words[part], sizeof g_part_words[0], "%s", words);
    snprintf(g_value_words, sizeof g_value_words, "%s", words);
    g_value_at = GetTickCount();
    logf_("creator: %s -> %s", key, words);
}

static int label_part(const char *label)
{
    static const struct { const char *label; int part; } map[] = {
        {"BODY TYPE", 0}, {"SKIN TONE", 1}, {"FACIAL SHAPE", 5}, {"SHAPE", 6}, {"COLOR", 7},
        {"FACIAL HAIR", 21}, {"HAIR COLOR", 30}, {"HAIR", 20}, {NULL, 0}};
    for (int i = 0; map[i].label; i++) if (!strncmp(label, map[i].label, strlen(map[i].label))) {
        const char *rest = label + strlen(map[i].label);
        if (!*rest || *rest == ':' || *rest == ' ') return map[i].part;
    }
    return -1;
}

/* ---- lists drawn as pictures: numbered items (option0, menuItem3 ...) and a highlight on the chosen row
 *
 * A placed object in the Flash display list: vtable, flags, ?, its name (a string record), its matrix
 * (x at +0x20, y at +0x24), its parent at +0x4C and what it shows at +0x50. A text field shows a
 * string record at +0x18: its text, or a key ("~CMN_YES") the game translates. A list is a set of
 * siblings named <word><number>; its highlight is a named sibling that sits on one of their rows. */
#define PLACED_VTABLE 0x002BEC88u
#define TEXT_VTABLE 0x002BFF3Cu
typedef struct Placed { uint32_t va, parent, shows; float x, y; int item; char name[32]; } Placed;
static Placed g_placed[6000];
static int g_nplaced;

/* Words for a text key, learned when the game translates it. */
static struct { char key[64]; char text[256]; } g_keys[4096];
static int g_nkeys;

/* Learned words are kept in keys.txt, so a screen reads right the first time it is drawn, even after a reload
   (the game fetches an item's words only just after drawing it). */
static void learn_key_(const char *key, const char *text, int save)
{
    int i;
    for (i = 0; i < g_nkeys; i++) if (!strcmp(g_keys[i].key, key)) break;
    if (i < g_nkeys && !strcmp(g_keys[i].text, text)) return;
    if (i == g_nkeys) { if (g_nkeys >= 4096) return; g_nkeys++; }
    snprintf(g_keys[i].key, sizeof g_keys[0].key, "%s", key);
    snprintf(g_keys[i].text, sizeof g_keys[0].text, "%s", text);
    if (save && g_access[0] && !strchr(text, '\n')) {
        char path[MAX_PATH]; snprintf(path, sizeof path, "%skeys.txt", g_access);
        FILE *f = fopen(path, "a");
        if (f) { fprintf(f, "%s\t%s\n", key, text); fclose(f); }
    }
}
static void learn_key(const char *key, const char *text) { learn_key_(key, text, 1); }

/* All the game's own text (its US English table, misc.viv cmusen.loc), by the hash the game files it under:
   djb2 from 5381 over the key without its "~", the closing zero included (sub_000CAA30). strings.txt. */
static struct { uint32_t hash; char *text; } *g_strs;
static int g_nstrs;
static uint32_t key_hash(const char *k)
{
    uint32_t h = 5381;
    for (;; k++) { h = h * 33 + (uint32_t)(int32_t)(signed char)*k; if (!*k) break; }
    return h;
}
static void load_strings(void)
{
    char path[MAX_PATH]; snprintf(path, sizeof path, "%sstrings.txt", g_access);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    static char line[2048];
    int cap = 4096;
    g_strs = calloc(cap, sizeof *g_strs);
    while (g_strs && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *t = strchr(line, '\t');
        if (!t || g_nstrs >= cap) continue;
        *t = 0;
        g_strs[g_nstrs].hash = (uint32_t)strtoul(line, NULL, 16);
        g_strs[g_nstrs].text = _strdup(t + 1);
        g_nstrs++;
    }
    fclose(f);
    logf_("text: %d of the game's strings loaded", g_nstrs);
}
static const char *string_by_hash(uint32_t h)
{
    int lo = 0, hi = g_nstrs - 1;           /* strings.txt is sorted by hash */
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (g_strs[mid].hash == h) return g_strs[mid].text;
        if (g_strs[mid].hash < h) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}
/* Fighters (fighter.xml coreID -> the ID our tables use -> name) and the game's loading-screen tips by
   fighter ID and by a word of the venue's name: fighters.txt, tips.txt. */
static char g_venue_line[600];             /* the venue last read on a venue chooser */
static struct { int core, id; char name[48]; } g_fighters[160];
static int g_nfighters;
static struct { char key[24]; char *text; } g_tips[128];
static int g_ntips;
static void load_tables(void)
{
    char path[MAX_PATH], line[1024];
    snprintf(path, sizeof path, "%sfighters.txt", g_access);
    FILE *f = fopen(path, "r");
    while (f && fgets(line, sizeof line, f) && g_nfighters < 160) {
        line[strcspn(line, "\r\n")] = 0;
        char *a = strchr(line, '\t'), *b = a ? strchr(a + 1, '\t') : NULL;
        if (!b) continue;
        g_fighters[g_nfighters].core = atoi(line); g_fighters[g_nfighters].id = atoi(a + 1);
        snprintf(g_fighters[g_nfighters].name, sizeof g_fighters[0].name, "%s", b + 1);
        g_nfighters++;
    }
    if (f) fclose(f);
    snprintf(path, sizeof path, "%stips.txt", g_access);
    f = fopen(path, "rb");
    while (f && fgets(line, sizeof line, f) && g_ntips < 128) {
        line[strcspn(line, "\r\n")] = 0;
        char *t = strchr(line, '\t');
        if (!t) continue;
        *t = 0;
        snprintf(g_tips[g_ntips].key, sizeof g_tips[0].key, "%s", line);
        g_tips[g_ntips].text = _strdup(t + 1);
        g_ntips++;
    }
    if (f) fclose(f);
    logf_("tables: %d fighters, %d tips", g_nfighters, g_ntips);
}
static const char *fighter_tip(int id)
{
    char k[24]; snprintf(k, sizeof k, "F%d", id);
    for (int i = 0; i < g_ntips; i++) if (!strcmp(g_tips[i].key, k)) return g_tips[i].text;
    return NULL;
}
static const char *venue_tip(const char *venue)
{
    char low[600]; int n = 0;
    for (; venue[n] && n < 599; n++) low[n] = (char)tolower((unsigned char)venue[n]);
    low[n] = 0;
    if (strstr(low, "roadhouse")) strcat(low, " limit");     /* the Story map's name for The Limit */
    for (int i = 0; i < g_ntips; i++) if (g_tips[i].key[0] == 'V' && strstr(low, g_tips[i].key + 1)) return g_tips[i].text;
    return NULL;
}
/* The Story map names some venues only by their district ("SHOP DISTRICT"): the game's description of
   each one says which it is. */
static const char *venue_from_desc(const char *desc)
{
    static const char *map[][2] = {
        {"Roadhouse bar", "The Limit"}, {"Basement fight club", "The Foundation"}, {"Jamaican hotspot", "Babylon"},
        {"D-Mob's boxing club", "Club 357"}, {"Crow's cage club", "Club Murder"}, {"Dark subway platform", "125th Street Station"},
        {"construction yard", "The Pit"}, {"Auto wrecker", "Hunt's Point Scrapyard"}, {"Seventh Heaven", "7th Heaven"}, {"gentlemen", "7th Heaven"}, {"chain link fences", "The Gauntlet"}, {"The Gauntlet plays host", "The Gauntlet"},
        {"Triad-owned", "The Dragon House"}, {"Underground parkade", "Gun Hill Garage"}, {"Club 357 plays host", "Club 357"},
        {"Headquarters for Crow", "Crow's office"},
        {"warehouse hideaway", "Red Hook Tire Co."}, {"stolen vehicles", "The Chop Shop"}, {"tournament at The Chopshop", "The Chop Shop"}, {"Rooftop party spot", "The Heights"},
        {"Neighborhood fight spot", "Syn Energy Power Plant"}, {"Crow's illegal boxing club", "The Red Room"},
    };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) if (strstr(desc, map[i][0])) return map[i][1];
    return NULL;
}
/* What can hurt you at a venue, said when the fight starts. */
static const char *venue_hazard(const char *venue)
{
    char low[600]; int n = 0;
    for (; venue[n] && n < 599; n++) low[n] = (char)tolower((unsigned char)venue[n]);
    low[n] = 0;
    if (strstr(low, "subway") || strstr(low, "125th")) return "Trains come through here: stay off the tracks.";
    if (strstr(low, "red hook") || strstr(low, "tire co")) return "A ring of fire closes in as the fight goes on.";
    return NULL;
}
static int fighter_by_core(int core, char *name, int cap)
{
    core %= 1000;                               /* coreID + 1000 x outfit */
    for (int i = 0; i < g_nfighters; i++)
        if (g_fighters[i].core == core) { if (name) snprintf(name, cap, "%s", g_fighters[i].name); return g_fighters[i].id; }
    return -1;
}

/* "~KEY": the words learned on screen, else the game's table */
static const char *key_text(const char *key)
{
    for (int k = 0; k < g_nkeys; k++) if (!strcmp(g_keys[k].key, key)) return g_keys[k].text;
    const char *t = string_by_hash(key_hash(key[0] == '~' ? key + 1 : key));
    if (t) learn_key_(key, t, 0);
    return t;
}

static void load_keys(void)
{
    char path[MAX_PATH], line[400]; snprintf(path, sizeof path, "%skeys.txt", g_access);
    FILE *f = fopen(path, "r");
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *t = strchr(line, '\t');
        if (t) { *t = 0; learn_key_(line, t + 1, 0); }
    }
    if (f) fclose(f);
}

static int heap_ok(uint32_t va, uint32_t len)
{
    return va >= 0x80000000u && va < 0x84000000u - len && readable(va) && readable(va + len - 1);
}

/* A string record: u16, u16 length, u16, u16, then the characters. */
static int record(uint32_t va, char *out, int cap)
{
    out[0] = 0;
    if (!heap_ok(va, 8)) return 0;
    uint16_t n = *(uint16_t *)guest(va + 2);
    if (!n || n >= cap || n > 400 || !heap_ok(va + 8, n)) return 0;
    const char *c = (const char *)guest(va + 8);
    for (int i = 0; i < n; i++) if ((unsigned char)c[i] < 32 && c[i] != '\r' && c[i] != '\n' && c[i] != '\t') return 0;
    memcpy(out, c, n);
    out[n] = 0;
    for (int i = 0; i < n; i++) if (out[i] == '\r' || out[i] == '\n' || out[i] == '\t') out[i] = ' ';   /* a name on two lines */
    return 1;
}

/* The number at the end of a name ("menuItem12" -> 12), or -1; *stem gets the length before it. */
static int trailing_number(const char *name, int *stem)
{
    int n = (int)strlen(name), i = n;
    while (i > 0 && name[i - 1] >= '0' && name[i - 1] <= '9') i--;
    *stem = i;
    return i < n && i > 0 ? atoi(name + i) : -1;
}

static void scan_placed(void)
{
    g_nplaced = 0;
    for (uint32_t page = 0x81000000u; page < 0x84000000u; page += 0x10000) {
        if (!readable(page)) continue;
        uint32_t *w = (uint32_t *)guest(page);
        for (uint32_t i = 0; i + 0x15 < 0x4000 && g_nplaced < 6000; i++) {
            if (w[i] != PLACED_VTABLE) continue;
            Placed *p = &g_placed[g_nplaced];
            char name[64] = "";
            /* Unnamed objects count too: text sits in them, and they carry their children's places. */
            /* A name that is not a string record means no name. */
            if (w[i + 3] && (!record(w[i + 3], name, sizeof name) || strlen(name) >= sizeof p->name)) name[0] = 0;
            if (w[i + 0x13] && (w[i + 0x13] < 0x80000000u || w[i + 0x13] >= 0x84000000u)) continue;
            if (w[i + 0x14] && (w[i + 0x14] < 0x80000000u || w[i + 0x14] >= 0x84000000u)) continue;
            p->va = page + i * 4;
            memcpy(&p->x, &w[i + 8], 4);
            memcpy(&p->y, &w[i + 9], 4);
            if (p->y != p->y || p->x != p->x) continue;
            p->parent = w[i + 0x13];
            p->shows = w[i + 0x14];
            snprintf(p->name, sizeof p->name, "%s", name);
            int stem;
            p->item = name[0] ? trailing_number(name, &stem) : -1;
            g_nplaced++;
        }
    }
}

static int g_untranslated;             /* a key was said as itself: its words had not been fetched yet */
static int text_of(Placed *c, char *out, int cap)
{
    if (!heap_ok(c->shows, 0x20)) return 0;
    uint32_t *t = (uint32_t *)guest(c->shows);
    if (t[0] != TEXT_VTABLE || t[1] != 0xFFFFFFFFu) return 0;
    char text[2048];
    if (!record(t[6], text, sizeof text)) return 0;
    char *a = text;
    while (*a == ' ' || *a == '_') a++;
    if (!*a) return 0;
    if (a[0] == '!' && a[1]) {
        /* A text built from a template: "!sGYM_COST^2500" is ~GYM_COST ("COST: %s") with 2500, "!vKEY^2"
           the same with a number, "!~KEY : 0" the key's text followed by the rest. */
        char key[96] = "~", args[8][64]; int na = 0;
        const char *k0 = a[1] == '~' ? a + 2 : a + 2, *k1 = k0;
        while (*k1 && *k1 != '^' && *k1 != ' ') k1++;
        snprintf(key + 1, sizeof key - 1, "%.*s", (int)(k1 - k0), k0);
        const char *rest = k1;
        if (*rest == '^') {
            const char *q = rest + 1;
            while (*q && na < 8) {
                const char *e = strchr(q, '^');
                size_t L = e ? (size_t)(e - q) : strlen(q);
                snprintf(args[na++], sizeof args[0], "%.*s", (int)L, q);
                if (!e) break;
                q = e + 1;
            }
            rest = "";
        }
        const char *tmpl = key_text(key);
        if (!tmpl) {
            g_untranslated = 1;
            if (na) {                                   /* the template is not known yet: its values alone */
                int n = 0;
                for (int i = 0; i < na && n < cap; i++) n += snprintf(out + n, cap - n, "%s%s", i ? ", " : "", args[i]);
                return 1;
            }
            const char *u = strchr(key, '_');
            int n = snprintf(out, cap, "%s", u ? u + 1 : key + 1);
            if (n < cap) snprintf(out + n, cap - n, "%s", rest);
            for (char *q = out; *q; q++) if (*q == '_') *q = ' ';
            return 1;
        }
        int n = 0, ai = 0;
        for (const char *q = tmpl; *q && n < cap - 1; q++) {
            if (q[0] == '%' && q[1] && strchr("sdiu", q[1])) {
                n += snprintf(out + n, cap - n, "%s", ai < na ? args[ai] : "");
                ai++; q++;
                if (n >= cap) { n = cap - 1; break; }
            } else out[n++] = *q;
        }
        out[n] = 0;
        if (*rest && n < cap) snprintf(out + n, cap - n, "%s", rest);
        return 1;
    }
    if (a[0] == '~') {
        const char *t = key_text(a);
        if (t) { snprintf(out, cap, "%s", t); return 1; }
        /* Not translated yet: the key, as words ("~CMN_YES" -> "YES"). */
        g_untranslated = 1;
        const char *u = strchr(a, '_');
        snprintf(out, cap, "%s", u ? u + 1 : a + 1);
        for (char *q = out; *q; q++) if (*q == '_') *q = ' ';
        return 1;
    }
    snprintf(out, cap, "%s", a);
    return 1;
}

/* What an item says: the topmost text inside it (a row's label or a player's name). */
static int item_words(uint32_t item, char *out, int cap, int depth)
{
    Placed *best = NULL; char best_text[256] = "";
    for (int i = 0; i < g_nplaced; i++) {
        Placed *c = &g_placed[i];
        if (c->parent != item) continue;
        char t[256];
        if (text_of(c, t, sizeof t) && (!best || c->y < best->y)) { best = c; snprintf(best_text, sizeof best_text, "%s", t); }
    }
    if (best) { snprintf(out, cap, "%s", best_text); return 1; }
    if (depth < 3)
        for (int i = 0; i < g_nplaced; i++)
            if (g_placed[i].parent == item && item_words(g_placed[i].va, out, cap, depth + 1)) return 1;
    return 0;
}

/* The game's names for the thing that marks the chosen row ("hilite" in lists, "button" in message boxes). */
static int is_highlight(const char *name)
{
    static const char *words[] = {"hilite", "highlight", "button", "cursor", "focus", "selector", "select", NULL};
    char low[32];
    int n = 0;
    for (; name[n] && n < 31; n++) low[n] = (char)tolower((unsigned char)name[n]);
    low[n] = 0;
    for (int i = 0; words[i]; i++) if (strstr(low, words[i])) return 1;
    /* The sketch artist's choice mark: m14x, the X beside the chosen answer. */
    if (low[0] == 'm' && n >= 3 && low[n - 1] == 'x') {
        int k = 1;
        while (k < n - 1 && low[k] >= '0' && low[k] <= '9') k++;
        if (k == n - 1 && k > 1) return 1;
    }
    return 0;
}

/* For an empty marker (the options screen's highLightPos3): the row beside it. Its label is the leftmost
 * text on the row; a choice of buttons gives the chosen one's text (its inner "button" clip shows an odd
 * frame when chosen), a slider its percentage. */
static int chosen_button(uint32_t holder)
{
    for (int i = 0; i < g_nplaced; i++) {
        Placed *b = &g_placed[i];
        if (b->parent != holder || strcmp(b->name, "button") || !heap_ok(b->shows, 0x1C)) continue;
        uint32_t *c = (uint32_t *)guest(b->shows);
        if (c[0] == CLIP_VTABLE && c[1] == 0xFFFFFFFFu) return (int)(c[6] & 1);
    }
    return 0;
}

static int row_words(Placed *mark, char *out, int cap)
{
    Placed *label = NULL; char label_text[256] = "", value[256] = "";
    float top = mark->y - 16.0f, bottom = mark->y - 4.0f;
    for (int i = 0; i < g_nplaced; i++) {
        Placed *c = &g_placed[i];
        if (c->parent != mark->parent || c->y < top || c->y > bottom) continue;
        char t[256];
        if (text_of(c, t, sizeof t) && (!label || c->x < label->x)) { label = c; snprintf(label_text, sizeof label_text, "%s", t); }
    }
    if (!label) return 0;
    for (int i = 0; i < g_nplaced && !value[0]; i++) {
        Placed *c = &g_placed[i];
        if (c->parent != mark->parent || c->y < top || c->y > bottom || c == label) continue;
        if (chosen_button(c->va)) {
            /* The text nearest the chosen button. */
            Placed *nearest = NULL;
            for (int j = 0; j < g_nplaced; j++) {
                Placed *t = &g_placed[j];
                char w[256];
                if (t->parent != mark->parent || t == label || t->y < top || t->y > bottom || !text_of(t, w, sizeof w)) continue;
                if (!nearest || fabsf(t->x - c->x) < fabsf(nearest->x - c->x)) { nearest = t; snprintf(value, sizeof value, "%s", w); }
            }
        } else {
            for (int j = 0; j < g_nplaced; j++)       /* a slider's "86%" */
                if (g_placed[j].parent == c->va && !strcmp(g_placed[j].name, "percentText")) text_of(&g_placed[j], value, sizeof value);
        }
    }
    snprintf(out, cap, value[0] ? "%s, %s" : "%s", label_text, value);
    return 1;
}



/* For an empty slot with its words beside it (the sketch artist's answers): the text lines from its top
 * to just above the next slot, top to bottom, numbering left out. */
static int beside_words(Placed *slot, char *out, int cap)
{
    Placed *t[8]; char w[8][256]; int n = 0;
    for (int i = 0; i < g_nplaced && n < 8; i++) {
        Placed *c = &g_placed[i];
        if (c->parent != slot->parent || c->y < slot->y - 2.0f || c->y > slot->y + 32.0f || c->x <= slot->x) continue;
        if (!text_of(c, w[n], sizeof w[0])) continue;
        const char *q = w[n];
        while (*q >= '0' && *q <= '9') q++;
        if (*q == '.' && !q[1]) continue;
        t[n++] = c;
    }
    if (!n) return 0;
    for (int a = 0; a < n; a++)
        for (int b = a + 1; b < n; b++)
            if (t[b]->y < t[a]->y) { Placed *pt = t[a]; t[a] = t[b]; t[b] = pt; char tmp[256]; memcpy(tmp, w[a], 256); memcpy(w[a], w[b], 256); memcpy(w[b], tmp, 256); }
    out[0] = 0;
    for (int a = 0; a < n; a++) {
        if (a) strncat(out, " ", cap - strlen(out) - 1);
        strncat(out, w[a], cap - strlen(out) - 1);
    }
    return 1;
}


/* A highlight sitting on its words (a box's YES and NO): the text nearest it, within 25 units. */
static int nearest_words(Placed *h, char *out, int cap)
{
    Placed *best = NULL; float bd = 25.0f;
    char w[256];
    for (int i = 0; i < g_nplaced; i++) {
        Placed *c = &g_placed[i];
        if (c->parent != h->parent || c == h || !text_of(c, w, sizeof w)) continue;
        float d = sqrtf((c->x - h->x) * (c->x - h->x) + (c->y - h->y) * (c->y - h->y));
        if (d < bd) { bd = d; best = c; snprintf(out, cap, "%s", w); }
    }
    return best != NULL;
}

/* A highlight bar over a row of a form (the sketch artist's "hilite"): the words on its row, numbering
 * left out, then the row's current choice when the game has reported it. */
static int bar_row_words(Placed *h, char *out, int cap)
{
    Placed *t[16]; char w[16][256]; int n = 0;
    for (int i = 0; i < g_nplaced && n < 16; i++) {
        Placed *c = &g_placed[i];
        if (c->parent != h->parent || c == h || fabsf(c->y - (h->y + 2.0f)) > 8.0f) continue;
        if (!text_of(c, w[n], sizeof w[0])) continue;
        const char *q = w[n];
        while (*q >= '0' && *q <= '9') q++;
        if (*q == '.' && !q[1]) continue;          /* "1." */
        if (!strcmp(w[n], ">") || !strcmp(w[n], "<")) continue;
        t[n++] = c;
    }
    if (!n) return 0;
    for (int a = 0; a < n; a++)                      /* left to right */
        for (int b = a + 1; b < n; b++)
            if (t[b]->x < t[a]->x) { Placed *pt = t[a]; t[a] = t[b]; t[b] = pt; char tmp[256]; memcpy(tmp, w[a], 256); memcpy(w[a], w[b], 256); memcpy(w[b], tmp, 256); }
    out[0] = 0;
    for (int a = 0; a < n; a++) {
        if (a) strncat(out, " ", cap - strlen(out) - 1);
        strncat(out, w[a], cap - strlen(out) - 1);
    }
    int part = label_part(w[0]);
    if (part >= 0 && g_part_words[part][0]) {
        size_t len = strlen(out);
        if (len && out[len - 1] == ':') out[--len] = 0;
        char *sel = strstr(out, " (select one)");
        if (sel) *sel = 0;
        strncat(out, ": ", cap - strlen(out) - 1);
        strncat(out, g_part_words[part], cap - strlen(out) - 1);
    }
    return 1;
}

/* Highlights seen before (their row), so only one that moves is said. */
static struct { uint32_t va; float x, y; DWORD seen; char words[256]; int said_on; } g_marks[64];
static int g_screen_serial = 1;        /* counts screens, so a list is introduced once on each */
static uint32_t g_screen_loads;         /* screens loaded (not boxes shown) */
static int g_nmarks;
static DWORD g_choice_until, g_choice_next;
static int g_choice_initial;            /* the next look is for a list that just appeared */

/* Groups of numbered items that light up themselves (the name keyboard's typerKey0..37): the one whose
 * picture shows a different frame from all the others is chosen. Only pictures being drawn count. */
static struct { uint32_t parent; char stem[32]; int index; int said_on; } g_groups[16];
static int g_ngroups;
static uint32_t g_name_field;            /* the name being typed, and what it said last */
static char g_name_text[64];

static int clip_frame(uint32_t shows, int *frame)
{
    if (!heap_ok(shows, 0x20)) return 0;
    uint32_t *c = (uint32_t *)guest(shows);
    if (c[0] != CLIP_VTABLE || c[1] != 0xFFFFFFFFu || !(c[7] & 0x08000000u)) return 0;
    *frame = (int32_t)c[6];
    return 1;
}

/* A highlight drawn inside a picture with no words (Choose Match Type's posters): the picture's name, looked
 * up in items.txt. "<name>.lock=<object>" names a padlock: while it shows, the item is said as locked. */
static uint32_t g_holder_va, g_holder_serial;
static int check_hilite_holder(int initial)
{
    for (int i = 0; i < g_nplaced; i++) {
        Placed *h = &g_placed[i];
        if (!is_highlight(h->name) || !h->parent) continue;
        int f;
        if (!clip_frame(h->shows, &f)) continue;
        Placed *holder = NULL;
        for (int j = 0; j < g_nplaced; j++) if (g_placed[j].va == h->parent) { holder = &g_placed[j]; break; }
        if (!holder || !holder->name[0]) continue;
        char words[600], key[48], lock[48];
        if (!item_lookup(g_screen, holder->name, words, sizeof words)) continue;
        snprintf(key, sizeof key, "%s.lock", holder->name);
        if (item_lookup(g_screen, key, lock, sizeof lock))
            for (int j = 0; j < g_nplaced; j++)
                if (!strcmp(g_placed[j].name, lock) && clip_frame(g_placed[j].shows, &f)) {
                    char *dot = strchr(words, '.');
                    char tmp[600];
                    if (dot) { snprintf(tmp, sizeof tmp, "%.*s, locked%s", (int)(dot - words), words, dot); snprintf(words, sizeof words, "%s", tmp); }
                    else strncat(words, ", locked", sizeof words - strlen(words) - 1);
                    break;
                }
        int moved = g_holder_va != holder->va;
        int intro = initial && g_holder_serial != g_screen_serial;
        if (!moved && !intro) return 0;
        g_holder_va = holder->va;
        g_holder_serial = g_screen_serial;
        logf_("choice: %s holds the highlight (%s)", holder->name, words);
        char line[700];
        snprintf(line, sizeof line, "%s", words);
        say(line, moved && !intro);
        snprintf(g_current_item, sizeof g_current_item, "%.*s", (int)sizeof g_current_item - 1, words); g_current_at = GetTickCount();
        g_table_said_at = GetTickCount();
        return 1;
    }
    return 0;
}

/* Choose Fighter: two grids of portraits (thumbBox0 for player 1, thumbBox1 for the other side). The lit
 * portrait shows a frame below 150 (the same picture dimmed is 149 frames on; 299 is a padlock). Names
 * come from items.txt ("fighter<frame>="), the fighting style from the panel's "styles" clip, whose one
 * child is named for the style. */
static Placed *placed_named(const char *name);
static int inner_text(uint32_t va, char *out, int cap);
static float abs_x(Placed *p)
{
    float x = 0;
    for (int depth = 0; p && depth < 16; depth++) {
        x += p->x;
        Placed *up = NULL;
        for (int k = 0; k < g_nplaced; k++) if (g_placed[k].va == p->parent) { up = &g_placed[k]; break; }
        p = up;
    }
    return x;
}
static void style_words(const char *name, char *out, int cap)
{
    int n = 0;
    for (const char *c = name; *c && n + 2 < cap; c++) {
        if (isupper((unsigned char)*c) && n) out[n++] = ' ';
        out[n++] = (char)tolower((unsigned char)*c);
    }
    out[n] = 0;
    if (!strcmp(out, "streetfighting")) snprintf(out, cap, "street fighting");
    else if (!strcmp(out, "kickboxing")) snprintf(out, cap, "kickboxing");
}
static int g_grid_frame[2] = {-1, -1};
static int g_outfit[2];
static uint32_t g_grid_serial;
static int check_fighter_grid(int initial)
{
    if (!stristr(g_screen, "chooseF")) return 0;
    if (initial && g_grid_serial != g_screen_serial) { g_grid_frame[0] = g_grid_frame[1] = -1; g_grid_serial = g_screen_serial; }
    /* the panels' styles, left to right */
    Placed *styles[2] = {NULL, NULL};
    for (int i = 0; i < g_nplaced; i++) {
        if (strcmp(g_placed[i].name, "styles")) continue;
        if (!styles[0]) styles[0] = &g_placed[i];
        else if (!styles[1]) styles[1] = &g_placed[i];
    }
    if (styles[0] && styles[1] && abs_x(styles[0]) > abs_x(styles[1])) { Placed *t = styles[0]; styles[0] = styles[1]; styles[1] = t; }
    int said = 0;
    char line[600] = "";
    for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < g_nplaced; i++) {
        Placed *g = &g_placed[i];
        if (strcmp(g->name, "thumbNails")) continue;
        Placed *box = NULL;
        for (int k = 0; k < g_nplaced; k++) if (g_placed[k].va == g->parent) { box = &g_placed[k]; break; }
        if (!box || strncmp(box->name, "thumbBox", 8)) continue;
        int side = atoi(box->name + 8);
        if (side != pass) continue;
        int lit = -1, lit_count = 0;
        for (int k = 0; k < g_nplaced; k++) {
            Placed *t = &g_placed[k];
            int f;
            if (t->parent != g->va || strncmp(t->name, "thumb", 5) || !clip_frame(t->shows, &f)) continue;
            if (f >= 1 && f <= 150) { lit = f; lit_count++; }
        }
        char custom[64] = "";
        if (lit_count == 0) {
            /* the player's own fighter (with a user ID) has a portrait of its own; its name is a text field */
            char nm[24];
            snprintf(nm, sizeof nm, "szFighterName%d", side);
            Placed *fn = placed_named(nm);
            if (fn && text_of(fn, custom, sizeof custom)) { lit = 1000; lit_count = 1; }
        }
        if (lit_count != 1 || lit == g_grid_frame[side]) continue;
        int first = g_grid_frame[side] < 0;
        g_grid_frame[side] = lit;
        char name[300], key[32], style[64] = "";
        snprintf(key, sizeof key, "fighter%d", lit);
        if (lit == 1000) snprintf(name, sizeof name, "%s, your fighter", custom);
        else if (lit == 150) snprintf(name, sizeof name, "Locked");
        else if (!item_lookup(g_screen, key, name, sizeof name)) snprintf(name, sizeof name, "Fighter %d", lit);
        /* (the panel cycles through a fighter's styles, so the one showing now is not said) */
        (void)styles;
        logf_("fighter: side %d frame %d (%s, %s)", side, lit, name, style);
        char part[400];
        snprintf(part, sizeof part, "%s%s%s%s", side ? "CPU, " : (first ? "Player 1, " : ""), name, style[0] ? ", " : "", style);
        if (line[0]) strncat(line, ". ", sizeof line - strlen(line) - 1);
        strncat(line, part, sizeof line - strlen(line) - 1);
        said = 1;
    }
    /* After a pick, a fighter with more than one outfit shows clothThumb<side>_1..3; the chosen one shows
     * frame 1. An outfit not yet unlocked shows the style "unknown". */
    for (int side = 0; side < 2; side++) {
        int lit = 0, count = 0;
        char stem[24];
        snprintf(stem, sizeof stem, "clothThumb%d_", side);
        for (int k = 0; k < g_nplaced; k++) {
            int f;
            if (strncmp(g_placed[k].name, stem, strlen(stem)) || !clip_frame(g_placed[k].shows, &f)) continue;
            count++;
            if (f == 1) lit = atoi(g_placed[k].name + strlen(stem));
        }
        if (!count || !lit) { g_outfit[side] = 0; continue; }
        if (lit == g_outfit[side]) continue;
        int first = g_outfit[side] == 0;
        g_outfit[side] = lit;
        int locked = 0;
        if (styles[side])
            for (int k = 0; k < g_nplaced; k++)
                if (g_placed[k].parent == styles[side]->va && !strcmp(g_placed[k].name, "unknown")) locked = 1;
        char part[200];
        snprintf(part, sizeof part, "%sOutfit %d of %d%s", first ? "Choose an outfit. " : "", lit, count, locked ? ", locked" : "");
        logf_("fighter: side %d outfit %d of %d%s", side, lit, count, locked ? " locked" : "");
        if (line[0]) strncat(line, ". ", sizeof line - strlen(line) - 1);
        strncat(line, part, sizeof line - strlen(line) - 1);
        said = 1;
    }
    if (said) {
        say(line, !initial);
        snprintf(g_current_item, sizeof g_current_item, "%.*s", (int)sizeof g_current_item - 1, line); g_current_at = GetTickCount();
        g_table_said_at = GetTickCount();
    }
    return said;
}

/* Choose Venue: the card's "description" text field holds the chosen venue's words; its name is a picture,
 * looked up in items.txt by the description ("<description>=<name>"). */
static char g_venue_said[256];
static uint32_t g_venue_serial;
/* Choose Opponent (story map, battle/chsVenue.swf with the title CHOOSE OPPONENT): the fighters are
 * pictures. The big logo the screen loads is named portrait/l_CF/l_CF_<fighter id>_2p in the loader's
 * request slot (the portrait request follows 0x110 later), and the id is the game's fighter number
 * (items.txt [fighters]). The highlight's x gives the slot; a visible thumbN is that slot's padlock.
 * Stats are the bars' widths (barHilite x scale), the style is the name of the clip inside "styles". */
static uint32_t g_logo_va;
static DWORD g_logo_scan_at;
static int logo_slot_ok(uint32_t va)
{
    return va && !memcmp(guest(va), "portrait/l_CF/l_CF_", 19) && !memcmp(guest(va + 0x110), "portrait/p_CF/p_cf_", 19);
}
static int opponent_logo_id(void)
{
    if (!logo_slot_ok(g_logo_va)) {
        g_logo_va = 0;
        if (GetTickCount() - g_logo_scan_at < 1000) return -1;
        g_logo_scan_at = GetTickCount();
        for (uint32_t va = 0x80000000u; va < 0x84000000u && !g_logo_va; ) {
            MEMORY_BASIC_INFORMATION mi;
            if (!VirtualQuery(guest(va), &mi, sizeof mi)) break;
            uint32_t len = (uint32_t)((uint8_t *)mi.BaseAddress + mi.RegionSize - guest(va));
            if (mi.State == MEM_COMMIT && !(mi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) {
                uint8_t *b = guest(va), *e = b + len - 0x200;
                for (uint8_t *q = b; q < e; q++) {
                    q = memchr(q, 'p', e - q);
                    if (!q) break;
                    uint32_t at = va + (uint32_t)(q - b);
                    if (q[1] == 'o' && logo_slot_ok(at)) { g_logo_va = at; break; }
                }
            }
            va += len ? len : 0x1000;
        }
        logf_("opponent: logo slot %08X", g_logo_va);
        if (!g_logo_va) return -1;
    }
    const char *t = (const char *)guest(g_logo_va + 19);
    if (!isdigit((unsigned char)t[0])) return -1;
    return atoi(t);
}
static int g_opp_slot = -1, g_opp_id = -2;
static DWORD g_opp_moved_at;
static uint32_t g_opp_serial;
static int check_opponent(int initial)
{
    if (!stristr(g_screen, "chsVenue")) return 0;
    int choosing = 0;
    for (int i = 0; i < g_nplaced && !choosing; i++) {
        char title[64];
        if (!strcmp(g_placed[i].name, "phTitle2") && text_of(&g_placed[i], title, sizeof title) &&
            (!_stricmp(title, "CHOOSE OPPONENT") || strstr(title, "CHSEOPP"))) choosing = 1;
    }
    if (!choosing) { g_opp_slot = -1; return 0; }
    if (g_opp_serial != g_screen_serial) { g_opp_serial = g_screen_serial; g_opp_slot = -1; g_opp_id = -2; }
    Placed *menu = NULL, *hl = NULL;
    for (int i = 0; i < g_nplaced; i++) if (!strcmp(g_placed[i].name, "menu")) {
        for (int k = 0; k < g_nplaced; k++) if (g_placed[k].parent == g_placed[i].va && !strcmp(g_placed[k].name, "hilite")) { menu = &g_placed[i]; hl = &g_placed[k]; }
    }
    if (!menu || !hl) return 2;          /* 2: keep looking, and nothing else speaks here */
    int slot = (int)((hl->x + 20) / 59.0f);
    if (slot < 0) slot = 0;
    if (slot != g_opp_slot) { g_opp_slot = slot; g_opp_id = -2; g_opp_moved_at = GetTickCount(); }
    if (g_opp_id != -2) return 3;        /* said already: the move was something else (a sound with no change) */
    if (GetTickCount() - g_opp_moved_at < 400) return 2;      /* the style and bars follow the logo a moment later */
    /* this slot's padlock */
    char thumb[16]; snprintf(thumb, sizeof thumb, "thumb%d", slot + 1);
    int locked = 0, count = 0;
    for (int k = 0; k < g_nplaced; k++) {
        if (g_placed[k].parent != menu->va || strncmp(g_placed[k].name, "thumb", 5) || !isdigit((unsigned char)g_placed[k].name[5])) continue;
        count++;
        if (!strcmp(g_placed[k].name, thumb) && heap_ok(g_placed[k].shows, 0x20)) {
            uint32_t *c = (uint32_t *)guest(g_placed[k].shows);
            if (c[0] == 0x002BFF0Cu) locked = (c[7] & 0x08000000u) != 0;     /* the padlock is showing */
        }
    }
    char line[600];
    if (locked) {
        g_opp_id = -1;
        snprintf(line, sizeof line, "Locked, %d of %d", slot + 1, count);
    } else {
        int id = opponent_logo_id();
        if (id < 0 && GetTickCount() - g_opp_moved_at < 3500) return 2;   /* not loaded yet: a fighter seen for the first time (Teck) can take over 1.5 s */
        g_opp_id = id;
        char idstr[16], name[100] = "";
        snprintf(idstr, sizeof idstr, "%d", id);
        if (id < 0 || !item_lookup("fighters", idstr, name, sizeof name)) snprintf(name, sizeof name, "Opponent");
        /* style and stats */
        char style[64] = "", stats[300] = "";
        static const char *bars[] = {"barUpr", "barLow", "barSpd", "barTgh", "barHlt", "barCha"};
        static const char *words[] = {"upper body", "lower body", "speed", "toughness", "health", "charisma"};
        int n = 0;
        for (int b = 0; b < 6; b++) {
            Placed *bar = placed_named(bars[b]);
            if (!bar) continue;
            for (int k = 0; k < g_nplaced; k++) if (g_placed[k].parent == bar->va && !strcmp(g_placed[k].name, "barHilite")) {
                float sc; memcpy(&sc, guest(g_placed[k].va + 0x10), 4);
                if (sc >= 0 && sc <= 1.5f) n += snprintf(stats + n, sizeof stats - n, "%s%s %d", n ? ", " : "", words[b], (int)(sc * 100 + 0.5f));
                break;
            }
        }
        char *bar = strchr(name, '|');                     /* "Name|Style" */
        if (bar) { *bar = 0; snprintf(style, sizeof style, "%s", bar + 1); }
        snprintf(line, sizeof line, "%s, %d of %d. %s%s%s.", name, slot + 1, count, style, style[0] && stats[0] ? ". " : "", stats);
    }
    logf_("opponent: %s", line);
    say(line, !initial || g_opp_serial);
    snprintf(g_current_item, sizeof g_current_item, "%.*s", (int)sizeof g_current_item - 1, line); g_current_at = GetTickCount();
    return 1;
}

/* Boxes with a "...Highlight" clip that slides over their choices (REMATCH? YES / NO): the choice is the
 * text beside it with the largest x not past the highlight's x (the highlight sits a little right of the
 * text's left edge). */
static char g_frag[64][1024];
static char g_frag_key[64][64];         /* the text key it was fetched for ("~CMN_YES"), if any */
static char g_frag_raw[64][256];        /* or the text as the game has it */
static int g_nfrag;                     /* words waiting to be said as one batch (see add_text) */
static DWORD g_last_move_at;            /* when a menu sound last said the highlight moved */
static DWORD g_hlbox_at;
static uint32_t g_hlbox_va, g_hlbox_said;
static Placed *placed_va(uint32_t va);
static float placed_alpha(Placed *p);
static float placed_abs_y(Placed *p)
{
    float y = 0;
    for (int depth = 0; p && depth < 12; depth++) { y += p->y; p = placed_va(p->parent); }
    return y;
}
static int check_highlight_box(int initial)
{
    Placed *hl = NULL;
    for (int i = 0; i < g_nplaced && !hl; i++) {
        const char *n = g_placed[i].name;
        size_t L = strlen(n);
        if (L > 9 && !_stricmp(n + L - 9, "Highlight")) {
            float ay = placed_abs_y(&g_placed[i]);
            if (ay >= -20 && ay <= 500) hl = &g_placed[i];      /* one parked off screen is not in use */
        }
    }
    if (!hl) { g_hlbox_va = 0; return 0; }
    Placed *best = NULL;
    for (int i = 0; i < g_nplaced; i++) {
        Placed *c = &g_placed[i];
        char t[8];
        if (c == hl || c->parent != hl->parent || !c->name[0] || fabsf(c->y - hl->y) > 60 || c->x > hl->x + 5) continue;
        if (!text_of(c, t, sizeof t)) continue;
        int letters = 0;
        for (const char *q = t; *q; q++) if (isalpha((unsigned char)*q)) letters = 1;
        if (!letters) continue;                  /* a number beside a counter, not a choice */
        if (!best || c->x > best->x) best = c;
    }
    if (!best) return 0;
    g_hlbox_at = GetTickCount();
    if (hl->va == g_hlbox_va && best->va == g_hlbox_said) return 0;
    int first = hl->va != g_hlbox_va;
    g_hlbox_va = hl->va; g_hlbox_said = best->va;
    char t[64];
    text_of(best, t, sizeof t);
    logf_("highlight box: %s", t);
    /* the box's choices the game fetched again for the move are not said as a batch: this says the chosen one */
    for (int i = 0; i < g_nplaced; i++) {
        Placed *c = &g_placed[i];
        char ct[64];
        if (c->parent != hl->parent || !text_of(c, ct, sizeof ct)) continue;
        for (int f = 0; f < g_nfrag; f++) if (!strcmp(g_frag[f], ct)) {
            memmove(g_frag[f], g_frag[f + 1], (size_t)(g_nfrag - f - 1) * sizeof g_frag[0]);
            memmove(g_frag_key[f], g_frag_key[f + 1], (size_t)(g_nfrag - f - 1) * sizeof g_frag_key[0]);
            memmove(g_frag_raw[f], g_frag_raw[f + 1], (size_t)(g_nfrag - f - 1) * sizeof g_frag_raw[0]);
            g_nfrag--; f--;
        }
    }
    say(t, !first);
    snprintf(g_current_item, sizeof g_current_item, "%s", t); g_current_at = GetTickCount();
    (void)initial;
    return 1;
}

/* The Crib's message box (popupMessage, frame 1 when shown): its title and question when it opens, then
 * the option the "button" pointer sits beside. While it is up the Crib's icons are not read. */
static uint32_t g_popup_va, g_popup_opt;
static int check_popup_message(int initial)
{
    Placed *pm = NULL;
    for (int i = 0; i < g_nplaced; i++) if (!strcmp(g_placed[i].name, "popupMessage")) {
        int f = 0;
        if (clip_frame(g_placed[i].shows, &f) && f >= 1) pm = &g_placed[i];
    }
    if (!pm) { g_popup_va = 0; return 0; }
    char title[128] = "", msg[600] = "", opt[64] = "";
    Placed *btn = NULL, *opts[6]; int no = 0;
    for (int i = 0; i < g_nplaced; i++) {
        Placed *c = &g_placed[i];
        if (c->parent != pm->va) continue;
        if (!strcmp(c->name, "titleText")) text_of(c, title, sizeof title);
        else if (!strcmp(c->name, "messageTextClip")) inner_text(c->va, msg, sizeof msg);
        else if (!strcmp(c->name, "button")) btn = c;
        else if (!strncmp(c->name, "option", 6) && isdigit((unsigned char)c->name[6]) && no < 6) opts[no++] = c;
    }
    Placed *cur = NULL;
    if (btn) for (int k = 0; k < no; k++) if (!cur || fabsf(opts[k]->y - btn->y) < fabsf(cur->y - btn->y)) cur = opts[k];
    if (cur) inner_text(cur->va, opt, sizeof opt);
    if (pm->va != g_popup_va) {
        g_popup_va = pm->va; g_popup_opt = cur ? cur->va : 0;
        char line[900];
        size_t ml = strlen(msg);
        int ends = ml && strchr(".?!", msg[ml - 1]);
        snprintf(line, sizeof line, "%s%s%s%s%s", title, title[0] ? ". " : "", msg, opt[0] ? (ends ? " " : ". ") : "", opt);
        g_nfrag = 0;                     /* this says the box: not the batch of its words */
        logf_("popup: %s", line);
        say(line, 1);
        return 1;
    }
    if (cur && cur->va != g_popup_opt) {
        g_popup_opt = cur->va;
        logf_("popup: %s", opt);
        say(opt, 1);
        snprintf(g_current_item, sizeof g_current_item, "%s", opt); g_current_at = GetTickCount();
    }
    (void)initial;
    return 1;                            /* the box is up: nothing behind it speaks */
}

/* "YesNoMenuN" boxes (Select User ID: ENTER USER ID?, a picture): the "button" sits beside yesText or noText. */
static uint32_t g_yn_va, g_yn_said;
static int check_yesno_menu(int initial)
{
    for (int i = 0; i < g_nplaced; i++) {
        Placed *m = &g_placed[i];
        if (strncmp(m->name, "YesNoMenu", 9)) continue;
        int f = 0, vis = 0;
        if (heap_ok(m->shows, 0x20)) { uint32_t *c = (uint32_t *)guest(m->shows); vis = c[0] == 0x002BFF0Cu && (c[7] & 0x08000000u); }
        (void)f;
        if (!vis || placed_alpha(m) < 0.5f) continue;
        Placed *btn = NULL, *yes = NULL, *no = NULL;
        for (int k = 0; k < g_nplaced; k++) {
            Placed *c = &g_placed[k];
            if (c->parent != m->va) continue;
            if (!strcmp(c->name, "button")) btn = c;
            else if (!strcmp(c->name, "yesText")) yes = c;
            else if (!strcmp(c->name, "noText") && !no) no = c;
        }
        if (!btn || !yes || !no) continue;
        g_hlbox_at = GetTickCount();
        if (GetTickCount() - g_last_move_at < 250) return 2;   /* the pointer slides: read where it lands */
        /* the pointer hangs a little below its word: the word is the lower one not below the pointer */
        Placed *cur = (no->y <= btn->y + 2) ? no : yes;
        if (m->va == g_yn_va && cur->va == g_yn_said) return 3;
        int first = m->va != g_yn_va;
        g_yn_va = m->va; g_yn_said = cur->va;
        char t[32] = "", line[128];
        text_of(cur, t, sizeof t);
        if (first && stristr(g_screen, "battleID")) snprintf(line, sizeof line, "Enter user I D? %s", t);
        else snprintf(line, sizeof line, "%s", t);
        for (int f2 = 0; f2 < g_nfrag; f2++) if (!strcmp(g_frag[f2], "YES") || !strcmp(g_frag[f2], "NO")) {
            memmove(g_frag[f2], g_frag[f2 + 1], (size_t)(g_nfrag - f2 - 1) * sizeof g_frag[0]);
            memmove(g_frag_key[f2], g_frag_key[f2 + 1], (size_t)(g_nfrag - f2 - 1) * sizeof g_frag_key[0]);
            memmove(g_frag_raw[f2], g_frag_raw[f2 + 1], (size_t)(g_nfrag - f2 - 1) * sizeof g_frag_raw[0]);
            g_nfrag--; f2--;
        }
        logf_("yes/no: %s", line);
        say(line, !first);
        snprintf(g_current_item, sizeof g_current_item, "%s", t); g_current_at = GetTickCount();
        (void)initial;
        return 1;
    }
    g_yn_va = 0;
    return 0;
}

/* Select User ID's card (readyDisplayN): the user's name, how much is completed, and the numbers
 * statVal0..10 beside labels that are pictures. */
static uint32_t g_card_said;
static int check_stats_card(int initial)
{
    static const char *labels[] = {"story mode time", "wins and losses", "cash", "points", "create a player items",
                                   "venues", "fighters", "styles", "moves", "matches", "music"};
    static uint32_t serial;
    if (serial != g_screen_serial) { serial = g_screen_serial; g_card_said = 0; }
    for (int i = 0; i < g_nplaced; i++) {
        Placed *v0 = &g_placed[i];
        char t[64];
        if (strcmp(v0->name, "statVal0") || !text_of(v0, t, sizeof t)) continue;
        if (v0->parent == g_card_said) return 0;
        Placed *card = placed_va(v0->parent);
        if (!card) continue;
        char name[64] = "", done[32] = "", line[900];
        int n = 0;
        for (int k = 0; k < g_nplaced; k++) {
            Placed *c = &g_placed[k];
            if (c->parent != card->va) continue;
            if (!strcmp(c->name, "userIDName")) text_of(c, name, sizeof name);
            else if (!strcmp(c->name, "completeText")) text_of(c, done, sizeof done);
        }
        n = snprintf(line, sizeof line, "%s. %s%s%s", name, done[0] ? "Completed " : "", done, done[0] ? ". " : "");
        for (int sidx = 0; sidx < 11 && n < (int)sizeof line; sidx++) {
            char vn[16], val[48] = "", clean[48];
            snprintf(vn, sizeof vn, "statVal%d", sidx);
            for (int k = 0; k < g_nplaced; k++) if (g_placed[k].parent == card->va && !strcmp(g_placed[k].name, vn)) text_of(&g_placed[k], val, sizeof val);
            if (!val[0]) continue;
            const char *v = val;
            while (v[0] == '$' && v[1] == '$') v++;
            snprintf(clean, sizeof clean, "%s", v);
            char *sl = strchr(clean, '/');
            if (sl && sidx == 1) *sl = '-';                         /* 1/1: one win, one loss */
            else if (sl) { *sl = 0; snprintf(val, sizeof val, "%s of %s", clean, sl + 1); snprintf(clean, sizeof clean, "%s", val); }
            n += snprintf(line + n, sizeof line - n, "%s %s, ", labels[sidx], clean);
        }
        if (n > 2 && line[n - 2] == ',') { line[n - 2] = '.'; line[n - 1] = 0; }
        g_card_said = card->va;
        for (int f = 0; f < g_nfrag; f++) if (!strcmp(g_frag[f], "COMPLETED:")) { memmove(g_frag[f], g_frag[f + 1], (size_t)(g_nfrag - f - 1) * sizeof g_frag[0]); memmove(g_frag_key[f], g_frag_key[f + 1], (size_t)(g_nfrag - f - 1) * sizeof g_frag_key[0]); memmove(g_frag_raw[f], g_frag_raw[f + 1], (size_t)(g_nfrag - f - 1) * sizeof g_frag_raw[0]); g_nfrag--; f--; }
        logf_("card: %s", line);
        say(line, 0);
        (void)initial;
        return 1;
    }
    return 0;
}

/* The gym's Train Skills card (story/gym.swf): rows title0..4, each with what the stat is now (bonusPctN)
 * and what training would make it (skillPctN); "hilite" sits on a row; costText is what it costs and
 * playerPoints what you have. */
static int g_train_row = -1;
static char g_train_said[200];
/* The gym's "ACCEPT THESE CHANGES?" (infoBox): YES and NO with a confirmHilite that slides between them. */
static int check_gym_confirm(int initial)
{
    static char said[16]; static uint32_t said_serial; static DWORD shown_at;
    Placed *h = placed_named("confirmHilite"), *y = placed_named("confirmYes"), *n = placed_named("confirmNo"), *it = placed_named("infoText");
    char q[128] = "";
    if (it) text_of(it, q, sizeof q);
    if (h && y && n && !strchr(q, '?') && _strnicmp(q, "PURCHASE", 8)) {
        /* Assign Moves asks in another text ("SELECT THESE CHANGES?") */
        q[0] = 0;
        for (int i = 0; i < g_nplaced && !q[0]; i++) {
            char t[128];
            if (&g_placed[i] == y || &g_placed[i] == n || !text_of(&g_placed[i], t, sizeof t)) continue;
            size_t tl = strlen(t);
            if ((tl > 3 && t[tl - 1] == '?') || !_strnicmp(t, "PURCHASE", 8)) snprintf(q, sizeof q, "%s", t);   /* Learn Moves: moveOwner */
        }
    }
    if (!h || !y || !n || (!strchr(q, '?') && _strnicmp(q, "PURCHASE", 8))) { said[0] = 0; shown_at = 0; return 0; }
    g_hlbox_at = GetTickCount();                 /* its YES and NO are said here, not as screen text */
    const char *pick = fabsf(h->x - y->x) <= fabsf(h->x - n->x) ? "Yes" : "No";
    int fresh = !said[0] || said_serial != g_screen_serial;
    if (!fresh && !strcmp(said, pick)) return 3;
    snprintf(said, sizeof said, "%s", pick); said_serial = g_screen_serial;
    char line[200];
    int dp;
    if (!_strnicmp(q, "PURCHASE FOR ", 13) && sscanf(q + 13, "%d", &dp) == 1) snprintf(q, sizeof q, "Buy it for %d dev points?", dp);
    if (fresh) {
        for (char *c = q + 1; *c; c++) *c = (char)tolower((unsigned char)*c);
        snprintf(line, sizeof line, "%s %s. Left and right to choose, A to confirm.", q, pick);
    } else snprintf(line, sizeof line, "%s", pick);
    g_nfrag = 0;
    logf_("gym: %s", line);
    say(line, 1);
    snprintf(g_current_item, sizeof g_current_item, "%s", line); g_current_at = GetTickCount();
    return 1;
}

static int check_gym_train(int initial)
{
    if (!stristr(g_screen, "gym")) return 0;
    Placed *t0 = placed_named("title0"), *hl = placed_named("hilite"), *cost = placed_named("costText");
    if (!t0 || !hl || !cost) { g_train_row = -1; return 0; }
    int row = 0; float best = -1e9f;
    for (int r = 0; r < 5; r++) {
        char n[16]; snprintf(n, sizeof n, "title%d", r);
        Placed *t = placed_named(n);
        if (t && t->y <= hl->y + 2 && t->y > best) { best = t->y; row = r; }
    }
    char n[16], title[48] = "", now[16] = "", after[16] = "", c[16] = "", pts[16] = "";
    snprintf(n, sizeof n, "title%d", row); Placed *p = placed_named(n); if (p) text_of(p, title, sizeof title);
    snprintf(n, sizeof n, "bonusPct%d", row); p = placed_named(n); if (p) text_of(p, now, sizeof now);
    snprintf(n, sizeof n, "skillPct%d", row); p = placed_named(n); if (p) text_of(p, after, sizeof after);
    text_of(cost, c, sizeof c);
    if (!isdigit((unsigned char)c[0]) && c[0] != '$') c[0] = 0;   /* a moment between numbers ("title0") */
    p = placed_named("playerPoints"); if (p) text_of(p, pts, sizeof pts);
    const char *pv = pts; while (*pv == '$') pv++;
    for (char *q = title + 1; *q; q++) if (q[-1] != ' ') *q = (char)tolower((unsigned char)*q);
    const char *cv = c; while (*cv == '$') cv++;
    char line[300];
    if (row != g_train_row) {
        /* the cost is 0 until you press right to add training; at 100% there is nothing more to buy */
        int nothing = !cv[0] || !strcmp(cv, "0");
        if (nothing && !strcmp(after, "100%"))
            snprintf(line, sizeof line, "%s, %d of 5. Level 100%%, bonus %s. At the maximum level. You have %s dev points.", title, row + 1, now, pv);
        else if (nothing)
            snprintf(line, sizeof line, "%s, %d of 5. Level %s, bonus %s. You have %s dev points. Right to train, A to confirm.", title, row + 1, after, now, pv);
        else
            snprintf(line, sizeof line, "%s, %d of 5. Level %s, bonus %s. Cost %s. You have %s dev points. Right to train, A to confirm.",
                     title, row + 1, after, now, cv, pv);
        g_train_row = row;
    } else {
        if (cv[0]) snprintf(line, sizeof line, "Level %s, cost %s.", after, cv); else snprintf(line, sizeof line, "Level %s.", after);
    }
    char key[200];
    snprintf(key, sizeof key, "%d|%s|%s|%s", row, now, after, c);
    if (!strcmp(key, g_train_said)) return 3;
    snprintf(g_train_said, sizeof g_train_said, "%s", key);
    g_nfrag = 0;
    logf_("gym: %s", line);
    say(line, !initial || 1);
    snprintf(g_current_item, sizeof g_current_item, "%s", line); g_current_at = GetTickCount();
    return 1;
}

/* The gym's Learn Styles card: style0..4 icons, "hilite" over one, its name (styleText), price (costInfo,
 * a template) and what it does (styleInfo). */
static char g_styles_said[600];
static int check_gym_styles(int initial)
{
    if (!stristr(g_screen, "gym")) return 0;
    Placed *name = placed_named("styleText"), *hl = placed_named("hilite");
    if (!name || !hl) { g_styles_said[0] = 0; return 0; }
    int idx = 0; float bd = 1e9f;
    for (int i = 0; i < 5; i++) {
        char n[12]; snprintf(n, sizeof n, "style%d", i);
        Placed *p = placed_named(n);
        if (p && fabsf(p->x - hl->x) < bd) { bd = fabsf(p->x - hl->x); idx = i; }
    }
    char nm[64] = "", cost[96] = "", info[400] = "", line[600];
    text_of(name, nm, sizeof nm);
    Placed *p = placed_named("costInfo"); if (p) text_of(p, cost, sizeof cost);
    p = placed_named("styleInfo"); if (p) text_of(p, info, sizeof info);
    if (!nm[0]) return 0;
    snprintf(line, sizeof line, "%s, %d of 5. %s. %s", nm, idx + 1, cost, info);
    if (!strcmp(line, g_styles_said)) return 3;
    snprintf(g_styles_said, sizeof g_styles_said, "%s", line);
    /* the batch keeps only what is not this card (the learned-so-far line, the title) */
    for (int f = 0; f < g_nfrag; f++) if (!strcmp(g_frag[f], nm) || strstr(info, g_frag[f]) || strstr(g_frag[f], "COST")) {
        memmove(g_frag[f], g_frag[f + 1], (size_t)(g_nfrag - f - 1) * sizeof g_frag[0]);
        memmove(g_frag_key[f], g_frag_key[f + 1], (size_t)(g_nfrag - f - 1) * sizeof g_frag_key[0]);
        memmove(g_frag_raw[f], g_frag_raw[f + 1], (size_t)(g_nfrag - f - 1) * sizeof g_frag_raw[0]);
        g_nfrag--; f--;
    }
    logf_("gym: %s", line);
    say(line, !initial);
    snprintf(g_current_item, sizeof g_current_item, "%.*s", (int)sizeof g_current_item - 1, line); g_current_at = GetTickCount();
    return 1;
}

/* The gym's Learn Moves list: listContents holds itemNameN (its moveName), with a dollarIconN when it is for
 * sale and a lockIconN when locked; "hilite" sits on a row; moveOwner says who teaches it and the price
 * (a template), unlockedStats how many are unlocked ("17/82"). */
static char g_moves_said[300];
static int check_gym_moves(int initial)
{
    if (!stristr(g_screen, "gym")) return 0;
    Placed *list = placed_named("listContents"), *owner = placed_named("moveOwner");
    if (!list || !owner) { g_moves_said[0] = 0; return 0; }
    Placed *hl = NULL;
    for (int i = 0; i < g_nplaced; i++) if (g_placed[i].parent == list->va && !strcmp(g_placed[i].name, "hilite")) hl = &g_placed[i];
    if (!hl) return 0;
    Placed *row = NULL; int total = 0;
    for (int i = 0; i < g_nplaced; i++) {
        Placed *c = &g_placed[i];
        if (c->parent != list->va || strncmp(c->name, "itemName", 8)) continue;
        total++;
        if (c->y <= hl->y + 2 && (!row || c->y > row->y)) row = c;
    }
    if (!row) return 0;
    int idx = atoi(row->name + 8);
    char nm[96] = "", own[96] = "", unl[32] = "", line[300], icon[24];
    inner_text(row->va, nm, sizeof nm);
    int locked = 0, sale = 0;
    snprintf(icon, sizeof icon, "lockIcon%d", idx);
    for (int i = 0; i < g_nplaced; i++) if (g_placed[i].parent == list->va && !strcmp(g_placed[i].name, icon)) locked = 1;
    snprintf(icon, sizeof icon, "dollarIcon%d", idx);
    for (int i = 0; i < g_nplaced; i++) if (g_placed[i].parent == list->va && !strcmp(g_placed[i].name, icon)) sale = 1;
    text_of(owner, own, sizeof own);
    Placed *u = placed_named("unlockedStats"); if (u) text_of(u, unl, sizeof unl);
    if (locked || !_stricmp(nm, "LOCKED")) snprintf(line, sizeof line, "Locked, %d of %d.", idx + 1, total);
    else if (sale) snprintf(line, sizeof line, "%s, for sale. %s. %d of %d.", nm, own, idx + 1, total);
    else snprintf(line, sizeof line, "%s, learned, %d of %d.", nm, idx + 1, total);
    if (!strcmp(line, g_moves_said)) return 3;
    int first = !g_moves_said[0];
    snprintf(g_moves_said, sizeof g_moves_said, "%s", line);
    if (first && unl[0]) {
        char *sl = strchr(unl, '/');
        char full[400];
        if (sl) { *sl = 0; snprintf(full, sizeof full, "%s of %s moves unlocked. X to preview a move, A to buy. %s", unl, sl + 1, line); }
        else snprintf(full, sizeof full, "%s", line);
        logf_("gym: %s", full);
        say(full, 0);
    } else {
        g_nfrag = 0;
        logf_("gym: %s", line);
        say(line, !initial);
    }
    snprintf(g_current_item, sizeof g_current_item, "%s", line); g_current_at = GetTickCount();
    return 1;
}

/* The gym's Assign Moves card: four rows (numberN, moveN), "hilite" on one; directionName says which way
 * of the stick the row is for (UP, RIGHT, DOWN, LEFT); left and right change the move on the row. */
static char g_assign_said[200];
static int g_assign_row = -1;
static volatile DWORD g_lr_pressed_at;   /* the last left or right press (set in the pad filter) */
static int check_gym_assign(int initial)
{
    static DWORD lr_seen;
    if (!stristr(g_screen, "gym")) return 0;
    Placed *m0 = placed_named("move0"), *hl = placed_named("hilite"), *dir = placed_named("directionName");
    if (!m0 || !hl || !dir) { g_assign_said[0] = 0; g_assign_row = -1; return 0; }
    int row = 0; float bd = 1e9f;
    for (int r = 0; r < 4; r++) {
        char n[8]; snprintf(n, sizeof n, "move%d", r);
        Placed *p = placed_named(n);
        if (p && fabsf(p->y - hl->y) < bd) { bd = fabsf(p->y - hl->y); row = r; }
    }
    char n[8], mv[96] = "", d[24] = "", line[260];
    snprintf(n, sizeof n, "move%d", row);
    Placed *p = placed_named(n); if (p) text_of(p, mv, sizeof mv);
    text_of(dir, d, sizeof d);
    for (char *q = d + 1; *q; q++) *q = (char)tolower((unsigned char)*q);
    if (row != g_assign_row) snprintf(line, sizeof line, "%s: %s, %d of 4. Left and right to change the move.", d, mv, row + 1);
    else snprintf(line, sizeof line, "%s", mv);
    char key[200]; snprintf(key, sizeof key, "%d|%s", row, mv);
    if (!strcmp(key, g_assign_said)) {
        /* left or right with nothing else to put on this direction: say so, once the game has had time to change it */
        DWORD lr = g_lr_pressed_at;
        if (lr && lr != lr_seen && GetTickCount() - lr > 450) {
            lr_seen = lr;
            if (GetTickCount() - lr < 3000) {
                snprintf(line, sizeof line, "%s, no other move to choose.", mv);
                logf_("gym: %s", line);
                say(line, 1);
            }
        }
        return 3;
    }
    lr_seen = g_lr_pressed_at;
    snprintf(g_assign_said, sizeof g_assign_said, "%s", key);
    g_assign_row = row;
    g_nfrag = 0;
    logf_("gym: %s", line);
    say(line, !initial || 1);
    snprintf(g_current_item, sizeof g_current_item, "%s", line); g_current_at = GetTickCount();
    return 1;
}

static int check_venue(int initial)
{
    if (!stristr(g_screen, "chsVenue")) return 0;
    if (initial && g_venue_serial != g_screen_serial) { g_venue_said[0] = 0; g_venue_serial = g_screen_serial; }
    for (int i = 0; i < g_nplaced; i++) {
        if (strcmp(g_placed[i].name, "description")) continue;
        char t[256];
        int was = g_untranslated;
        g_untranslated = 0;
        int got = text_of(&g_placed[i], t, sizeof t);
        int raw_key = g_untranslated;
        g_untranslated = was || raw_key;
        if (!got || raw_key || !strcmp(t, g_venue_said)) continue;   /* a key not yet put into words: wait */
        int first = !g_venue_said[0];
        snprintf(g_venue_said, sizeof g_venue_said, "%s", t);
        char name[200] = "", line[600], title[64] = "";
        /* Story's map names its places in a text field (shopText); Battle's venues are pictures. */
        Placed *st = placed_named("shopText");
        if (!item_lookup(g_screen, t, name, sizeof name) && st) text_of(st, name, sizeof name);
        const char *known = venue_from_desc(t);
        if (known) snprintf(name, sizeof name, "%s", known);
        Placed *pt = placed_named("phTitle2");
        if (first && pt) text_of(pt, title, sizeof title);
        snprintf(line, sizeof line, "%s%s%s%s%s", !_stricmp(title, "MAP") ? "Map. " : "", name, name[0] ? ". " : "", t,
                 stristr(g_screen, "chsVenue") && !_stricmp(title, "MAP") ? "" : "");
        logf_("venue: %s", line);
        snprintf(g_venue_line, sizeof g_venue_line, "%s", line);
        say(line, !initial);
        snprintf(g_current_item, sizeof g_current_item, "%.*s", (int)sizeof g_current_item - 1, line); g_current_at = GetTickCount();
        g_table_said_at = GetTickCount();
        return 1;
    }
    return 0;
}

static Placed *placed_named(const char *name)
{
    for (int i = 0; i < g_nplaced; i++) if (!strcmp(g_placed[i].name, name)) return &g_placed[i];
    return NULL;
}
static Placed *placed_va(uint32_t va)
{
    for (int i = 0; i < g_nplaced; i++) if (g_placed[i].va == va) return &g_placed[i];
    return NULL;
}
static float placed_alpha(Placed *p) { float a = 1; memcpy(&a, guest(p->va + 0x28), 4); return a; }
/* The words of the first text inside an object (searching two levels down). */
static int inner_text(uint32_t va, char *out, int cap)
{
    for (int i = 0; i < g_nplaced; i++) {
        Placed *c = &g_placed[i];
        if (c->parent != va) continue;
        if (text_of(c, out, cap)) return 1;
        for (int k = 0; k < g_nplaced; k++) if (g_placed[k].parent == c->va && text_of(&g_placed[k], out, cap)) return 1;
    }
    return 0;
}

/* The Crib: six icons item0..item5; the chosen one is fully opaque, the rest half. Its name is the
 * sticker under the bar (infoStickerTextClip). */
static int g_crib_item = -1;
static uint32_t g_crib_serial;
static int check_crib(int initial)
{
    if (!stristr(g_screen, "story/crib")) return 0;
    if (initial && g_crib_serial != g_screen_serial) { g_crib_item = -1; g_crib_serial = g_screen_serial; }
    int lit = -1, count = 0;
    for (int i = 0; i < g_nplaced; i++) {
        Placed *p = &g_placed[i];
        if (strncmp(p->name, "item", 4) || !isdigit((unsigned char)p->name[4]) || p->name[5]) continue;
        count++;
        if (placed_alpha(p) > 0.9f) lit = p->name[4] - '0';
    }
    if (lit < 0 || count < 2 || lit == g_crib_item) return 0;
    Placed *sticker = placed_named("infoStickerTextClip");
    char label[128] = "", line[200];
    if (!sticker || !text_of(sticker, label, sizeof label)) return 0;
    g_crib_item = lit;
    snprintf(line, sizeof line, "%s, %d of %d", label, lit + 1, count);
    logf_("crib: %s", line);
    say(line, !initial);
    snprintf(g_current_item, sizeof g_current_item, "%s", line); g_current_at = GetTickCount();
    g_table_said_at = GetTickCount();
    return 1;
}

/* The Message Center (a phone): rows senderN / subjectN, the highlight bar hiliteBar beside a row, and
 * two buttons, READ or PLAY (option1) and EXIT (option2), with optionHilite beside the chosen one. An
 * opened message shows popUpContent with senderText, subjectText and bodyText. */
static char g_msg_said[2600];
static uint32_t g_msg_serial;
static volatile DWORD g_voicemail_at;     /* Crib.PlayVoiceMail: the game is playing a voicemail */
static int check_messages(int initial)
{
    if (!stristr(g_screen, "msgCentr")) return 0;
    if (initial && g_msg_serial != g_screen_serial) { g_msg_said[0] = 0; g_msg_serial = g_screen_serial; }
    char line[2600] = "";
    Placed *from = placed_named("senderText"), *pop = placed_named("popUpContent");
    int f;
    char sender[128] = "", subject[256] = "", body[2048] = "";
    if (pop && clip_frame(pop->shows, &f) && from && text_of(from, sender, sizeof sender)) {
        Placed *sub = placed_named("subjectText"), *bt = placed_named("bodyText");
        if (sub) text_of(sub, subject, sizeof subject);
        if (bt) text_of(bt, body, sizeof body);
        snprintf(line, sizeof line, "Message from %s. %s. %s Press A to continue.", sender, subject, body);
        if (g_voicemail_at) {                    /* a voicemail plays: let it be heard, say nothing over it */
            if (strcmp(line, g_msg_said)) { snprintf(g_msg_said, sizeof g_msg_said, "%s", line); logf_("messages: voicemail playing, not read"); }
            return 1;
        }
    } else {
        g_voicemail_at = 0;                      /* back on the list */
        Placed *bar = placed_named("hiliteBar");
        if (!bar) return 0;
        int rows = 0, row = -1;
        for (int i = 0; i < 12; i++) {
            char n[16];
            snprintf(n, sizeof n, "sender%d", i);
            Placed *s = placed_named(n);
            if (!s) break;
            char t[128];
            if (!inner_text(s->va, t, sizeof t)) break;
            rows++;
            if (fabsf(s->y - bar->y) < 8) { row = i; snprintf(sender, sizeof sender, "%s", t); }
        }
        if (row < 0) return 0;
        char n[16];
        snprintf(n, sizeof n, "subject%d", row);
        Placed *sub = placed_named(n);
        if (sub) inner_text(sub->va, subject, sizeof subject);
        /* the buttons: which one the highlight is beside */
        Placed *oh = placed_named("optionHilite"), *o1 = placed_named("option1"), *o2 = placed_named("option2");
        Placed *t1 = placed_named("optionText1"), *t2 = placed_named("optionText2");
        char b1[32] = "", b2[32] = "", kind[40] = "";
        if (t2) inner_text(t2->va, b1, sizeof b1);        /* optionText2 holds READ or PLAY */
        if (t1) inner_text(t1->va, b2, sizeof b2);        /* optionText1 holds EXIT */
        if (!strcmp(b1, "READ")) snprintf(kind, sizeof kind, "Email");
        else if (!strcmp(b1, "PLAY")) snprintf(kind, sizeof kind, "Voicemail");
        const char *button = b1;
        (void)o1; (void)o2;
        if (oh && t1 && t2 && fabsf(oh->x - t1->x) < fabsf(oh->x - t2->x)) button = b2;
        const char *act = !_stricmp(button, "EXIT") ? "exit" : !_stricmp(button, "PLAY") ? "play it" : "read it";
        static int last_row = -1;
        static char last_act[16];
        static uint32_t last_serial;
        if (last_serial == g_screen_serial && last_row == row && strcmp(last_act, act) && strstr(g_msg_said, " of ")) {
            /* only the button changed: say just the button */
            snprintf(last_act, sizeof last_act, "%s", act);
            snprintf(line, sizeof line, "%s from %s: %s. %d of %d. A to %s.", kind[0] ? kind : "Message", sender, subject, row + 1, rows, act);
            snprintf(g_msg_said, sizeof g_msg_said, "%s", line);
            say(!strcmp(act, "exit") ? "Exit" : !strcmp(act, "play it") ? "Play" : "Read", 1);
            return 1;
        }
        last_row = row; last_serial = g_screen_serial;
        snprintf(last_act, sizeof last_act, "%s", act);
        snprintf(line, sizeof line, "%s from %s: %s. %d of %d. A to %s.", kind[0] ? kind : "Message", sender, subject, row + 1, rows, act);
    }
    if (!strcmp(line, g_msg_said)) return 0;
    snprintf(g_msg_said, sizeof g_msg_said, "%s", line);
    logf_("messages: %.200s", line);
    say(line, !initial);
    snprintf(g_current_item, sizeof g_current_item, "%.*s", (int)sizeof g_current_item - 1, line); g_current_at = GetTickCount();
    g_table_said_at = GetTickCount();
    return 1;
}

/* Extras: a spotlight moves over posters (poster0..poster3); the poster under it is the choice. Names
 * from items.txt ("poster<n>=") as the posters are pictures. */
static int g_extras_said = -1;
static uint32_t g_extras_serial;
static int check_extras(int initial)
{
    if (!stristr(g_screen, "extras/extras")) return 0;
    if (initial && g_extras_serial != g_screen_serial) { g_extras_said = -1; g_extras_serial = g_screen_serial; }
    Placed *spot = placed_named("spotlight");
    if (!spot) return 0;
    int best = -1; float bd = 30;
    for (int i = 0; i < g_nplaced; i++) {
        Placed *p = &g_placed[i];
        if (strncmp(p->name, "poster", 6) || !isdigit((unsigned char)p->name[6])) continue;
        float d = fabsf(p->x - spot->x);
        if (d < bd) { bd = d; best = p->name[6] - '0'; }
    }
    if (best < 0 || best == g_extras_said) return 0;
    g_extras_said = best;
    char key[16], name[200];
    snprintf(key, sizeof key, "poster%d", best);
    if (!item_lookup(g_screen, key, name, sizeof name)) snprintf(name, sizeof name, "Poster %d", best + 1);
    logf_("extras: %s", name);
    say(name, !initial);
    snprintf(g_current_item, sizeof g_current_item, "%s", name); g_current_at = GetTickCount();
    g_table_said_at = GetTickCount();
    return 1;
}

static int check_lit_groups(int initial)
{
    for (int i = 0; i < g_nplaced; i++) {
        Placed *first = &g_placed[i];
        int stem, f0;
        if (first->item < 0 || !clip_frame(first->shows, &f0)) continue;
        trailing_number(first->name, &stem);
        /* Each group once: from its first member in the scan. */
        int seen_before = 0;
        for (int j = 0; j < i && !seen_before; j++) {
            int st2;
            if (g_placed[j].item >= 0 && g_placed[j].parent == first->parent) {
                trailing_number(g_placed[j].name, &st2);
                if (st2 == stem && !strncmp(g_placed[j].name, first->name, stem)) seen_before = 1;
            }
        }
        if (seen_before) continue;
        int count = 0, frames[64], who[64];
        for (int j = i; j < g_nplaced && count < 64; j++) {
            Placed *o = &g_placed[j];
            int st2, f;
            if (o->item < 0 || o->parent != first->parent) continue;
            trailing_number(o->name, &st2);
            if (st2 != stem || strncmp(o->name, first->name, stem) || !clip_frame(o->shows, &f)) continue;
            frames[count] = f; who[count++] = j;
        }
        if (count < 4) continue;
        int odd = -1, many = 0;
        for (int k = 0; k < count; k++) {
            int same = 0;
            for (int l = 0; l < count; l++) if (frames[l] == frames[k]) same++;
            if (same == 1) { odd = k; many++; }
        }
        if (many != 1) continue;
        Placed *on = &g_placed[who[odd]];
        char words[256];
        g_untranslated = 0;
        int from_table = 0;
        if (!item_words(on->va, words, sizeof words, 0)) {
            if (!item_lookup(g_screen, on->name, words, sizeof words)) continue;
            from_table = 1;
        }
        if (g_untranslated && GetTickCount() + 120 < g_choice_until) continue;
        int g;
        for (g = 0; g < g_ngroups; g++) if (g_groups[g].parent == first->parent && !strncmp(g_groups[g].stem, first->name, stem) && !g_groups[g].stem[stem]) break;
        int fresh = g == g_ngroups;
        if (fresh) {
            g = g_ngroups < 16 ? g_ngroups++ : 15;
            g_groups[g].parent = first->parent;
            snprintf(g_groups[g].stem, sizeof g_groups[g].stem, "%.*s", stem, first->name);
            g_groups[g].said_on = 0;
            g_groups[g].index = -1;
        }
        int moved = !fresh && g_groups[g].index != on->item;
        int intro = initial && g_groups[g].said_on != g_screen_serial;
        g_groups[g].index = on->item;
        if (moved || intro) {
            char line[300];
            size_t wl = strlen(words);
            if (!moved && wl && words[wl - 1] == '.') words[wl - 1] = 0;
            snprintf(line, sizeof line, "%s%s", words, moved ? "" : ", highlighted");
            logf_("choice: %s group lit %s (%s)", g_groups[g].stem, on->name, words);
            if (from_table) g_table_said_at = GetTickCount();
            say(line, moved);
            snprintf(g_current_item, sizeof g_current_item, "%s", words); g_current_at = GetTickCount();
            g_groups[g].said_on = g_screen_serial;
            return 1;
        }
    }
    return 0;
}

/* The name being typed (userIDName): say what was added or taken away. */
static int check_name(void)
{
    for (int i = 0; i < g_nplaced; i++) {
        Placed *c = &g_placed[i];
        if (strcmp(c->name, "userIDName")) continue;
        char t[256] = "";
        if (heap_ok(c->shows, 0x20)) {
            uint32_t *f = (uint32_t *)guest(c->shows);
            if (f[0] == TEXT_VTABLE && f[1] == 0xFFFFFFFFu) record(f[6], t, sizeof t);
        }
        size_t n = strlen(t);
        while (n && (t[n - 1] == '_' || t[n - 1] == ' ')) t[--n] = 0;   /* the typing cursor */
        if (c->va != g_name_field) { g_name_field = c->va; snprintf(g_name_text, sizeof g_name_text, "%s", t); return 0; }
        if (!strcmp(t, g_name_text)) return 0;
        size_t old = strlen(g_name_text);
        char line[300];
        if (n > old) snprintf(line, sizeof line, "%s", t + old);
        else if (n) snprintf(line, sizeof line, "deleted %s. Name: %s", g_name_text + n, t);
        else snprintf(line, sizeof line, "deleted %s. Name empty", g_name_text);
        logf_("name: %s -> %s", g_name_text, t);
        snprintf(g_name_text, sizeof g_name_text, "%s", t);
        say(line, 1);
        return 1;
    }
    return 0;
}

/* A chooser of pictures with a spotlight on the one picked (story/storyChs.swf: Choose Girlfriend has
   girl0..girl3 under a spotlight that moves to the one picked). Names and looks come from items.txt. */
static int check_spotlight(int initial)
{
    static char said[64]; static uint32_t said_serial;
    Placed *sp = placed_named("spotlight");
    if (!sp || !stristr(g_screen, "storyChs")) { said[0] = 0; return 0; }
    int idx = -1, count = 0; float bd = 1e9f; char nm[32] = "";
    for (int i = 0; i < g_nplaced; i++) {
        Placed *o = &g_placed[i];
        if (o->parent != sp->parent || strncmp(o->name, "girl", 4) || !isdigit((unsigned char)o->name[4])) continue;
        int n = atoi(o->name + 4);
        if (n + 1 > count) count = n + 1;
        float d = fabsf(o->x - sp->x);
        if (d < bd) { bd = d; idx = n; snprintf(nm, sizeof nm, "%s", o->name); }
    }
    if (idx < 0) {
        /* Choose Partner: two cards side by side (player0Stats, player1Stats), names and stats drawn as pictures;
           the A SELECT sticker (infoSticker) moves under the one picked */
        Placed *st = placed_named("infoSticker");
        bd = 1e9f; count = 0;
        for (int i = 0; st && i < g_nplaced; i++) {
            Placed *o = &g_placed[i];
            if (o->parent != st->parent || strncmp(o->name, "player", 6) || !isdigit((unsigned char)o->name[6]) || strcmp(o->name + 7, "Stats")) continue;
            int n = o->name[6] - '0';
            if (n + 1 > count) count = n + 1;
            float d = fabsf(o->x - st->x);
            if (d < bd) { bd = d; idx = n; snprintf(nm, sizeof nm, "partner%d", n); }
        }
        if (idx < 0 || bd > 60) return 0;
    } else if (bd > 20) return 0;
    int fresh = said_serial != g_screen_serial;
    if (!fresh && !strcmp(said, nm)) return 3;
    snprintf(said, sizeof said, "%s", nm); said_serial = g_screen_serial;
    char words[600] = "", line[700];
    if (!item_lookup(g_screen, nm, words, sizeof words)) snprintf(words, sizeof words, "Choice %d", idx + 1);
    char *dot = strstr(words, ". ");          /* "Name. Looks": the name and place first, then the looks */
    if (dot) { *dot = 0; snprintf(line, sizeof line, "%s, %d of %d. %s%s", words, idx + 1, count, dot + 2, fresh ? " Left and right to look, A to choose." : ""); }
    else snprintf(line, sizeof line, "%s, %d of %d.%s", words, idx + 1, count, fresh ? " Left and right to look, A to choose." : "");
    g_nfrag = 0;
    logf_("spotlight: %s", line);
    say(line, 1);
    snprintf(g_current_item, sizeof g_current_item, "%.*s", (int)sizeof g_current_item - 1, line); g_current_at = GetTickCount();
    return 1;
}

/* The wardrobe and the clothing shops: a row of pictures (item0, item1...) with a highlight, and the
   highlighted one's name in infoBox.mainInfo (subInfo under it: a price or a note). item0 in the wardrobe is
   "remove item". Says "<section>. <name>, n of m." on arrival, then the name as the highlight moves. */
static int check_info_grid(int initial)
{
    static char said[200]; static uint32_t said_serial; static int last_idx = -1; static DWORD idx_at;
    Placed *mi = placed_named("mainInfo"), *hl = placed_named("hilite");
    if (!mi || !hl || !placed_named("item0")) { said[0] = 0; last_idx = -1; return 0; }
    int idx = -1, count = 0; float bd = 1e9f;
    for (int i = 0; i < g_nplaced; i++) {
        Placed *o = &g_placed[i];
        if (o->parent != hl->parent || strncmp(o->name, "item", 4) || !isdigit((unsigned char)o->name[4])) continue;
        int n = atoi(o->name + 4);
        if (n + 1 > count) count = n + 1;
        float d = fabsf(o->x - hl->x) + fabsf(o->y - hl->y);
        if (d < bd) { bd = d; idx = n; }
    }
    if (idx < 0 || bd > 4) return 0;
    /* a row of pictures side by side, not a list going down (the category menus use the same screen) */
    Placed *i0 = placed_named("item0"), *i1 = placed_named("item1");
    if (!i1 || fabsf(i1->y - i0->y) > 1 || fabsf(i1->x - i0->x) < 5) { said[0] = 0; last_idx = -1; return 0; }
    char name[128] = "", sub[128] = "", sect[64] = "", line[400];
    text_of(mi, name, sizeof name);
    Placed *si = placed_named("subInfo"); if (si) text_of(si, sub, sizeof sub);
    Placed *ss = placed_named("shopSection"); if (ss) text_of(ss, sect, sizeof sect);
    if (!name[0]) return 0;
    if (!_stricmp(name, "REMOVE")) snprintf(name, sizeof name, "Remove item");
    DWORD now = GetTickCount();
    if (idx != last_idx) { last_idx = idx; idx_at = now; }
    char key[200]; snprintf(key, sizeof key, "%d|%s|%s", idx, name, sub);
    int fresh = said_serial != g_screen_serial || !said[0];
    if (!fresh && !strcmp(key, said)) return 3;
    /* the name follows the highlight a moment later: don't say the old one with the new place */
    if (!fresh && now - idx_at < 350) {
        const char *bar = strchr(said, '|');
        if (bar && !strncmp(bar + 1, name, strlen(name)) && atoi(said) != idx) return 2;
    }
    snprintf(said, sizeof said, "%s", key);
    said_serial = g_screen_serial;
    if (fresh) snprintf(line, sizeof line, "%s%s%s%s%s, %d of %d.", sect, sect[0] ? ". " : "", name, sub[0] ? ", " : "", sub, idx + 1, count);
    else snprintf(line, sizeof line, "%s%s%s, %d of %d.", name, sub[0] ? ", " : "", sub, idx + 1, count);
    g_nfrag = 0;
    logf_("grid: %s", line);
    say(line, 1);
    snprintf(g_current_item, sizeof g_current_item, "%s", line); g_current_at = now;
    return 1;
}

/* The shops' grids of pictures (clothing, barber, tattoos, jewellery): the highlight sits on one of itemN,
 * four to a row; infoBox shows its name (nameClip.itemName) and price (infoClip.itemName). What each looks
 * like comes from items.txt under [shop], by name. */
static char g_shop_item[128];
static DWORD g_options_at;      /* when the game last asked for a shop item's options (A on it) */
/* The tattoo parlour: which part of the body and which style were chosen, so a level's picture can be
 * described ("CHEST:POLYNESIAN:LEVEL 1" in items.txt). */
static char g_tat_part[32], g_tat_style[48];
static void note_tattoo_part(const char *words)
{
    static const char *parts[] = {"FACE + NECK", "CHEST", "RIGHT BICEP", "LEFT BICEP", "RIGHT FOREARM", "LEFT FOREARM",
                                  "RIGHT LEG", "LEFT LEG", "BACK", NULL};
    for (int i = 0; parts[i]; i++) if (!strcmp(words, parts[i])) { snprintf(g_tat_part, sizeof g_tat_part, "%s", parts[i]); return; }
}
static DWORD g_repeat_at, g_repeat_item_at;   /* g_repeat_item_at: when the item it would repeat was said */        /* when to say again where the highlight is (the game's "can't move" sound) */
static int check_shop_grid(int initial)
{
    static char said[200]; static uint32_t said_serial;
    Placed *hl = placed_named("hilite"), *box = placed_named("infoBox"), *sect = placed_named("shopSection");
    if (!hl || !box || !sect) { said[0] = 0; g_shop_item[0] = 0; return 0; }
    Placed *nc = placed_named("nameClip"), *ic = placed_named("infoClip");
    int idx = -1, count = 0; float bd = 1e9f;
    for (int i = 0; i < g_nplaced; i++) {
        Placed *o = &g_placed[i];
        if (o->parent != hl->parent || strncmp(o->name, "item", 4) || !isdigit((unsigned char)o->name[4])) continue;
        int n = atoi(o->name + 4);
        if (n + 1 > count) count = n + 1;
        float d = fabsf(o->x - hl->x) + fabsf(o->y - hl->y);
        if (d < bd) { bd = d; idx = n; }
    }
    if (idx < 0 || bd > 4) { static DWORD lg; if (GetTickCount() - lg > 300) { lg = GetTickCount(); logf_("shop grid: hilite %.1f,%.1f nearest item%d off %.1f", hl->x, hl->y, idx, bd); } return 0; }
    char name[128] = "", price[64] = "", section[64] = "", line[600], look[400] = "";
    for (int i = 0; i < g_nplaced; i++) {
        Placed *o = &g_placed[i];
        if (strcmp(o->name, "itemName")) continue;
        if (nc && o->parent == nc->va) text_of(o, name, sizeof name);
        else if (ic && o->parent == ic->va) text_of(o, price, sizeof price);
    }
    if (!name[0]) { Placed *h = placed_named("infoBoxHeader"); if (h && h->parent == box->va) text_of(h, name, sizeof name); }   /* barber, tattoos */
    if (!price[0]) { Placed *c = placed_named("infoBoxContent"); if (c && c->parent == box->va) text_of(c, price, sizeof price); }
    text_of(sect, section, sizeof section);
    char stats[64] = "";   /* "21 / 40 UNLOCKED": said with the section */
    { Placed *u = placed_named("unlockedStats"); if (u && text_of(u, stats, sizeof stats)) {
        char *s = strstr(stats, " / "); if (s) { memmove(s + 4, s + 3, strlen(s + 3) + 1); memcpy(s, " of ", 4); }
        for (char *c = stats; *c; c++) *c = (char)tolower((unsigned char)*c); } }
    int owned = 0;   /* a gold star on the picture: one you already have */
    {
        char sn[16]; snprintf(sn, sizeof sn, "star%d", idx);
        for (int i = 0; i < g_nplaced; i++) {
            Placed *o = &g_placed[i];
            if (o->parent != hl->parent || strcmp(o->name, sn) || !heap_ok(o->shows, 0x20)) continue;
            uint32_t *c = (uint32_t *)guest(o->shows);
            if (c[0] == 0x002BFF0Cu && (c[7] & 0x08000000u)) owned = 1;
        }
    }
    if (!name[0]) { logf_("shop grid: item%d has no name", idx); return 0; }
    const char *pv = price; while (*pv == '$' && pv[1] == '$') pv++;     /* "$$135" */
    char key[200]; snprintf(key, sizeof key, "%d|%s|%s", idx, name, pv);
    static char said_section[64];
    int fresh = said_serial != g_screen_serial || strcmp(section, said_section);
    if (!fresh && !strcmp(key, said)) return 3;
    static int last_count; static DWORD count_at;   /* the grid is being rebuilt: wait till it settles */
    static int new_grid;   /* a different grid opened: only then can it be an item's colours */
    if (count != last_count) { last_count = count; count_at = GetTickCount(); new_grid = 1; return 4; }   /* 4: wait */
    if (GetTickCount() - count_at < 150) return 4;
    static char pend[200]; static DWORD pend_at;      /* the name can change a moment before the highlight moves */
    if (strcmp(key, pend)) { snprintf(pend, sizeof pend, "%s", key); pend_at = GetTickCount(); return 4; }
    if (GetTickCount() - pend_at < 90) return 4;
    /* A on an item lays out its colours (or metals): the game asks for the item's options just before. */
    static DWORD seen_options;
    int to_colours = new_grid && g_options_at != seen_options && GetTickCount() - g_options_at < 3000;
    seen_options = g_options_at;
    new_grid = 0;
    snprintf(said_section, sizeof said_section, "%s", section);
    g_repeat_at = 0;
    snprintf(said, sizeof said, "%s", key); said_serial = g_screen_serial;
    snprintf(g_shop_item, sizeof g_shop_item, "%s", name);
    if (!strcmp(section, "STYLES")) snprintf(g_tat_style, sizeof g_tat_style, "%s", name);
    {   /* "HAIRCUT:Light Stubble" first, for a name two lists share */
        char sk[200]; snprintf(sk, sizeof sk, "%s:%s", section, name);
        if (!strcmp(section, "LEVELS")) snprintf(sk, sizeof sk, "%s:%s:%s", g_tat_part, g_tat_style, name);
        if (!item_lookup("shop", sk, look, sizeof look)) item_lookup("shop", name, look, sizeof look);
    }
    for (char *c = section + 1; *c; c++) if (c[-1] != ' ') *c = (char)tolower((unsigned char)*c);
    char head[160] = "";
    if (fresh && section[0]) snprintf(head, sizeof head, "%s%s%s. ", section, stats[0] ? ", " : "", stats);
    else if (to_colours) snprintf(head, sizeof head, "Colours. ");
    if (pv[0] == '$')
        snprintf(line, sizeof line, "%s%s%s, %s, %d of %d.%s%s", head, name, owned ? ", owned" : "", pv, idx + 1, count, look[0] ? " " : "", look);
    else   /* a colour of the item: "Owned. Wear it?" or the like in place of a price */
        snprintf(line, sizeof line, "%s%s, %d of %d.%s%s%s%s", head, name, idx + 1, count, pv[0] ? " " : "", pv,
                 look[0] ? " " : "", look);
    g_nfrag = 0;
    logf_("shop: %s", line);
    say(line, 1);
    {   /* said again on a wall bump: the item alone, not the section */
        const char *it = line + strlen(head);
        snprintf(g_current_item, sizeof g_current_item, "%s", it); g_current_at = GetTickCount();
    }
    return 1;
}

/* Looks at the lists on screen. Says the item a highlight moved to (or, for a list that just
 * appeared, the one it starts on). Returns 1 when it said something. */
static int check_choices(int initial)
{
    scan_placed();
    int said = 0;
    {
        int r = check_gym_confirm(initial);
        if (r == 3) return 1;
        said = r;
        if (!said) { r = check_gym_train(initial); if (r == 3) return 1; said = r; }
        if (!said) { r = check_gym_styles(initial); if (r == 3) return 1; said = r; }
        if (!said) { r = check_gym_moves(initial); if (r == 3) return 1; said = r; }
        if (!said) { r = check_gym_assign(initial); if (r == 3) return 1; said = r; }
        if (!said) { r = check_shop_grid(initial); if (r == 3) return 1; if (r == 4) return 0; said = r; }
        if (!said) { r = check_info_grid(initial); if (r == 3) return 1; said = r; }
        if (!said) { r = check_spotlight(initial); if (r == 3) return 1; said = r; }
    }
    if (!said) said = check_popup_message(initial);
    if (!said) {
        int r = check_yesno_menu(initial);
        if (r == 3) return 1;
        if (r == 2) return 0;
        said = r;
    }
    if (!said) said = check_highlight_box(initial);
    if (!said) said = check_stats_card(initial);
    if (!said) said = check_hilite_holder(initial);
    if (!said) said = check_fighter_grid(initial);
    if (!said) {
        int r = check_opponent(initial);
        if (r == 2) return 0;
        if (r == 3) return 1;
        said = r;
    }
    if (!said) said = check_venue(initial);
    if (!said) said = check_crib(initial);
    if (!said) said = check_messages(initial);
    if (!said) said = check_extras(initial);
    if (said) return 1;
    for (int i = 0; i < g_nplaced && !said; i++) {
        Placed *h = &g_placed[i];
        if (h->item >= 0 || !is_highlight(h->name)) continue;
        /* On one item's row exactly; in a grid, the nearest along the row. */
        Placed *on = NULL;
        for (int j = 0; j < g_nplaced; j++) {
            Placed *o = &g_placed[j];
            if (o->item < 0 || o->parent != h->parent) continue;
            /* on its row exactly, or on top of it give or take a few units */
            if (fabsf(o->y - h->y) >= 0.5f && !(fabsf(o->x - h->x) < 1.5f && fabsf(o->y - h->y) < 3.0f)) continue;
            if (!on || fabsf(o->x - h->x) < fabsf(on->x - h->x)) on = o;
        }
        char words[256];
        g_untranslated = 0;
        if (!on) {
            if (strcmp(h->name, "hilite") || (!bar_row_words(h, words, sizeof words) && !nearest_words(h, words, sizeof words))) continue;
            on = h;
        } else if (!item_words(on->va, words, sizeof words, 0) && !row_words(on, words, sizeof words) &&
                   !beside_words(on, words, sizeof words)) continue;
        /* The game fetches an item's words just after drawing it: wait for them while there is time. */
        if (g_untranslated && GetTickCount() + 120 < g_choice_until) continue;
        int m;
        for (m = 0; m < g_nmarks; m++) if (g_marks[m].va == h->va) break;
        int moved = m < g_nmarks && (g_marks[m].y != h->y || g_marks[m].x != h->x);
        int fresh = m == g_nmarks;
        /* Same row, new value (left and right on a setting). */
        int changed = !fresh && !moved && !initial && strcmp(g_marks[m].words, words);
        if (fresh) {
            if (g_nmarks == 64) {               /* forget the one seen longest ago */
                int old = 0;
                for (int k = 1; k < 64; k++) if (g_marks[k].seen < g_marks[old].seen) old = k;
                m = old;
            } else m = g_nmarks++;
            g_marks[m].va = h->va;
            g_marks[m].said_on = 0;
        }
        int introduced = g_marks[m].said_on == g_screen_serial;
        g_marks[m].x = h->x;
        g_marks[m].y = h->y;
        g_marks[m].seen = GetTickCount();
        snprintf(g_marks[m].words, sizeof g_marks[m].words, "%s", words);
        if (changed && introduced) {
            /* Say only the new value: the sketch artist's description of it, the setting after the comma
             * ("MED"), or a form row's whole line ("HEIGHT: 6'3""). */
            const char *comma = strrchr(words, ',');
            logf_("choice: %s changed on %s (%s)", h->name, on->name, words);
            if (g_value_at) { say(g_value_words, 1); g_value_at = 0; }
            else say(on == h || !comma ? words : comma + 2, 1);
            snprintf(g_current_item, sizeof g_current_item, "%s", words); g_current_at = GetTickCount();
            said = 1;
        } else if (moved || (initial && !introduced)) {
            char line[300];
            int intro = !moved;
            g_value_at = 0;
            size_t wl = strlen(words);
            if (intro && wl && words[wl - 1] == '.') words[wl - 1] = 0;
            snprintf(line, sizeof line, "%s%s", words, intro ? ", highlighted" : "");
            logf_("choice: %s %s on %s (%s)", h->name, intro ? "appeared" : "moved", on->name, words);
            say(line, !intro);
            g_marks[m].said_on = g_screen_serial;
            snprintf(g_current_item, sizeof g_current_item, "%s", words); g_current_at = GetTickCount();
            if (stristr(g_screen, "tattoo")) note_tattoo_part(words);
            said = 1;
        }
    }
    if (!said) said = check_name();
    if (!said) said = check_lit_groups(initial);
    return said;
}

/* ---- screens ----------------------------------------------------------------------------------- */


static void screen_words(const char *screen, char *out, size_t cap)
{
    char path[MAX_PATH], line[512];
    snprintf(path, sizeof path, "%sscreens.txt", g_access);
    FILE *f = fopen(path, "r");
    out[0] = 0;
    while (f && fgets(line, sizeof line, f)) {
        char *tab = strchr(line, '\t');
        if (line[0] == '#' || !tab) continue;
        *tab = 0;
        if (!_stricmp(line, screen)) {
            snprintf(out, cap, "%.*s", (int)strcspn(tab + 1, "\r\n"), tab + 1);
            break;
        }
    }
    if (f) fclose(f);
    if (!out[0]) {
        /* An unknown screen: its file name, as words. */
        const char *slash = strrchr(screen, '/');
        snprintf(out, cap, "%s", slash ? slash + 1 : screen);
        char *dot = strrchr(out, '.');
        if (dot) *dot = 0;
        for (char *p = out; *p; p++) if (*p == '_') *p = ' ';
    }
}

/* Text the game fetches for what it is showing, said together once it stops arriving. */
static struct { char key[64]; char raw[256]; char text[1024]; int shown; } g_hidden[32];   /* fetched while hidden */
static int g_nhidden;
static int g_box_shown;
static DWORD g_batch_at;
static int g_any_screen;
static int g_tutorial_carry;            /* a live update came in the middle of the tutorial */
static char g_seen[256][256];           /* what this screen has said */
static int g_nseen;
static DWORD g_last_nav_at;
static int g_skip_strings;              /* the next string is a shop list entry */

static int pause_word(const char *t);
static int pause_title(const char *t);
static int tutorial_quiet(const char *t);
static DWORD g_loc_at;                   /* when the screen last asked for a shown text by id (Loc.GetString) */
static DWORD g_pager_at;                 /* when the Crib last fetched a message's text (Crib.GetPagerText) */
/* Screens with their own reader: the strings they fetch are not read as a batch. */
static volatile DWORD g_summary_at;
static volatile DWORD g_rewards_at;          /* Reward.GetHeaderList(): the rewards card is being filled */
static volatile DWORD g_card_at;             /* a user's card is being filled in (Select User ID) */
static int screen_quiet(const char *t, const char *key)
{
    /* the fight's combo counter ("Combo Move", "3 Hit Combo"): it pops up for every string of strikes, his too */
    { char low[24]; size_t n = strlen(t); if (n < sizeof low) { for (size_t i = 0; i <= n; i++) low[i] = (char)tolower((unsigned char)t[i]); if (strstr(low, "combo")) return 1; } }
    if (!strcmp(t, "COMPLETED:")) { g_card_at = GetTickCount(); return 1; }   /* the card reader says it with the numbers */
    if (g_rewards_at && GetTickCount() - g_rewards_at < 3000 && (!key[0] || (!strncmp(key, "~RWRD_", 6) && strcmp(key, "~RWRD_RWRDS"))))
        return 1;                                /* the headings and what was won: the rewards reader says them in order */
    if (GetTickCount() - g_hlbox_at < 3000 && (!strcmp(t, "YES") || !strcmp(t, "NO"))) return 1;   /* the box's own reader says the choice */
    if (!strcmp(t, "MATCH SUMMARY")) g_summary_at = GetTickCount() + 900;   /* read the numbers once drawn */
    /* the summary's headings: the summary reader says each with its number once they are added up */
    if (key && (!strcmp(key, "~MTCH_SCRE") || !strcmp(key, "~MTCH_TOTAL") || !strcmp(key, "~MTCH_CASH") ||
                !strcmp(key, "~MTCH_PURSE") || !strcmp(key, "~MTCH_TOTEARN") || !strcmp(key, "~GYM_TOTALCST"))) return 1;   /* the gym reader says the cost */
    if (stristr(g_screen, "msgCentr")) return strcmp(t, "MESSAGE CENTER") != 0;
    if (stristr(g_screen, "story/crib")) {
        static const char *labels[] = {"MAP", "MESSAGES", "WARDROBE", "OPTIONS", "TROPHIES", "EXIT", NULL};
        if (!key[0] && GetTickCount() - g_loc_at < 80) return 0;     /* a popup's question (Loc.GetString): shown */
        if (!key[0] && GetTickCount() - g_pager_at < 80) return 1;   /* message texts the Crib fetches but does not show */
        for (int i = 0; labels[i]; i++) if (!strcmp(t, labels[i])) return 1;
    }
    return 0;
}
static void tutorial_begin(void);
static void add_text(const char *raw, const char *key)
{
    if (!strncmp(raw, "%S%%", 4) || !strncmp(raw, "%s%%", 4)) return;   /* "% OF STORY COMPLETED" before the number is in */
    if (!strncmp(raw, "%s / %s", 7) || !strncmp(raw, "%d / %d", 7)) return;                           /* the shop's "%s / %s UNLOCKED" before its numbers */
    /* The gym's move panel labels, fetched with the list: the move reader says the move and its price. */
    if (stristr(g_screen, "gym") && (!strncmp(raw, "%s : %d", 7) ||
        (key && (!strcmp(key, "~GYM_MVESTTS") || !strcmp(key, "~CRIB_SALE") || !strcmp(key, "~GYM_VIEWMOVE") || !strcmp(key, "~RWRD_LOCK")))))
        return;
    g_repeat_at = 0;      /* new words on screen: the "can't move" sound was a box closing, not a wall */
    if (key && !strcmp(key, "~SKTCH_PRSPREV")) raw = "(Press X to preview)";
    char t[1024];
    size_t n = 0;
    for (const char *p = raw; *p && n + 3 < sizeof t; p++) {
        if (*p == '#') {                       /* the game's line break; two make a paragraph */
            int run = 1;
            while (p[1] == '#') { p++; run++; }
            while (n && t[n - 1] == ' ') n--;
            if (run > 1 && n && !strchr(".:!?,", t[n - 1])) t[n++] = '.';
            if (n) t[n++] = ' ';
            continue;
        }
        if (*p == '%' && p[1] == '%') {        /* the game's own "%%" for a percent sign ("8%% OF STORY COMPLETED") */
            while (p[1] == '%') p++;
            t[n++] = '%';
            continue;
        }
        if (*p == '%' && (p[1] == 'S' || p[1] == 's')) {   /* "Do you wish to save %S?": the name goes in elsewhere */
            const char *w = (p - raw >= 5 && !_strnicmp(p - 5, "save ", 5)) ? "your save" : "";
            size_t wl = strlen(w);
            if (n + wl + 3 < sizeof t) { memcpy(t + n, w, wl); n += wl; }
            p++;
            if (!wl) while (p[1] == '%') p++;     /* "%S%% OF STORY COMPLETED" before the number is in */
            continue;
        }
        if (*p == '%' && p[1] >= '1' && p[1] <= '9') {   /* a blank the game fills in elsewhere ("overwrite %1?") */
            const char *w = strstr(raw, "overwrite") ? "your save" : "it";
            size_t wl = strlen(w);
            if (n + wl + 3 < sizeof t) { memcpy(t + n, w, wl); n += wl; }
            p++;
            continue;
        }
        if (*p == '[' && p[1] && p[2] == ']') {   /* a button picture in the game's font */
            static const struct { char c; const char *w; } icons[] = {
                {'R', "the right stick"}, {'L', "the left stick"}, {'G', "A (grab)"}, {'A', "A"}, {'B', "B"}, {'X', "X"}, {'Y', "Y"}};
            const char *w = NULL;
            for (int i = 0; i < (int)(sizeof icons / sizeof icons[0]); i++) if (p[1] == icons[i].c) w = icons[i].w;
            if (w) {
                size_t wl = strlen(w);
                if (n + wl + 3 < sizeof t) { memcpy(t + n, w, wl); n += wl; }
                p += 2;
                continue;
            }
        }
        t[n++] = *p;
    }
    while (n && t[n - 1] == ' ') n--;
    t[n] = 0;
    if (!n || g_nfrag >= 64) return;
    /* a column of labels with their numbers not filled in yet ("STORY TIME:#WIN / LOSS:#CASH:", "COMPLETED: %s"):
       nothing to say until the values are there */
    if (t[n - 1] == ':' && (strchr(raw, '#') || strstr(raw, "%s"))) return;
    for (int i = 0; i < g_nfrag; i++) if (!strcmp(g_frag[i], t)) return;
    snprintf(g_frag_key[g_nfrag], sizeof g_frag_key[0], "%s", key ? key : "");
    snprintf(g_frag_raw[g_nfrag], sizeof g_frag_raw[0], "%s", raw);
    snprintf(g_frag[g_nfrag++], sizeof g_frag[0], "%s", t);
    g_batch_at = GetTickCount();
}


/* Where the words are on screen: the text field holding them (by key, or by the text itself), its place
 * added up through its parents, and whether anything above it is see-through (opacity 0: a box not yet
 * shown). Returns 1 visible, 0 hidden, -1 not found. */
static int text_place(const char *key, const char *raw, float *ax, float *ay)
{
    int found = 0;
    for (int i = 0; i < g_nplaced; i++) {
        Placed *c = &g_placed[i];
        if (!heap_ok(c->shows, 0x20)) continue;
        uint32_t *f = (uint32_t *)guest(c->shows);
        if (f[0] != TEXT_VTABLE || f[1] != 0xFFFFFFFFu) continue;
        char t[256];
        if (!record(f[6], t, sizeof t)) continue;
        if (!(key && key[0] && !strcmp(t, key)) && strncmp(t, raw, 255)) continue;
        found = 1;
        float x = 0, y = 0;
        int hidden = 0, depth = 0;
        for (Placed *p = c; p && depth < 24; depth++) {
            float alpha;
            memcpy(&alpha, guest(p->va + 0x28), 4);
            if (alpha == 0.0f) { hidden = 1; break; }
            x += p->x; y += p->y;
            Placed *up = NULL;
            for (int k = 0; k < g_nplaced; k++) if (g_placed[k].va == p->parent) { up = &g_placed[k]; break; }
            p = up;
        }
        if (!hidden) { *ax = x; *ay = y; return 1; }
    }
    return found ? 0 : -1;
}

/* A sentence the game splits over two lines ("QUIT? EITHER ALL CURRENT PROGRESS" / "WILL BE LOST OR MATCH WILL
   BE FORFEIT.") is joined, and short answers drawn above a question (YES, NO) are said after it. */
static const char *legend(const char *t);
static int frag_words(const char *t) { int w = 0, in = 0; for (; *t; t++) { if (*t != ' ' && !in) w++; in = *t != ' '; } return w; }
static void frag_remove(int i)
{
    for (int j = i; j + 1 < g_nfrag; j++) {
        memcpy(g_frag[j], g_frag[j + 1], sizeof g_frag[0]);
        memcpy(g_frag_key[j], g_frag_key[j + 1], sizeof g_frag_key[0]);
        memcpy(g_frag_raw[j], g_frag_raw[j + 1], sizeof g_frag_raw[0]);
    }
    g_nfrag--;
}
static void tidy_frags(void)
{
    for (int i = 0; i + 1 < g_nfrag; i++) {
        size_t l = strlen(g_frag[i]);
        char last = l ? g_frag[i][l - 1] : '.';
        size_t l2 = strlen(g_frag[i + 1]);
        /* only a line that runs on into one ending a sentence: menu items have no full stop */
        if (strchr(".?!:,", last) || frag_words(g_frag[i]) < 4 || frag_words(g_frag[i + 1]) < 3 || !l2 || g_frag[i + 1][l2 - 1] != '.') continue;
        if (!isupper((unsigned char)g_frag[i + 1][0]) || legend(g_frag[i + 1])) continue;
        if (l + strlen(g_frag[i + 1]) + 2 >= sizeof g_frag[0]) continue;
        strcat(g_frag[i], " "); strcat(g_frag[i], g_frag[i + 1]);
        frag_remove(i + 1);
        i--;
    }
    int q = -1;
    for (int i = 0; i < g_nfrag; i++) if (strchr(g_frag[i], '?')) { q = i; break; }
    if (q > 0) {
        int moved = 0;
        for (int i = 0; i < q; i++) {
            const char *t = g_frag[i];
            if (_stricmp(t, "YES") && _stricmp(t, "NO")) continue;
            char tmp[1024]; snprintf(tmp, sizeof tmp, "%s", t);
            frag_remove(i); i--; q--;
            if (g_nfrag < 64) {
                int at = q + 1 + moved++;
                for (int j = g_nfrag; j > at; j--) {
                    memcpy(g_frag[j], g_frag[j - 1], sizeof g_frag[0]);
                    memcpy(g_frag_key[j], g_frag_key[j - 1], sizeof g_frag_key[0]);
                    memcpy(g_frag_raw[j], g_frag_raw[j - 1], sizeof g_frag_raw[0]);
                }
                snprintf(g_frag[at], sizeof g_frag[0], "%s", tmp); g_frag_key[at][0] = 0; g_frag_raw[at][0] = 0;
                g_nfrag++;
            }
        }
    }
}

static void order_by_screen(void)
{
    scan_placed();
    /* Words fetched earlier while their box was hidden, now showing: they join this batch. */
    for (int h = 0; h < g_nhidden; h++) {
        float x, y;
        int v = text_place(g_hidden[h].key, g_hidden[h].raw, &x, &y);
        if (v != 1) { g_hidden[h].shown = 0; continue; }     /* hidden again: said again when it next shows */
        if (g_hidden[h].shown || g_nfrag >= 64) continue;
        g_hidden[h].shown = 1;
        int dup = 0;
        for (int i = 0; i < g_nfrag; i++) if (!strcmp(g_frag[i], g_hidden[h].text)) dup = 1;
        if (!dup) {
            g_box_shown = 1;      /* a box appeared: its highlight is introduced, even if seen before */
            snprintf(g_frag[g_nfrag], sizeof g_frag[0], "%s", g_hidden[h].text);
            snprintf(g_frag_key[g_nfrag], sizeof g_frag_key[0], "%s", g_hidden[h].key);
            snprintf(g_frag_raw[g_nfrag], sizeof g_frag_raw[0], "%s", g_hidden[h].raw);
            g_nfrag++;
        }
    }
    float key[64]; int vis[64], order[64], n = 0;
    char frag[64][1024];
    for (int i = 0; i < g_nfrag; i++) {
        float x = 0, y = 0;
        vis[i] = text_place(g_frag_key[i], g_frag_raw[i], &x, &y);
        if (vis[i] == 0) {
            logf_("text: hidden on screen, kept for when it shows: %s", g_frag[i]);
            int known = 0;
            for (int k = 0; k < g_nhidden; k++) if (!strcmp(g_hidden[k].text, g_frag[i])) known = 1;
            if (!known && g_nhidden < 32) {
                g_hidden[g_nhidden].shown = 0;
                snprintf(g_hidden[g_nhidden].key, sizeof g_hidden[0].key, "%s", g_frag_key[i]);
                snprintf(g_hidden[g_nhidden].raw, sizeof g_hidden[0].raw, "%s", g_frag_raw[i]);
                snprintf(g_hidden[g_nhidden].text, sizeof g_hidden[0].text, "%s", g_frag[i]);
                g_nhidden++;
            }
            continue;
        }
        /* rows of about 6 units, then left to right; words not found keep their order, after the rest */
        key[i] = vis[i] == 1 ? (float)(int)(y / 6.0f) * 10000.0f + x : 1e9f + i;
        order[n++] = i;
    }
    for (int a = 1; a < n; a++) {
        int v = order[a], b = a;
        while (b > 0 && key[order[b - 1]] > key[v]) { order[b] = order[b - 1]; b--; }
        order[b] = v;
    }
    for (int a = 0; a < n; a++) memcpy(frag[a], g_frag[order[a]], sizeof frag[0]);
    for (int a = 0; a < n; a++) memcpy(g_frag[a], frag[a], sizeof frag[0]);
    g_nfrag = n;
    tidy_frags();
}

/* The button legend the screens show ("A SELECT", "B BACK"), said last and as buttons. */
static const char *legend(const char *t)
{
    if (!strcmp(t, "SELECT")) return "A to select";
    if (!strcmp(t, "BACK")) return "B to go back";
    if (!strcmp(t, "CONTINUE")) return "A to continue";
    if (!strcmp(t, "ACCEPT")) return "A to accept";
    if (!strcmp(t, "CANCEL")) return "B to cancel";
    return NULL;
}

static void flush_text(int force)
{
    if (!g_nfrag || (!force && GetTickCount() - g_batch_at < 250)) return;
    /* Templates ("COST: %s"): a field on screen is built from one ("!sGYM_COST^2500": %s filled with 2500,
       "!v...^2" for %d). The template arrives without its key, so it is matched to a field of the same
       kind; the pair is remembered so the field reads right from then on. */
    {
        int scanned = 0;
        uint32_t used[16]; int nused = 0;
        for (int i = 0; i < g_nfrag; i++) {
            int has_s = strstr(g_frag[i], "%s") != NULL, has_d = strstr(g_frag[i], "%d") != NULL;
            if (!has_s && !has_d) continue;
            if (!scanned) { scan_placed(); scanned = 1; }
            int done = 0;
            for (int k = 0; k < g_nplaced && !done; k++) {
                Placed *c = &g_placed[k];
                if (!heap_ok(c->shows, 0x20)) continue;
                uint32_t *t = (uint32_t *)guest(c->shows);
                if (t[0] != TEXT_VTABLE || t[1] != 0xFFFFFFFFu) continue;
                char raw[256];
                if (!record(t[6], raw, sizeof raw) || raw[0] != '!' || !strchr(raw, '^')) continue;
                if ((has_d && raw[1] != 'v') || (!has_d && raw[1] != 's')) continue;
                int u = 0;
                for (int q = 0; q < nused; q++) if (used[q] == c->va) u = 1;
                if (u) continue;
                if (g_frag_key[i][0]) {                             /* the key is known: it must be this field's */
                    size_t L = strlen(g_frag_key[i] + 1);
                    if (strncmp(raw + 2, g_frag_key[i] + 1, L)) continue;
                }
                char key[96] = "~";
                const char *e = strchr(raw + 2, '^');
                snprintf(key + 1, sizeof key - 1, "%.*s", (int)(e - (raw + 2)), raw + 2);
                int known = 0;
                for (int q = 0; q < g_nkeys; q++) if (!strcmp(g_keys[q].key, key)) known = 1;
                if (!known && g_nkeys < (int)(sizeof g_keys / sizeof g_keys[0])) {
                    snprintf(g_keys[g_nkeys].key, sizeof g_keys[0].key, "%s", key);
                    snprintf(g_keys[g_nkeys].text, sizeof g_keys[0].text, "%s", g_frag[i]);
                    g_nkeys++;
                }
                char filled[512];
                if (text_of(c, filled, sizeof filled)) { snprintf(g_frag[i], sizeof g_frag[0], "%s", filled); done = 1; }
                if (nused < 16) used[nused++] = c->va;
            }
            if (!done) {                                            /* no numbers to put in: say it without the gap */
                char *q;
                while ((q = strstr(g_frag[i], "%s")) || (q = strstr(g_frag[i], "%d"))) memmove(q, q + 2, strlen(q + 2) + 1);
            }
        }
    }
    /* Words this screen has said already, fetched again because the highlight moved: the list reader
     * says what matters, so these are dropped. */
    int keep = 0;
    for (int i = 0; i < g_nfrag; i++) {
        int seen = 0;
        for (int k = 0; k < g_nseen; k++) if (!strcmp(g_seen[k], g_frag[i])) { seen = 1; break; }
        int reader_spoke = g_current_item[0] && GetTickCount() - g_current_at < 1200;
        if (seen && reader_spoke && g_batch_at - g_last_move_at < 1500) continue;
        if (g_batch_at - g_last_move_at < 1500 && g_current_item[0] && strstr(g_current_item, g_frag[i])) continue;
        if (g_table_said_at && g_batch_at - g_last_move_at < 1500 && (LONG)(g_batch_at - g_table_said_at) > -1500 && (LONG)(g_batch_at - g_table_said_at) < 1500) continue;
        if (!seen && g_nseen < 256) snprintf(g_seen[g_nseen++], sizeof g_seen[0], "%s", g_frag[i]);
        if (keep != i) {
            memcpy(g_frag[keep], g_frag[i], sizeof g_frag[0]);
            memcpy(g_frag_key[keep], g_frag_key[i], sizeof g_frag_key[0]);
            memcpy(g_frag_raw[keep], g_frag_raw[i], sizeof g_frag_raw[0]);
        }
        keep++;
    }
    g_nfrag = keep;
    if (g_nfrag) order_by_screen();
    if (!g_nfrag) { logf_("text: repeated words after a move, or hidden, not said"); return; }
    if (GetTickCount() - g_current_at > 600) g_current_item[0] = 0;   /* new words, not what was just said */
    char out[8192] = "", tail[512] = "";
    for (int i = 0; i < g_nfrag; i++) {
        const char *t = g_frag[i], *l = legend(t);
        if (l) {
            if (tail[0]) strncat(tail, ". ", sizeof tail - strlen(tail) - 1);
            strncat(tail, l, sizeof tail - strlen(tail) - 1);
            continue;
        }
        size_t len = strlen(out);
        if (len) {
            /* "and" + "CHRIS JUDGE" + "as D-MOB" is one line on screen: no pause between pieces like that. */
            const char *prev = g_frag[i - 1];
            int joined = islower((unsigned char)t[0]) || (strlen(prev) <= 4 && islower((unsigned char)prev[0]));
            strncat(out, joined ? " " : (strchr(".:!?", out[len - 1]) ? " " : ". "), sizeof out - len - 1);
        }
        strncat(out, t, sizeof out - strlen(out) - 1);
    }
    if (tail[0]) {
        if (out[0]) strncat(out, strchr(".:!?", out[strlen(out) - 1]) ? " " : ". ", sizeof out - strlen(out) - 1);
        strncat(out, tail, sizeof out - strlen(out) - 1);
    }
    g_nfrag = 0;
    int words = 1;
    for (const char *c = out; *c; c++) if (*c == ' ') words++;
    g_text_busy_until = GetTickCount() + (DWORD)(words * 1000 / 2.7);
    /* Words the game fetched because you moved (the next fighting style) replace the last ones. */
    int after_move = g_batch_at - g_last_nav_at < 1500 && GetTickCount() - g_current_at > 1200 && GetTickCount() - g_screen_at > 2000;
    say(out, after_move);
    if (g_box_shown) { g_box_shown = 0; g_screen_serial++; }

    /* A message box with choices may just have opened: say the one it starts on, after the text. */
    g_choice_until = GetTickCount() + 1200;
    g_choice_next = GetTickCount() + 100;
    g_choice_initial = 1;
}

static void handle(Event *e)
{
    switch (e->kind) {
    case EV_STRING:
        logf_("string %08X: %s%s%s", e->key, e->text, e->name[0] ? " <- " : "", e->name);
        if (e->name[0]) learn_key(e->name, e->text);
        /* Before the first screen the game is reading tables (achievement names), not showing them. */
        if (g_skip_strings) { g_skip_strings = 0; break; }
        pause_title(e->text);
        if (g_any_screen && !pause_word(e->text) && !tutorial_quiet(e->text) && !screen_quiet(e->text, e->name)) add_text(e->text, e->name);
        break;
    case EV_FUNCCALL: {
        logf_("fe: %s", e->text);
        {
            int part, opt; unsigned value;
            if (sscanf(e->text, "CreatePlayer.SelectPart(%d,%u,%d)", &part, &value, &opt) == 3) {
                char key[48]; snprintf(key, sizeof key, "part %d %u", part, value);
                creator_value(part, key);
            } else if (sscanf(e->text, "CreatePlayer.SetPartOption(20,%u)", &value) == 1) {
                char key[48]; snprintf(key, sizeof key, "hc %u", value);
                creator_value(30, key);
            }
            /* Choose Fighter: a side has picked ("READY!" is drawn as a picture). */
            int who, b2, pick, b4;
            if (stristr(g_screen, "chooseF") && sscanf(e->text, "Controller.ControllerSetup(%d,%d,%d,%d)", &who, &b2, &pick, &b4) == 4 && who >= 0 && pick > 0) {
                char key[32], name[300], line[400];
                snprintf(key, sizeof key, "fighter%d", pick);
                if (!item_lookup(g_screen, key, name, sizeof name)) {
                    char nm[24];
                    snprintf(nm, sizeof nm, "szFighterName%d", who);
                    scan_placed();
                    Placed *fn = placed_named(nm);
                    if (!(fn && text_of(fn, name, sizeof name))) snprintf(name, sizeof name, "Fighter %d", pick);
                }
                snprintf(line, sizeof line, "%s ready: %s", who == 0 ? "Player 1" : "CPU", name);
                say(line, 1);
            }
            if (!strcmp(e->text, "Game.EnterTutorialMode()")) tutorial_begin();
            if (!strncmp(e->text, "Crib.GetPagerText(", 18)) g_pager_at = GetTickCount();
            if (!strncmp(e->text, "Crib.PlayVoiceMail(", 19)) g_voicemail_at = GetTickCount();
            if (!strncmp(e->text, "Loc.GetString(", 14)) g_loc_at = GetTickCount();
            if (!strcmp(e->text, "Reward.GetHeaderList()")) g_rewards_at = GetTickCount();
            /* Choose Venue fetches every venue's description before it shows the map: not said as a batch. */
            if (!strcmp(e->text, "Crib.EnterMap()")) { logf_("venue: %d fetched descriptions dropped", g_nfrag); g_nfrag = 0; }
            /* The shop list the sketch artist loads (every hairstyle's name): fetched, not shown. */
            if (!strncmp(e->text, "Shops.ResetItemOptions(", 23)) g_options_at = GetTickCount();
            if (!strncmp(e->text, "Shops.GetNextItem", 17) || !strncmp(e->text, "Shops.GetNextOption", 19)) g_skip_strings = 1;
            else if (strncmp(e->text, "Shops.", 6)) g_skip_strings = 0;
        }
        int ui_sound = !strncmp(e->text, "Audio.Play(", 11) && atoi(e->text + 11) < 100 && atoi(e->text + 11) != 7;
        if (ui_sound) g_last_move_at = GetTickCount();
        {   /* the sounds of moving the highlight (not selecting or going back) */
            int snd = ui_sound ? atoi(e->text + 11) : -1;
            if (snd == 3 || snd == 9 || snd == 10 || snd == 25) g_last_nav_at = GetTickCount();
        }
        if (ui_sound && !(!strncmp(e->text, "Audio.Play(3)", 13) || !strncmp(e->text, "Audio.Play(9)", 13))) {
            g_choice_until = GetTickCount() + 700;
            g_choice_next = GetTickCount() + 40;
            g_choice_initial = 0;
        }
        if (!strncmp(e->text, "Audio.Play(3)", 13) || !strncmp(e->text, "Audio.Play(9)", 13))
        {
            g_menu_check_at = GetTickCount() + 160;
            g_choice_until = GetTickCount() + 700;
            g_choice_next = GetTickCount() + 40;
            g_choice_initial = 0;
        }
        /* The game's "can't go that way" sound (also its "back" sound): say where the highlight still
         * is, unless a screen changes straight after. */
        if (!strncmp(e->text, "Audio.Play(7)", 13) && g_current_item[0]) { g_repeat_at = GetTickCount() + 200; g_repeat_item_at = g_current_at; }
        const char *p = strstr(e->text, "Control.GetScreenInfo(");
        if (p) {
            char screen[128];
            snprintf(screen, sizeof screen, "%s", p + 22);
            screen[strcspn(screen, ")")] = 0;
            g_any_screen = 1;
            if (strcmp(screen, g_screen)) {
                snprintf(g_screen, sizeof g_screen, "%s", screen);
                g_current_item[0] = 0;
                g_nhidden = 0;
                g_repeat_at = 0;
                g_nseen = 0;
                g_screen_serial++;
                g_screen_loads++;
                stop_description("a screen opened");
                rec_stop_scene();
                char words[256];
                screen_words(screen, words, sizeof words);
                g_nfrag = 0;
                say(words, 1);
                load_menu(screen);
                if (g_menu_start >= 0 && g_menu_start < g_menu_count) {
                    say(g_menu_items[g_menu_start], 0);
                    snprintf(g_current_item, sizeof g_current_item, "%s", g_menu_items[g_menu_start]); g_current_at = GetTickCount();
                }
                g_nclip = 0;
                g_screen_at = GetTickCount();
            }
        }
        break;
    }
    case EV_MOVIE: {
        g_movie_ms = -1;
        const char *slash = strrchr(e->text, '\\');
        char name[64];
        snprintf(name, sizeof name, "%s", slash ? slash + 1 : e->text);
        char *dot = strrchr(name, '.');
        if (dot) *dot = 0;
        for (char *c = name; *c; c++) *c = (char)tolower((unsigned char)*c);
        logf_("movie: %s", name);
        g_screen[0] = 0;
        g_follow_movie = 1;
        g_movie_locked = 0;
        start_description(name);
        break;
    }
    case EV_FILE:
        logf_("file: %s", e->text);
        on_file(e->text);
        break;
    case EV_SCENE: {
        logf_("scene: %s", e->text);
        char name[64];
        const char *slash = strrchr(e->text, '/');
        snprintf(name, sizeof name, "%s", slash ? slash + 1 : e->text);
        char *dot = strrchr(name, '.');
        if (dot) *dot = 0;
        g_screen[0] = 0;
        g_follow_movie = 0;
        start_description(name);
        break;
    }
    }
}

/* EA's developer menu (the port's developer module): plain debug text drawn by sub_001DC908(colour, x, y,
   text), the cursor a ">>" drawn level with the chosen line. Each frame starts with "DEBUG MENU -- ...". */
typedef struct { float x, y; char t[72]; } DbgText;
static DbgText g_dbg_cur[80], g_dbg_last[80];
static int g_dbg_ncur, g_dbg_nlast;
static DWORD g_dbg_at;
static CRITICAL_SECTION g_dbg_lock;
static guest_fn g_dbgtext;
static void hook_dbgtext(void)
{
    uint32_t sp = *reg(g_reg_esp);
    uint32_t tp = *(uint32_t *)guest(sp + 0x10);
    float x, y; memcpy(&x, guest(sp + 8), 4); memcpy(&y, guest(sp + 0xC), 4);
    if (tp && readable(tp)) {
        char t[72]; int n = 0; const char *c = (const char *)guest(tp);
        while (n < 71 && c[n] >= 32 && c[n] < 127) { t[n] = c[n]; n++; }
        t[n] = 0;
        EnterCriticalSection(&g_dbg_lock);
        if (!strncmp(t, "DEBUG MENU", 10)) {
            memcpy(g_dbg_last, g_dbg_cur, sizeof g_dbg_cur); g_dbg_nlast = g_dbg_ncur; g_dbg_ncur = 0;
            g_dbg_at = GetTickCount();
        }
        if (g_dbg_ncur < 80) { g_dbg_cur[g_dbg_ncur].x = x; g_dbg_cur[g_dbg_ncur].y = y; memcpy(g_dbg_cur[g_dbg_ncur].t, t, n + 1); g_dbg_ncur++; }
        LeaveCriticalSection(&g_dbg_lock);
    }
    g_dbgtext();
}
static int g_dev_core[4] = {-1, -1, -1, -1};   /* the developer menu's FIGHTER lines (their number is the coreID) */
static void devmenu_settings(const DbgText *f, int n)
{
    for (int i = 0; i < n; i++) {
        const char *t = f[i].t; while (*t == ' ') t++;
        int slot;
        if (sscanf(t, "FIGHTER_%d", &slot) == 1 && slot >= 0 && slot < 4) {
            /* the value is the next text on the same line: "Ludacris (KIC)  4  (PLAYER)" */
            for (int j = 0; j < n; j++) if (j != i && fabsf(f[j].y - f[i].y) < 3 && f[j].x > f[i].x) {
                const char *v = strchr(f[j].t, ')'); int core;
                if (v && sscanf(v + 1, "%d", &core) == 1) g_dev_core[slot] = core;
                break;
            }
        } else if (!strncmp(t, "STAGE", 5)) {
            for (int j = 0; j < n; j++) if (j != i && fabsf(f[j].y - f[i].y) < 3 && f[j].x > f[i].x) {
                const char *v = f[j].t; while (*v == ' ' || *v == '-') v++;
                while (*v && *v != ' ') v++;                 /* the venue's code, "02A" */
                while (*v == ' ') v++;
                char name[80]; snprintf(name, sizeof name, "%s", v);
                char *paren = strchr(name, '('); if (paren) *paren = 0;
                int k = (int)strlen(name); while (k && name[k - 1] == ' ') name[--k] = 0;
                if (name[0]) snprintf(g_venue_line, sizeof g_venue_line, "%s.", name);
                break;
            }
        }
    }
}
static void devmenu_poll(void)
{
    static char said[200]; static DWORD shown_since, intro_at;
    DbgText f[80]; int n;
    EnterCriticalSection(&g_dbg_lock);
    n = g_dbg_nlast; memcpy(f, g_dbg_last, sizeof f);
    DWORD at = g_dbg_at;
    LeaveCriticalSection(&g_dbg_lock);
    if (!at || GetTickCount() - at > 1000) { said[0] = 0; shown_since = 0; return; }
    if (!shown_since) {
        shown_since = GetTickCount();
        if (!intro_at || GetTickCount() - intro_at > 600000) {
            say("EA's developer menu. Up and down to choose, left and right to change, A to start, Back to leave. Pick real fighters before you start a game: the Crow1 stand-ins stall.", 1);
            intro_at = GetTickCount();
        } else say("Developer menu.", 1);
    }
    devmenu_settings(f, n);
    float cy = -1;
    for (int i = 0; i < n; i++) if (!strcmp(f[i].t, ">>")) { cy = f[i].y; break; }
    if (cy < 0) return;
    /* the texts on the cursor's line, left to right */
    int idx[16], k = 0;
    for (int i = 0; i < n && k < 16; i++) if (strcmp(f[i].t, ">>") && fabsf(f[i].y - cy) < 3) idx[k++] = i;
    for (int a = 0; a < k; a++) for (int b = a + 1; b < k; b++) if (f[idx[b]].x < f[idx[a]].x) { int t = idx[a]; idx[a] = idx[b]; idx[b] = t; }
    char line[200] = ""; int m = 0;
    for (int a = 0; a < k; a++) {
        const char *t = f[idx[a]].t; while (*t == ' ') t++;
        m += snprintf(line + m, sizeof line - m, "%s%s", m ? " " : "", t);
    }
    if (!line[0] || !strcmp(line, said)) return;
    snprintf(said, sizeof said, "%s", line);
    char spoken[220]; int o = 0;
    for (int i = 0; line[i] && o < 218; i++) {      /* "FIGHTER_0 - Crow1 (MAR)" -> "FIGHTER 0, Crow1 (MAR)" */
        if (line[i] == '_') spoken[o++] = ' ';
        else if (line[i] == ' ' && line[i + 1] == '-' && line[i + 2] == ' ') { spoken[o++] = ','; i++; }
        else spoken[o++] = line[i];
    }
    spoken[o] = 0;
    {   /* one space between words, and the fighting styles in words */
        static const char *codes[][2] = {{"(MAR)", "martial arts"}, {"(KIC)", "kickboxing"}, {"(STF)", "street fighting"},
                                         {"(WRE)", "wrestling"}, {"(SUB)", "submissions"}};
        char tidy[300]; int t = 0;
        for (int i = 0; spoken[i] && t < 280; i++) {
            if (spoken[i] == ' ' && (t == 0 || tidy[t - 1] == ' ')) continue;
            int hit = 0;
            for (int c = 0; c < 5 && !hit; c++)
                if (!strncmp(spoken + i, codes[c][0], 5)) { t += snprintf(tidy + t, sizeof tidy - t, "%s", codes[c][1]); i += 4; hit = 1; }
            if (!hit) tidy[t++] = spoken[i];
        }
        while (t && tidy[t - 1] == ' ') t--;
        tidy[t] = 0;
        snprintf(spoken, sizeof spoken, "%s", tidy);
    }
    logf_("devmenu: %s", spoken);
    say(spoken, 1);
}

static int devmenu_showing(void)   /* the developer menu's text was drawn in the last half second */
{
    EnterCriticalSection(&g_dbg_lock);
    DWORD at = g_dbg_at;
    LeaveCriticalSection(&g_dbg_lock);
    return at && GetTickCount() - at < 500;
}

#include "record.inc"
#include "fight.inc"
#include "update.inc"

static void hooks_start(void)
{
    load_map();
    g_mem_offset = (intptr_t *)sym("g_xbox_mem_offset");
    g_tls_index = (DWORD *)sym("_tls_index");
    g_tls_start = sym("_tls_start");
    g_reg_esp = sym("g_esp"); g_reg_eax = sym("g_eax"); g_reg_ecx = sym("g_ecx");
    g_reg_edx = sym("g_edx"); g_reg_ebx = sym("g_ebx"); g_reg_esi = sym("g_esi"); g_reg_edi = sym("g_edi"); g_reg_ebp = sym("g_ebp");
    uint64_t lookup = sym("sub_00045180");
    if (g_mem_offset && g_tls_index && g_tls_start && g_reg_esp && g_reg_eax && lookup && MH_Initialize() == MH_OK &&
        MH_CreateHook((void *)lookup, (void *)hook_lookup, (void **)&g_lookup) == MH_OK && MH_EnableHook((void *)lookup) == MH_OK)
        logf_("string lookup hooked at %llx", (unsigned long long)lookup);
    else
        logf_("string lookup not hooked");
    InitializeCriticalSection(&g_dbg_lock);
    uint64_t dbgtext = sym("sub_001DC908");
    if (dbgtext && MH_CreateHook((void *)dbgtext, (void *)hook_dbgtext, (void **)&g_dbgtext) == MH_OK && MH_EnableHook((void *)dbgtext) == MH_OK)
        logf_("debug text hooked (the developer menu)");
    uint64_t movie_clock = sym("sub_0013B9A0");
    if (movie_clock && MH_CreateHook((void *)movie_clock, (void *)hook_movie_clock, (void **)&g_movie_clock_fn) == MH_OK &&
        MH_EnableHook((void *)movie_clock) == MH_OK)
        logf_("movie clock hooked at %llx", (unsigned long long)movie_clock);
    else
        logf_("movie clock not hooked: movie descriptions use time from the movie's start");
    fight_hooks_start();

}

/* ---- test input: access\inject.txt, one button name or "wait <ms>" a line ----------------------- */

typedef struct Press { WORD buttons; DWORD ms; char cmd[96]; } Press;

/* Research: snapshots of the game's memory, and the places that changed the way the screen did. */
#define GUEST_BYTES 0x08000000u   /* 0x00000000-0x03FFFFFF, then 0x80000000-0x83FFFFFF */
static uint32_t snap_va(uint32_t off) { return off < 0x04000000u ? off : 0x80000000u + (off - 0x04000000u); }
static uint8_t *g_snap[5];
static int g_nsnap;

static void snap(void)
{
    if (g_nsnap >= 5) { logf_("snap: no room"); return; }
    if (!g_snap[g_nsnap]) g_snap[g_nsnap] = (uint8_t *)VirtualAlloc(NULL, GUEST_BYTES, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint8_t *dst = g_snap[g_nsnap];
    if (!dst) { logf_("snap: out of memory"); return; }
    SIZE_T copied = 0;
    for (uint32_t va = 0; va < GUEST_BYTES; va += 0x1000) {
        SIZE_T got = 0;
        if (ReadProcessMemory(GetCurrentProcess(), guest(snap_va(va)), dst + va, 0x1000, &got)) copied += got;
        else memset(dst + va, 0xCD, 0x1000);
    }
    logf_("snap %d: %llu bytes", g_nsnap, (unsigned long long)copied);
    g_nsnap++;
}

/* "find v0 v1 v2 ...": places whose value in snapshot i is vi, as a byte, a 32-bit integer or a double. */
static void find(const char *args)
{
    double want[6]; int n = 0; char *end;
    const char *p = args;
    while (n < 6) { double v = strtod(p, &end); if (end == p) break; want[n++] = v; p = end; }
    if (n < 2 || n > g_nsnap) { logf_("find: %d values for %d snapshots", n, g_nsnap); return; }
    int hits = 0;
    for (uint32_t va = 0; va + 8 <= GUEST_BYTES && hits < 300; va++) {
        int ok8 = 1, ok32 = (va & 3) == 0, ok64 = (va & 3) == 0, okf = (va & 3) == 0;
        for (int i = 0; i < n; i++) {
            uint8_t *m = g_snap[i] + va;
            if (ok8 && m[0] != (uint8_t)want[i]) ok8 = 0;
            if (ok32 && *(int32_t *)m != (int32_t)want[i]) ok32 = 0;
            if (ok64) { double d; memcpy(&d, m, 8); if (d != want[i]) ok64 = 0; }
            if (okf) { float f; memcpy(&f, m, 4); if (f != (float)want[i]) okf = 0; }
        }
        /* A byte match inside a 32-bit match is the same place. */
        if (ok32) { logf_("find: %08X int32", snap_va(va)); hits++; }
        else if (ok64) { logf_("find: %08X double", snap_va(va)); hits++; }
        else if (okf) { logf_("find: %08X float", snap_va(va)); hits++; }
        else if (ok8 && !((va & 3) == 0 && 0)) {
            /* Skip bytes that are 0 or 1 everywhere they are asked (too common) unless the values differ widely. */
            logf_("find: %08X byte", snap_va(va)); hits++;
        }
    }
    logf_("find: %d places", hits);
}

/* "rel d0 d1 d2 ...": places whose value in snapshot i minus its value in snapshot 0 is di (d0 = 0),
 * for bytes, 16- and 32-bit integers, floats and doubles. */
static void findrel(const char *args)
{
    double want[6]; int n = 0; char *end;
    const char *p = args;
    while (n < 6) { double v = strtod(p, &end); if (end == p) break; want[n++] = v; p = end; }
    if (n < 2 || n > g_nsnap) { logf_("rel: %d values for %d snapshots", n, g_nsnap); return; }
    int hits = 0;
    for (uint32_t va = 0; va + 8 <= GUEST_BYTES && hits < 400; va++) {
        int ok8 = 1, ok16 = (va & 1) == 0, ok32 = (va & 3) == 0, okf = (va & 3) == 0, okd = (va & 3) == 0;
        uint8_t *b0 = g_snap[0] + va;
        if (b0[0] == 0xCD && b0[1] == 0xCD && b0[2] == 0xCD && b0[3] == 0xCD) { va += 0xFFF - (va & 0xFFF); continue; }
        for (int i = 1; i < n; i++) {
            uint8_t *m = g_snap[i] + va;
            if (ok8 && (int)(uint8_t)(m[0] - b0[0]) != ((int)want[i] & 0xFF)) ok8 = 0;
            if (ok16) { int16_t x, y; memcpy(&x, m, 2); memcpy(&y, b0, 2); if ((int16_t)(x - y) != (int16_t)want[i]) ok16 = 0; }
            if (ok32) { int32_t x, y; memcpy(&x, m, 4); memcpy(&y, b0, 4); if ((int32_t)(x - y) != (int32_t)want[i]) ok32 = 0; }
            if (okf) { float x, y; memcpy(&x, m, 4); memcpy(&y, b0, 4); if (x - y != (float)want[i] || x != x) okf = 0; }
            if (okd) { double x, y; memcpy(&x, m, 8); memcpy(&y, b0, 8); if (x - y != want[i] || x != x) okd = 0; }
        }
        if (ok32) { int32_t v; memcpy(&v, b0, 4); logf_("rel: %08X int32 from %d", snap_va(va), v); hits++; }
        else if (okd) { double v; memcpy(&v, b0, 8); logf_("rel: %08X double from %g", snap_va(va), v); hits++; }
        else if (okf) { float v; memcpy(&v, b0, 4); logf_("rel: %08X float from %g", snap_va(va), v); hits++; }
        else if (ok16) { int16_t v; memcpy(&v, b0, 2); logf_("rel: %08X int16 from %d", snap_va(va), v); hits++; }
        else if (ok8) { logf_("rel: %08X byte from %d", snap_va(va), b0[0]); hits++; }
    }
    logf_("rel: %d places", hits);
}

/* "step": with 5 snapshots taken at positions 0 1 2 1 0, places that moved in equal, non-zero steps. */
static void findstep(void)
{
    if (g_nsnap < 5) { logf_("step: needs 5 snapshots"); return; }
    int hits = 0;
    for (uint32_t va = 0; va + 8 <= GUEST_BYTES && hits < 400; va += 4) {
        uint8_t *m[5];
        for (int i = 0; i < 5; i++) m[i] = g_snap[i] + va;
        if (m[0][0] == 0xCD && m[0][1] == 0xCD && m[0][2] == 0xCD && m[0][3] == 0xCD) { va += 0xFFC - (va & 0xFFF); continue; }
        int32_t a[5]; float f[5];
        for (int i = 0; i < 5; i++) { memcpy(&a[i], m[i], 4); memcpy(&f[i], m[i], 4); }
        if (a[0] == a[4] && a[1] == a[3] && a[0] != a[1] && a[1] - a[0] == a[2] - a[1] && a[1] - a[0] > -100000 && a[1] - a[0] < 100000) {
            if (f[0] == f[0] && f[1] - f[0] == f[2] - f[1] && f[0] > -10000 && f[0] < 10000 && f[0] != 0 && (a[0] & 0x7F800000))
                logf_("step: %08X float %g %g %g", snap_va(va), f[0], f[1], f[2]);
            else
                logf_("step: %08X int %d %d %d", snap_va(va), a[0], a[1], a[2]);
            hits++;
        } else if (f[0] == f[4] && f[1] == f[3] && f[0] != f[1] && f[0] == f[0] && f[1] - f[0] == f[2] - f[1]) {
            logf_("step: %08X float %g %g %g", snap_va(va), f[0], f[1], f[2]);
            hits++;
        }
    }
    logf_("step: %d places", hits);
}

/* "cyc": with 5 snapshots at positions 0 1 2 1 0, places holding three different values in the pattern A B C B A. */
static void findcycle(void)
{
    if (g_nsnap < 5) { logf_("cyc: needs 5 snapshots"); return; }
    int hits = 0;
    for (uint32_t va = 0; va + 8 <= GUEST_BYTES && hits < 400; va += 2) {
        uint8_t *m[5];
        for (int i = 0; i < 5; i++) m[i] = g_snap[i] + va;
        if ((va & 0xFFF) == 0 && m[0][0] == 0xCD && m[0][1] == 0xCD && m[0][2] == 0xCD && m[0][3] == 0xCD) { va += 0xFFE; continue; }
        if (va >= 0x00F00000 && va < 0x00F80000) continue;     /* the main thread's stack */
        if ((va & 3) == 0) {
            int32_t a[5]; float f[5];
            for (int i = 0; i < 5; i++) { memcpy(&a[i], m[i], 4); memcpy(&f[i], m[i], 4); }
            if (a[0] == a[4] && a[1] == a[3] && a[0] != a[1] && a[1] != a[2] && a[0] != a[2]) {
                int small = a[0] > -100000 && a[0] < 100000 && a[1] > -100000 && a[1] < 100000 && a[2] > -100000 && a[2] < 100000;
                int fl = f[0] == f[0] && f[1] == f[1] && f[2] == f[2] && f[0] > -100000 && f[0] < 100000 && f[1] > -100000 && f[1] < 100000
                         && (a[0] & 0x7F800000) && (a[1] & 0x7F800000);
                if (small) { logf_("cyc: %08X int %d %d %d", snap_va(va), a[0], a[1], a[2]); hits++; }
                else if (fl) { logf_("cyc: %08X float %g %g %g", snap_va(va), f[0], f[1], f[2]); hits++; }
                continue;
            }
        }
        int16_t h[5];
        for (int i = 0; i < 5; i++) memcpy(&h[i], m[i], 2);
        if (h[0] == h[4] && h[1] == h[3] && h[0] != h[1] && h[1] != h[2] && h[0] != h[2] && h[0] >= 0 && h[0] < 1000 && h[1] >= 0 && h[1] < 1000 && h[2] >= 0 && h[2] < 1000) {
            logf_("cyc: %08X int16 %d %d %d", snap_va(va), h[0], h[1], h[2]); hits++;
        }
    }
    logf_("cyc: %d places", hits);
}

static void peek(const char *args)
{
    unsigned va = 0, len = 64;
    if (sscanf(args, "%x %u", &va, &len) < 1) return;
    char line[512]; size_t n = 0;
    for (unsigned i = 0; i < len && n + 4 < sizeof line; i++) n += snprintf(line + n, sizeof line - n, "%02X ", guest(va)[i]);
    logf_("peek %08X: %s", va, line);
}
/* "dump <name>": the interface heap 0x80000000-0x83FFFFFF to access\dump_<name>.bin (unreadable pages as CD). */
static void dump(const char *args)
{
    char name[32] = "x", path[MAX_PATH];
    sscanf(args, " %31s", name);
    snprintf(path, sizeof path, "%sdump_%s.bin", g_access, name);
    FILE *f = fopen(path, "wb");
    if (!f) { logf_("dump: cannot write %s", path); return; }
    static uint8_t page[0x1000];
    uint32_t from = !strncmp(name, "lo", 2) ? 0 : 0x80000000u;   /* "dump lo...": the low 64 MB */
    for (uint32_t va = from; va < from + 0x04000000u; va += 0x1000) {
        SIZE_T got = 0;
        if (!ReadProcessMemory(GetCurrentProcess(), guest(va), page, 0x1000, &got) || got != 0x1000) memset(page, 0xCD, 0x1000);
        fwrite(page, 1, 0x1000, f);
    }
    fclose(f);
    logf_("dump: %s written", path);
}
/* "objs": every placed object on screen, with its name, place, parent, opacity and words (research). */
static void list_objects(void)
{
    scan_placed();
    logf_("objs: %d on %s", g_nplaced, g_screen);
    for (int i = 0; i < g_nplaced; i++) {
        Placed *p = &g_placed[i];
        char t[256] = "";
        text_of(p, t, sizeof t);
        float alpha = 1; memcpy(&alpha, guest(p->va + 0x28), 4);
        uint32_t frame = 0, flags = 0;
        if (heap_ok(p->shows, 0x20)) { uint32_t *c = (uint32_t *)guest(p->shows); if (c[0] == 0x002BFF0Cu) { frame = c[6]; flags = c[7]; } }
        if (!p->name[0] && !t[0] && !frame) continue;
        logf_("obj %08X %-20s x %7.1f y %7.1f a %.2f parent %08X fr %u%s %s", p->va, p->name, p->x, p->y, alpha, p->parent, frame,
              (flags & 0x08000000u) ? " vis" : "", t);
    }
}

/* "deldumps": remove the research memory dumps (dump_*.bin, actors_*.bin) from the access folder. */
static void delete_dumps(void)
{
    char pat[MAX_PATH], path[MAX_PATH];
    int n = 0;
    for (int kind = 0; kind < 2; kind++) {
    snprintf(pat, sizeof pat, "%s%s", g_access, kind ? "actors_*.bin" : "dump_*.bin");
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            snprintf(path, sizeof path, "%s%s", g_access, fd.cFileName);
            if (DeleteFileA(path)) n++; else logf_("deldumps: could not delete %s (%lu)", fd.cFileName, GetLastError());
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    }
    logf_("deldumps: %d deleted", n);
}

/* "watch <seconds>": every 100 ms, the words at the addresses in access\watch.txt (research). */
static void watch_words(const char *args)
{
    int secs = 10;
    sscanf(args, "%d", &secs);
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%swatch.txt", g_access);
    FILE *f = fopen(path, "r");
    if (!f) return;
    static uint32_t addr[400];
    int n = 0;
    char line[64];
    while (n < 400 && fgets(line, sizeof line, f)) { unsigned a; if (sscanf(line, "%x", &a) == 1) addr[n++] = a; }
    fclose(f);
    for (int t = 0; t < secs * 10; t++) {
        char out[4000]; int k = 0;
        for (int i = 0; i < n && k + 8 < (int)sizeof out; i++) {
            uint32_t v = (addr[i] >= 0x80000000u ? heap_ok(addr[i], 4) : 1) ? *(uint32_t *)guest(addr[i]) : 0xFFFF;
            k += snprintf(out + k, sizeof out - k, "%X ", v > 0xFFFF ? 0xFFFF : v);
        }
        logf_("watch %d: %s", t, out);
        Sleep(100);
    }
}

static Press g_presses[1024];
static int g_npress, g_ipress;
static DWORD g_press_until;
static int g_press_phase;            /* 0 idle, 1 held, 2 released gap */

static WORD button_bits(const char *n)
{
    static const struct { const char *name; WORD bit; } b[] = {
        {"up", 0x0001}, {"down", 0x0002}, {"left", 0x0004}, {"right", 0x0008}, {"start", 0x0010}, {"back", 0x0020},
        {"l3", 0x0040}, {"r3", 0x0080}, {"lb", 0x0100}, {"rb", 0x0200}, {"a", 0x1000}, {"b", 0x2000}, {"x", 0x4000}, {"y", 0x8000},
        {"lt", 0x0400}, {"rt", 0x0800}};   /* the triggers: two unused button bits, turned into trigger pulls by pad_filter */
    WORD bits = 0;
    char word[32];
    while (sscanf(n, "%31[^+ \r\n]", word) == 1) {
        for (size_t i = 0; i < sizeof b / sizeof b[0]; i++) if (!_stricmp(word, b[i].name)) bits |= b[i].bit;
        n += strlen(word);
        while (*n == '+') n++;
        if (*n == ' ' || *n == '\r' || *n == '\n' || !*n) break;
    }
    return bits;
}

/* "fg": log which window is in front; "focus": bring the game's window to the front (testing only) */
static BOOL CALLBACK find_own_window(HWND h, LPARAM lp)
{
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(h) && !GetWindow(h, GW_OWNER)) { *(HWND *)lp = h; return FALSE; }
    return TRUE;
}
static void focus_cmd(int bring)
{
    HWND own = NULL; EnumWindows(find_own_window, (LPARAM)&own);
    HWND fg = GetForegroundWindow(); char t1[128] = "", t2[128] = ""; DWORD pid = 0;
    if (fg) { GetWindowTextA(fg, t1, sizeof t1); GetWindowThreadProcessId(fg, &pid); }
    if (own) GetWindowTextA(own, t2, sizeof t2);
    logf_("fg: in front \"%s\" (%s); game window \"%s\"", t1, pid == GetCurrentProcessId() ? "the game" : "another program", t2);
    if (bring && own && fg != own) {
        DWORD a = GetWindowThreadProcessId(fg, NULL), b = GetCurrentThreadId();
        AttachThreadInput(b, a, TRUE);
        keybd_event(VK_MENU, 0, 0, 0); keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
        ShowWindow(own, SW_RESTORE); SetForegroundWindow(own); BringWindowToTop(own); SetFocus(own);
        AttachThreadInput(b, a, FALSE);
        logf_("fg: brought the game to the front: %s", GetForegroundWindow() == own ? "yes" : "no");
    }
}

static void poll_inject(void)
{
    if (g_ipress < g_npress) {
        DWORD now = GetTickCount();
        if (now < g_press_until) return;
        if (g_press_phase == 1) { g_inject_buttons = 0; g_press_phase = 2; g_press_until = now + 200; return; }
        Press *p = &g_presses[g_ipress++];
        if (p->cmd[0]) {
            if (!strcmp(p->cmd, "snap")) snap();
            else if (!strcmp(p->cmd, "clear")) { g_nsnap = 0; logf_("snapshots cleared"); }
            else if (!strncmp(p->cmd, "find", 4)) find(p->cmd + 4);
            else if (!strncmp(p->cmd, "peek", 4)) peek(p->cmd + 4);
            else if (!strncmp(p->cmd, "rel", 3)) findrel(p->cmd + 3);
            else if (!strcmp(p->cmd, "step")) findstep();
            else if (!strncmp(p->cmd, "cyc", 3)) findcycle();
            else if (!strncmp(p->cmd, "dump", 4)) dump(p->cmd + 4);
            else if (!strncmp(p->cmd, "objs", 4)) list_objects();
            else if (!strncmp(p->cmd, "deldumps", 8)) delete_dumps();
            else if (!strcmp(p->cmd, "fg")) focus_cmd(0);
            else if (!strcmp(p->cmd, "focus")) focus_cmd(1);
            else if (!strncmp(p->cmd, "tutorial", 8)) tutorial_begin();
            else if (!strncmp(p->cmd, "delcaptures", 11)) delete_captures();
            else if (!strncmp(p->cmd, "scene ", 6)) scenes_queue(p->cmd + 6);
            else if (!strncmp(p->cmd, "rectest", 7)) rec_request("test", "a test from inject.txt", 2000, 0);
            else if (!strncmp(p->cmd, "shot", 4)) {   /* one picture, named after the shop item on screen */
                int len = 0; g_grab_full = 1; unsigned char *jpg = rec_grab(&len); g_grab_full = 0;
                char dir[MAX_PATH], path[MAX_PATH], nm[128];
                snprintf(nm, sizeof nm, "%s", p->cmd[4] == ' ' ? p->cmd + 5 : (g_shop_item[0] ? g_shop_item : "shot"));
                for (char *c = nm; *c; c++) if (strchr("\\/:*?\"<>|", *c)) *c = '_';
                snprintf(dir, sizeof dir, "%scaptures", g_access); CreateDirectoryA(dir, NULL);
                snprintf(dir, sizeof dir, "%scaptures\\shots", g_access); CreateDirectoryA(dir, NULL);
                snprintf(path, sizeof path, "%s\\%s.jpg", dir, nm);
                if (jpg) { FILE *f = fopen(path, "wb"); if (f) { fwrite(jpg, 1, len, f); fclose(f); } free(jpg); logf_("shot: %s", path); }
                else logf_("shot: no picture");
            }
            else if (!strncmp(p->cmd, "watch", 5)) watch_words(p->cmd + 5);
            else if (!strncmp(p->cmd, "counter ", 8)) {   /* test: auto counter delay in ms (-1 off), and the button */
                int ms = -1, dur = 90; unsigned btn = 0x4000; sscanf(p->cmd + 8, "%d %x %d", &ms, &btn, &dur);
                g_counter_delay = ms; g_counter_button = (WORD)btn; g_counter_dur = dur; logf_("test: auto counter %d ms, button %04X, %d ms", ms, btn, dur);
            }
            else if (!strncmp(p->cmd, "sresp ", 6)) {   /* test: press after an opponent's strike starts: ms button dur */
                int ms = -1, dur = 300; unsigned btn = 0x0200; sscanf(p->cmd + 6, "%d %x %d", &ms, &btn, &dur);
                g_sresp_delay = ms; g_sresp_button = (WORD)btn; g_sresp_dur = dur; logf_("test: strike response %d ms, button %04X, %d ms", ms, btn, dur);
            }
            else if (!strncmp(p->cmd, "getup ", 6)) { g_getup = atoi(p->cmd + 6); logf_("test: get up %ld", g_getup); }
            else if (!strncmp(p->cmd, "steplog ", 8)) { g_steplog = atoi(p->cmd + 8); logf_("test: step log %ld", g_steplog);
            }
            else if (!strncmp(p->cmd, "posrel ", 7)) {   /* test: put a fighter d units from you, along x */
                int slot = 1; float d = 10;
                if (sscanf(p->cmd + 7, "%d %f", &slot, &d) == 2 && slot >= 0 && slot < 4 && actor_active(slot) && human_slot() >= 0) {
                    int me = human_slot();
                    float x = memf(actor(me) + F_POS_X) + d, z = memf(actor(me) + F_POS_Z);
                    memcpy(guest(actor(slot) + F_POS_X), &x, 4); memcpy(guest(actor(slot) + F_POS_Z), &z, 4);
                    logf_("test: slot %d put %.1f from you", slot, d);
                }
            }
            else if (!strncmp(p->cmd, "pos ", 4)) {   /* test: move a fighter (x z) */
                int slot = 1; float x = 0, z = 0;
                if (sscanf(p->cmd + 4, "%d %f %f", &slot, &x, &z) == 3 && slot >= 0 && slot < 4 && actor_active(slot)) {
                    memcpy(guest(actor(slot) + F_POS_X), &x, 4); memcpy(guest(actor(slot) + F_POS_Z), &z, 4);
                    logf_("test: slot %d moved to %.1f %.1f", slot, x, z);
                }
            }
            else if (!strncmp(p->cmd, "hp ", 3)) {   /* test: set a fighter's health to a percentage */
                int slot = 1, pct = 50;
                sscanf(p->cmd + 3, "%d %d", &slot, &pct);
                if (slot >= 0 && slot < 4 && actor_active(slot)) {
                    float mh = memf(actor(slot) + F_HEALTH_MAX), h = mh * pct / 100.0f;
                    memcpy(guest(actor(slot) + F_HEALTH), &h, 4);
                    logf_("test: slot %d health set to %d%%", slot, pct);
                }
            }
            else if (!strncmp(p->cmd, "rs ", 3)) {
                char dir[16] = ""; int ms = 300;
                sscanf(p->cmd + 3, "%15s %d", dir, &ms);
                g_rs_x = !strcmp(dir, "left") ? -32000 : !strcmp(dir, "right") ? 32000 : 0;
                g_rs_y = !strcmp(dir, "down") ? -32000 : !strcmp(dir, "up") ? 32000 : 0;
                g_rs_until = GetTickCount() + ms;
            }
            else if (!strncmp(p->cmd, "ls ", 3)) {   /* test: push the left stick ("ls up 500", "ls 0.7 -0.7 500") */
                char d1[16] = ""; float fx = 0, fy = 0; int ms = 300;
                if (sscanf(p->cmd + 3, "%f %f %d", &fx, &fy, &ms) == 3) { g_ls_x = (SHORT)(fx * 32000); g_ls_y = (SHORT)(fy * 32000); }
                else {
                    sscanf(p->cmd + 3, "%15s %d", d1, &ms);
                    g_ls_x = !strcmp(d1, "left") ? -32000 : !strcmp(d1, "right") ? 32000 : 0;
                    g_ls_y = !strcmp(d1, "down") ? -32000 : !strcmp(d1, "up") ? 32000 : 0;
                }
                g_ls_until = GetTickCount() + ms;
                g_press_until = g_ls_until;   /* the next step waits for the push */
            }
            else if (!strncmp(p->cmd, "actors", 6)) {   /* research: the four fighter records to access\actors_<name>.bin */
                char nm[32] = "x", path[MAX_PATH]; sscanf(p->cmd + 6, " %31s", nm);
                snprintf(path, sizeof path, "%sactors_%s.bin", g_access, nm);
                FILE *f = fopen(path, "wb");
                if (f) { fwrite(guest(ACTORS), 1, 4 * ACTOR_STRIDE, f); fclose(f); }
                for (int s = 0; s < 4; s++) if (actor_active(s))
                    { float hx = 0, hz = 0, hd = hazard_near(memf(actor(s) + F_POS_X), memf(actor(s) + F_POS_Z), &hx, &hz);
                      logf_("actors %s: slot %d at %.2f %.2f health %.0f, hazard %.1f away at %.1f %.1f", nm, s, memf(actor(s) + F_POS_X), memf(actor(s) + F_POS_Z), memf(actor(s) + F_HEALTH), hd, hx, hz); }
            }
            else if (!strncmp(p->cmd, "probe", 5)) { g_probe = atoi(p->cmd + 5); logf_("probe: next %ld lookups", g_probe); }
            return;
        }
        g_press_phase = p->buttons ? 1 : 0;
        g_inject_buttons = p->buttons;
        g_press_until = now + p->ms;
        return;
    }
    g_inject_buttons = 0;
    char path[MAX_PATH], line[128];
    snprintf(path, sizeof path, "%sinject.txt", g_access);
    FILE *f = fopen(path, "r");
    if (!f) return;
    g_npress = g_ipress = 0;
    while (fgets(line, sizeof line, f) && g_npress < (int)(sizeof g_presses / sizeof g_presses[0]) - 1) {
        int ms;
        memset(&g_presses[g_npress], 0, sizeof g_presses[0]);
        if (sscanf(line, "wait %d", &ms) == 1) { g_presses[g_npress++].ms = (DWORD)ms; continue; }
        char held[64];
        if (sscanf(line, "hold %d %63s", &ms, held) == 2) {
            WORD hb = button_bits(held);
            if (hb) { g_presses[g_npress].buttons = hb; g_presses[g_npress++].ms = (DWORD)ms; }
            continue;
        }
        if (!strncmp(line, "snap", 4) || !strncmp(line, "clear", 5) || !strncmp(line, "find", 4) || !strncmp(line, "peek", 4) || !strncmp(line, "rel", 3) || !strncmp(line, "step", 4) || !strncmp(line, "cyc", 3) || !strncmp(line, "dump", 4) || !strncmp(line, "probe", 5) || !strncmp(line, "objs", 4) || !strncmp(line, "deldumps", 8) || !strncmp(line, "tutorial", 8) || !strncmp(line, "watch", 5) || !strncmp(line, "rs ", 3) || !strncmp(line, "hp ", 3) || !strncmp(line, "rectest", 7) || !strncmp(line, "shot", 4) || !strncmp(line, "delcaptures", 11) || !strncmp(line, "scene ", 6) || !strncmp(line, "ls ", 3) || !strncmp(line, "actors", 6) || !strncmp(line, "pos ", 4) || !strncmp(line, "posrel ", 7) || !strncmp(line, "counter ", 8) || !strncmp(line, "sresp ", 6) || !strncmp(line, "steplog ", 8) || !strncmp(line, "getup ", 6) || !strncmp(line, "fg", 2) || !strncmp(line, "focus", 5)) {
            snprintf(g_presses[g_npress].cmd, sizeof g_presses[0].cmd, "%.*s", (int)strcspn(line, "\r\n"), line);
            g_npress++;
            continue;
        }
        WORD bits = button_bits(line);
        if (bits) { g_presses[g_npress].buttons = bits; g_presses[g_npress++].ms = 150; }
    }
    fclose(f);
    DeleteFileA(path);
    logf_("inject: %d steps", g_npress);
}


static char g_self[MAX_PATH];     /* the loader, xinput1_4.dll */

/* ---- the worker -------------------------------------------------------------------------------- */

static DWORD WINAPI worker(LPVOID unused)
{
    (void)unused;
    hooks_start();
    speech_start();
    say("Def Jam Access loaded.", 0);
    while (!g_closing && !g_unloading) {
        WaitForSingleObject(g_wake, 50);
        fight_poll();
        scenes_tick();
        devmenu_poll();
            pause_poll();
            tutorial_poll();
            summary_poll();
            rewards_poll();
            if (g_card_at && GetTickCount() - g_card_at > 400) {
                scan_placed();
                if (check_stats_card(0) || GetTickCount() - g_card_at > 4000) g_card_at = 0;
            }
        if (g_closing || g_unloading) break;
        for (;;) {
            EnterCriticalSection(&g_ev_lock);
            Event *e = g_ev_head;
            if (e) { g_ev_head = e->next; if (!g_ev_head) g_ev_tail = NULL; }
            LeaveCriticalSection(&g_ev_lock);
            if (!e) break;
            handle(e);
            free(e);
        }
        tick_description();
        flush_text(0);
        poll_inject();
        if (g_screen_at && GetTickCount() - g_screen_at > 700) { g_screen_at = 0; scan_clips(); logf_("menu: %d clips on %s", g_nclip, g_screen); }
        if (g_choice_until && GetTickCount() >= g_choice_next) {
            int initial = g_choice_initial;
            if (check_choices(initial)) {
                g_choice_until = 0;
                g_menu_check_at = 0;      /* a message box answered the pad, not the menu behind it */
            } else if (GetTickCount() >= g_choice_until) g_choice_until = 0;
            else g_choice_next = GetTickCount() + 50;
        }
        if (g_menu_check_at && GetTickCount() >= g_menu_check_at) { g_menu_check_at = 0; check_menu(); }
        {   /* The game prints only its first 4000 front-end calls, and every screen the mod reads comes from
             * them: keep its count low so they never stop (long sessions went quiet after a while). */
            static DWORD fc_at;
            if (GetTickCount() - fc_at > 1000) {
                fc_at = GetTickCount();
                volatile long *printed = (volatile long *)sym("funccall_hook.printed");
                if (printed && *printed > 2000) { logf_("front end: call count %ld reset", *printed); *printed = 0; }
            }
        }
        {   /* the shop grid changes without a move sound too (back from an item's colours) */
            static DWORD shop_poll;
            if (!g_choice_until && is_shop_screen() && GetTickCount() - shop_poll > 200) {
                shop_poll = GetTickCount(); scan_placed(); check_shop_grid(0);
            }
        }
        if (g_value_at && GetTickCount() - g_value_at >= 150) {
            g_value_at = 0;
            say(g_value_words, 1);
            snprintf(g_current_item, sizeof g_current_item, "%s", g_value_words); g_current_at = GetTickCount();
            g_repeat_at = 0;
        }
        if (g_repeat_at && GetTickCount() >= g_repeat_at) {
            g_repeat_at = 0;
            int skip = 0;
            if (is_shop_screen() && placed_named("hilite")) {
                /* in the shop the same sound is "back" from an item's colours: say the grid if it changed */
                static int waited;
                if (!waited) { waited = 1; g_repeat_at = GetTickCount() + 300; skip = 1; }
                else { waited = 0; scan_placed(); skip = check_shop_grid(0) != 3; }
            }
            /* the highlight did move after all (the map plays this sound with its move sound): the new place was said */
            if (g_current_at != g_repeat_item_at) skip = 1;
            if (!skip && g_current_item[0]) { char line[300]; snprintf(line, sizeof line, "%s", g_current_item); say(line, 1); }
        }
        speech_settings();
        for (;;) {
            EnterCriticalSection(&g_say_lock);
            Say *s = g_say_head;
            if (s) { g_say_head = s->next; if (!g_say_head) g_say_tail = NULL; }
            LeaveCriticalSection(&g_say_lock);
            if (!s) break;
            speak_now(s->text, s->interrupt);
            free(s->text);
            free(s);
        }
    }
    if (g_backend && g_stop) g_stop(g_backend);
    if (g_closing) {
        apply_pending(1);
        logf_("the game closed: speech stopped, Def Jam Access closed");
    } else logf_("Def Jam Access stopped for an update");
    SetEvent(g_closed);
    return 0;
}

/* ---- the game ending ----------------------------------------------------------------------------
 * Closing the window ends the game with TerminateProcess, which runs no clean-up at all, so every way
 * the game can end itself is caught here first: the worker stops speech and logs, then the game goes on. */
static void game_ending(const char *how)
{
    if (!g_single || InterlockedExchange(&g_closing, 1)) return;
    {   /* for a report: was it a key (Alt+F4), and what window was in front */
        char title[128] = "";
        HWND fg = GetForegroundWindow();
        if (fg) GetWindowTextA(fg, title, sizeof title);
        logf_("the game is ending (%s); Alt %s, F4 %s; in front: %s", how, (GetAsyncKeyState(VK_MENU) & 0x8000) ? "down" : "up",
              (GetAsyncKeyState(VK_F4) & 0x8000) ? "down" : "up", title[0] ? title : "(none)");
    }
    SetEvent(g_wake);
    if (g_closed) WaitForSingleObject(g_closed, 1500);
}

typedef BOOL (WINAPI *terminate_fn)(HANDLE, UINT);
typedef void (WINAPI *exitprocess_fn)(UINT);
typedef void (__cdecl *exit_fn)(int);
static terminate_fn g_TerminateProcess;
static exitprocess_fn g_ExitProcess;
static exit_fn g_exit, g__exit, g__Exit;

static BOOL WINAPI hook_TerminateProcess(HANDLE h, UINT code)
{
    if (h == GetCurrentProcess() || GetProcessId(h) == GetCurrentProcessId()) game_ending("TerminateProcess");
    return g_TerminateProcess(h, code);
}
static void WINAPI hook_ExitProcess(UINT code) { game_ending("ExitProcess"); g_ExitProcess(code); }
static void __cdecl hook_exit(int code) { game_ending("exit"); g_exit(code); }
static void __cdecl hook__exit(int code) { game_ending("_exit"); g__exit(code); }
static void __cdecl hook__Exit(int code) { game_ending("_Exit"); g__Exit(code); }

/* Story scenes on demand, through the port's own scene player (src/hooks/scene_launcher.c in the game's
   source): scene_launcher_request(index) plays one in the game's developer cinema mode, which then goes
   back to the main menu. inject.txt "scene sc05" plays one; "scene all" plays, one after another, every
   scene that has no description yet, so the recorder keeps its pictures. */
static char g_scene_q[48][8];
static int g_scene_qn, g_scene_qi;
static DWORD g_scene_idle_at;
static void scenes_queue(const char *arg)
{
    static const char *all[] = {"sc00","sc01","sc02","sc03","sc04","sc05","sc06","sc07","sc07a","sc07b","sc08","sc09","sc10",
        "sc11","sc12","sc13","sc14","sc15","sc16","sc17","sc18","sc19","sc20","sc21","gf1a","gf1b","gf1b1","gf1b2","gf1b3",
        "gf1b4","gf1c","gf1d","gf2a","gf2b","gf2c","gf2d","gf2e","gf3a","gf3b","gf3c", NULL};
    char a2[16];
    while (*arg == ' ') arg++;
    snprintf(a2, sizeof a2, "%.15s", arg); a2[strcspn(a2, "\r\n ")] = 0;
    g_scene_qn = g_scene_qi = 0;
    if (strcmp(a2, "all")) snprintf(g_scene_q[g_scene_qn++], 8, "%.7s", a2);
    else for (int i = 0; all[i] && g_scene_qn < 48; i++) {
        char path[MAX_PATH]; snprintf(path, sizeof path, "%sdescriptions\\%s.txt", g_access, all[i]);
        if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) continue;    /* described already */
        snprintf(g_scene_q[g_scene_qn++], 8, "%s", all[i]);
    }
    g_scene_idle_at = GetTickCount();
    logf_("scenes: %d queued", g_scene_qn);
}
static void scenes_tick(void)
{
    if (g_scene_qi >= g_scene_qn) return;
    typedef void (*req_fn)(int); typedef int (*int_fn)(void); typedef int (*find_fn)(const char *); typedef void (*dev_fn)(int);
    req_fn request = (req_fn)sym("scene_launcher_request");
    int_fn playing = (int_fn)sym("scene_launcher_playing"), dev_active = (int_fn)sym("dev_module_active");
    find_fn find = (find_fn)sym("scene_launcher_find");
    dev_fn dev_request = (dev_fn)sym("dev_module_request");
    if (!request || !playing || !find || !dev_request || !dev_active) { logf_("scenes: the scene player was not found"); g_scene_qn = 0; return; }
    DWORD now = GetTickCount();
    static int waiting_start; static DWORD asked_at;
    if (playing() >= 0) { g_scene_idle_at = now; waiting_start = 0; return; }
    if (waiting_start && now - asked_at < 20000) return;      /* asked: give it time to load */
    waiting_start = 0;
    if (now - g_scene_idle_at < 8000) return;                 /* back at the menu: let it settle */
    const char *name = g_scene_q[g_scene_qi++];
    int idx = find(name);
    logf_("scenes: playing %s (scene %d), %d of %d", name, idx, g_scene_qi, g_scene_qn);
    if (idx < 0) return;
    int active = dev_active();
    request(idx);
    dev_request(active ? 0 : 1);
    waiting_start = 1; asked_at = now;
}

static HANDLE g_worker;

/* Started by the loader, inside defjam_recomp.exe only and one copy at a time. */
__declspec(dllexport) int core_start(volatile WORD *inject)
{
    if (inject) g_inject = inject;
    HMODULE loader = GetModuleHandleA("xinput1_4.dll");
    if (loader) GetModuleFileNameA(loader, g_self, MAX_PATH);
    GetModuleFileNameA(NULL, g_dir, MAX_PATH);
    char *slash = strrchr(g_dir, '\\');
    if (slash) slash[1] = 0;
    snprintf(g_access, sizeof g_access, "%saccess\\", g_dir);
    CreateDirectoryA(g_access, NULL);
    load_keys();
    InitializeCriticalSection(&g_log_lock);
    InitializeCriticalSection(&g_say_lock);
    InitializeCriticalSection(&g_ev_lock);
    g_wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    g_closed = CreateEventA(NULL, TRUE, FALSE, NULL);
    g_single = (HANDLE)1;
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%saccess.log", g_access);
    /* A reload adds to the log of this run; a new run starts it again. */
    static const char *mode = "w";
    {
        char marker[64];
        snprintf(marker, sizeof marker, "Local\\DefJamAccessRun%lu", GetCurrentProcessId());
        HANDLE run = CreateEventA(NULL, TRUE, FALSE, marker);
        if (run && GetLastError() == ERROR_ALREADY_EXISTS) mode = "a";
    }
    if (mode[0] == 'w') {   /* the last run's log is kept for a problem report */
        char prev[MAX_PATH];
        snprintf(prev, sizeof prev, "%saccess-previous.log", g_access);
        MoveFileExA(path, prev, MOVEFILE_REPLACE_EXISTING);
    }
    g_log = fopen(path, mode);
    logf_("Def Jam Access " MOD_VERSION " in %s (process %lu)%s", g_dir, GetCurrentProcessId(), mode[0] == 'a' ? ": reloaded" : "");
    if (mode[0] == 'a') {   /* a live update: carry on from the screen the last core was on */
        char v[8];
        if (GetEnvironmentVariableA("DJACCESS_ANY_SCREEN", v, sizeof v)) g_any_screen = 1;
        if (GetEnvironmentVariableA("DJACCESS_TUTORIAL", v, sizeof v)) g_tutorial_carry = 1;
        if (GetEnvironmentVariableA("DJACCESS_SCREEN", g_screen, sizeof g_screen) >= sizeof g_screen) g_screen[0] = 0;
        if (g_screen[0]) logf_("still on %s", g_screen);
    }
    {   /* the loader an update replaced last time */
        char old[MAX_PATH];
        snprintf(old, sizeof old, "%s.old", g_self);
        DeleteFileA(old);
    }

    HMODULE game = GetModuleHandleA(NULL);
    if (hook_import(game, "api-ms-win-crt-stdio-l1-1-0.dll", "__stdio_common_vfprintf", (void *)hook_vfprintf, (void **)&g_vfprintf))
        logf_("listening to the game's log");
    else
        logf_("the game's fprintf was not found: no events");
    int ends = hook_import(game, "KERNEL32.dll", "TerminateProcess", (void *)hook_TerminateProcess, (void **)&g_TerminateProcess)
             + hook_import(game, "KERNEL32.dll", "ExitProcess", (void *)hook_ExitProcess, (void **)&g_ExitProcess)
             + hook_import(game, "api-ms-win-crt-runtime-l1-1-0.dll", "exit", (void *)hook_exit, (void **)&g_exit)
             + hook_import(game, "api-ms-win-crt-runtime-l1-1-0.dll", "_exit", (void *)hook__exit, (void **)&g__exit)
             + hook_import(game, "api-ms-win-crt-runtime-l1-1-0.dll", "_Exit", (void *)hook__Exit, (void **)&g__Exit);
    logf_("watching %d ways the game can end", ends);
    load_strings();
    load_tables();

    settings_load();
    fight_load();
    audio_start();
    g_worker = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    rec_start();
    update_start(mode[0] == 'a');
    return 1;
}

/* Stopped by the loader before a new copy replaces this one: speech and the worker stop, the game's
 * functions and import slots are put back, and nothing of this copy is left running. */
__declspec(dllexport) void core_stop(void)
{
    InterlockedExchange(&g_unloading, 1);
    SetEnvironmentVariableA("DJACCESS_SCREEN", g_screen[0] ? g_screen : NULL);   /* the next core picks up here */
    SetEnvironmentVariableA("DJACCESS_ANY_SCREEN", g_any_screen ? "1" : NULL);
    SetEnvironmentVariableA("DJACCESS_TUTORIAL", g_tutorial ? "1" : NULL);
    SetEvent(g_wake);
    if (g_worker) { WaitForSingleObject(g_worker, 3000); CloseHandle(g_worker); g_worker = NULL; }
    if (g_update_thread) { WaitForSingleObject(g_update_thread, 25000); CloseHandle(g_update_thread); g_update_thread = NULL; }
    rec_end();
    MH_DisableHook(MH_ALL_HOOKS);
    audio_stop();
    for (int i = 0; i < g_nslots; i++) {
        DWORD old;
        VirtualProtect(g_slots[i].slot, sizeof(void *), PAGE_READWRITE, &old);
        *g_slots[i].slot = g_slots[i].original;
        VirtualProtect(g_slots[i].slot, sizeof(void *), old, &old);
    }
    g_nslots = 0;
    Sleep(300);                     /* calls already inside this copy finish */
    MH_Uninitialize();
    logf_("Def Jam Access unloaded for an update");
    if (g_log) { fclose(g_log); g_log = NULL; }
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(self);
    return TRUE;
}
