/* Def Jam Access loader: the game loads this as xinput1_4.dll (it imports that by name, and Windows
 * looks beside the program first). Every XInput call is passed on to the real one in System32.
 *
 * The mod itself is access\core.dll. A copy of it is loaded (so the file itself is never locked), and
 * when core.dll changes the running mod is stopped, unloaded and the new one started: the mod updates
 * while the game runs. Only inside defjam_recomp.exe, and only one copy at a time. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ---- the real XInput --------------------------------------------------------------------------- */

static HMODULE g_xinput;
static FARPROC xi(const char *name)
{
    if (!g_xinput) {
        char path[MAX_PATH];
        GetSystemDirectoryA(path, MAX_PATH);
        strcat(path, "\\xinput1_4.dll");
        g_xinput = LoadLibraryA(path);
    }
    return g_xinput ? GetProcAddress(g_xinput, name) : NULL;
}

typedef DWORD (WINAPI *xi_state_fn)(DWORD, void *);
typedef DWORD (WINAPI *xi_set_fn)(DWORD, void *);
typedef DWORD (WINAPI *xi_caps_fn)(DWORD, DWORD, void *);
typedef void (WINAPI *xi_enable_fn)(BOOL);
typedef DWORD (WINAPI *xi_batt_fn)(DWORD, BYTE, void *);
typedef DWORD (WINAPI *xi_key_fn)(DWORD, DWORD, void *);
typedef DWORD (WINAPI *xi_audio_fn)(DWORD, LPWSTR, UINT *, LPWSTR, UINT *);
typedef DWORD (WINAPI *xi_d1_fn)(DWORD);
typedef DWORD (WINAPI *xi_wait_fn)(DWORD, DWORD, void *);
typedef DWORD (WINAPI *xi_capsex_fn)(DWORD, DWORD, DWORD, void *);

#define ORD(n) ((const char *)(uintptr_t)(n))
/* Buttons the mod presses for testing (access\inject.txt): ORed into pad 0 while held. */
static volatile WORD g_inject_buttons;
static void inject_into(DWORD i, void *s, DWORD r)
{
    if (i == 0 && r == ERROR_SUCCESS && g_inject_buttons) {
        WORD *buttons = (WORD *)((BYTE *)s + 4);      /* XINPUT_STATE: dwPacketNumber, then wButtons */
        *buttons |= g_inject_buttons;
        (*(DWORD *)s)++;
    }
}
__declspec(dllexport) DWORD WINAPI XInputGetState(DWORD i, void *s) { xi_state_fn f = (xi_state_fn)xi("XInputGetState"); DWORD r = f ? f(i, s) : ERROR_DEVICE_NOT_CONNECTED; inject_into(i, s, r); return r; }
__declspec(dllexport) DWORD WINAPI XInputSetState(DWORD i, void *s) { xi_set_fn f = (xi_set_fn)xi("XInputSetState"); return f ? f(i, s) : ERROR_DEVICE_NOT_CONNECTED; }
__declspec(dllexport) DWORD WINAPI XInputGetCapabilities(DWORD i, DWORD fl, void *c) { xi_caps_fn f = (xi_caps_fn)xi("XInputGetCapabilities"); return f ? f(i, fl, c) : ERROR_DEVICE_NOT_CONNECTED; }
__declspec(dllexport) void WINAPI XInputEnable(BOOL e) { xi_enable_fn f = (xi_enable_fn)xi("XInputEnable"); if (f) f(e); }
__declspec(dllexport) DWORD WINAPI XInputGetBatteryInformation(DWORD i, BYTE t, void *b) { xi_batt_fn f = (xi_batt_fn)xi("XInputGetBatteryInformation"); return f ? f(i, t, b) : ERROR_DEVICE_NOT_CONNECTED; }
__declspec(dllexport) DWORD WINAPI XInputGetKeystroke(DWORD i, DWORD r, void *k) { xi_key_fn f = (xi_key_fn)xi("XInputGetKeystroke"); return f ? f(i, r, k) : ERROR_DEVICE_NOT_CONNECTED; }
__declspec(dllexport) DWORD WINAPI XInputGetAudioDeviceIds(DWORD i, LPWSTR a, UINT *b, LPWSTR c, UINT *d) { xi_audio_fn f = (xi_audio_fn)xi("XInputGetAudioDeviceIds"); return f ? f(i, a, b, c, d) : ERROR_DEVICE_NOT_CONNECTED; }
__declspec(dllexport) DWORD WINAPI XInputGetStateEx(DWORD i, void *s) { xi_state_fn f = (xi_state_fn)xi(ORD(100)); DWORD r = f ? f(i, s) : ERROR_DEVICE_NOT_CONNECTED; inject_into(i, s, r); return r; }
__declspec(dllexport) DWORD WINAPI XInputWaitForGuideButton(DWORD i, DWORD fl, void *o) { xi_wait_fn f = (xi_wait_fn)xi(ORD(101)); return f ? f(i, fl, o) : ERROR_DEVICE_NOT_CONNECTED; }
__declspec(dllexport) DWORD WINAPI XInputCancelGuideButtonWait(DWORD i) { xi_d1_fn f = (xi_d1_fn)xi(ORD(102)); return f ? f(i) : ERROR_DEVICE_NOT_CONNECTED; }
__declspec(dllexport) DWORD WINAPI XInputPowerOffController(DWORD i) { xi_d1_fn f = (xi_d1_fn)xi(ORD(103)); return f ? f(i) : ERROR_DEVICE_NOT_CONNECTED; }
__declspec(dllexport) DWORD WINAPI XInputGetBaseBusInformation(DWORD i, void *o) { xi_state_fn f = (xi_state_fn)xi(ORD(104)); return f ? f(i, o) : ERROR_DEVICE_NOT_CONNECTED; }
__declspec(dllexport) DWORD WINAPI XInputGetCapabilitiesEx(DWORD a, DWORD i, DWORD fl, void *c) { xi_capsex_fn f = (xi_capsex_fn)xi(ORD(108)); return f ? f(a, i, fl, c) : ERROR_DEVICE_NOT_CONNECTED; }

/* ---- the mod: access\core.dll, reloaded when it changes ------------------------------------------ */

typedef int (*core_start_fn)(volatile WORD *inject);
typedef void (*core_stop_fn)(void);
static char g_access[MAX_PATH];
static HMODULE g_core;
static core_stop_fn g_core_stop;
static char g_running[MAX_PATH];      /* the copy now loaded */
static int g_generation;

static int stamp(const char *path, ULONGLONG *when, ULONGLONG *size)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a)) return 0;
    *when = ((ULONGLONG)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime;
    *size = ((ULONGLONG)a.nFileSizeHigh << 32) | a.nFileSizeLow;
    return 1;
}

static void load_core(void)
{
    char src[MAX_PATH];
    snprintf(src, sizeof src, "%score.dll", g_access);
    snprintf(g_running, sizeof g_running, "%score_running_%lu_%d.dll", g_access, GetCurrentProcessId(), ++g_generation);
    if (!CopyFileA(src, g_running, FALSE)) return;
    g_core = LoadLibraryA(g_running);
    if (!g_core) return;
    core_start_fn start = (core_start_fn)GetProcAddress(g_core, "core_start");
    g_core_stop = (core_stop_fn)GetProcAddress(g_core, "core_stop");
    if (start) start(&g_inject_buttons);
}

static void unload_core(void)
{
    if (!g_core) return;
    if (g_core_stop) g_core_stop();
    FreeLibrary(g_core);
    g_core = NULL;
    DeleteFileA(g_running);
}

/* An update the mod downloaded but could not put in place while it was in use (access\update\ holds the
 * files in the same folders as beside the game): put in place now, before anything uses them. This
 * loader is renamed .old to make way for a new one (a running program can be renamed, not overwritten). */
static void apply_walk(const char *base, const char *dir, const char *rel)
{
    char pattern[MAX_PATH];
    snprintf(pattern, sizeof pattern, "%s%s*", dir, rel);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        char r[MAX_PATH], from[MAX_PATH], to[MAX_PATH];
        snprintf(r, sizeof r, "%s%s", rel, fd.cFileName);
        snprintf(from, sizeof from, "%s%s", dir, r);
        snprintf(to, sizeof to, "%s%s", base, r);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            CreateDirectoryA(to, NULL);
            strncat(r, "\\", sizeof r - strlen(r) - 1);
            apply_walk(base, dir, r);
            RemoveDirectoryA(from);
            continue;
        }
        if (!_stricmp(r, "xinput1_4.dll")) {
            char old[MAX_PATH];
            snprintf(old, sizeof old, "%s.old", to);
            DeleteFileA(old);
            MoveFileExA(to, old, MOVEFILE_REPLACE_EXISTING);
        }
        MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static DWORD WINAPI watcher(LPVOID unused)
{
    (void)unused;
    char src[MAX_PATH], pattern[MAX_PATH], old[MAX_PATH];
    /* copies left by an earlier run */
    snprintf(pattern, sizeof pattern, "%score_running_*.dll", g_access);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do { snprintf(old, sizeof old, "%s%s", g_access, fd.cFileName); DeleteFileA(old); } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    {
        char base[MAX_PATH], dir[MAX_PATH];
        snprintf(base, sizeof base, "%s", g_access);
        base[strlen(base) - 7] = 0;                       /* the game's folder: g_access less "access\\" */
        snprintf(dir, sizeof dir, "%supdate\\", g_access);
        apply_walk(base, dir, "");
        dir[strlen(dir) - 1] = 0;
        RemoveDirectoryA(dir);
    }
    snprintf(src, sizeof src, "%score.dll", g_access);
    ULONGLONG when = 0, size = 0, w2, s2;
    stamp(src, &when, &size);
    load_core();
    for (;;) {
        Sleep(1000);
        if (!stamp(src, &w2, &s2) || (w2 == when && s2 == size)) continue;
        /* changed: wait until it stops changing (the copy has finished), then swap */
        ULONGLONG w3, s3;
        Sleep(700);
        if (!stamp(src, &w3, &s3) || w3 != w2 || s3 != s2) continue;
        when = w3; size = s3;
        unload_core();
        load_core();
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(self);
    char dir[MAX_PATH];
    GetModuleFileNameA(NULL, dir, MAX_PATH);
    char *slash = strrchr(dir, '\\');
    /* Only inside the game, and one copy at a time: anything else gets plain XInput. */
    if (!slash || _stricmp(slash + 1, "defjam_recomp.exe")) return TRUE;
    HANDLE single = CreateMutexA(NULL, TRUE, "Local\\DefJamAccess");
    if (!single || GetLastError() == ERROR_ALREADY_EXISTS) { if (single) CloseHandle(single); return TRUE; }
    slash[1] = 0;
    snprintf(g_access, sizeof g_access, "%saccess\\", dir);
    CreateThread(NULL, 0, watcher, NULL, 0, NULL);
    return TRUE;
}
