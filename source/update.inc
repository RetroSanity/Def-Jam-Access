/* ---- automatic updates ---------------------------------------------------------------------------
 * When the game starts (once per run, not on a reload), the mod reads update.txt from the latest GitHub
 * release of RetroSanity/Def-Jam-Access:
 *
 *   DEF JAM ACCESS UPDATE 1
 *   version <tab> 1.1
 *   tag <tab> v1.1
 *   file <tab> sha256 <tab> size <tab> asset name <tab> path beside defjam_recomp.exe (access\core.dll)
 *
 * If that version is newer than this one, every file that differs is downloaded into access\update\ (the
 * same folders as beside the game) and checked. When no fight is on, the files are put in place, core.dll
 * last: the loader sees the new core.dll and starts it, so the update is live at once. Files in use
 * (prism.dll, phonon.dll, xinput1_4.dll) wait in access\update\ until the game is next started, when the
 * loader puts them in place before anything uses them. settings.ini is never in an update. */
#include <wininet.h>
#include <bcrypt.h>

#define UPDATE_REPO "RetroSanity/Def-Jam-Access"
static HANDLE g_update_thread;

static int version_newer(const char *a, const char *b)   /* is a newer than b ("1.10" > "1.9") */
{
    while (*a || *b) {
        long x = strtol(a, (char **)&a, 10), y = strtol(b, (char **)&b, 10);
        if (x != y) return x > y;
        if (*a == '.') a++;
        if (*b == '.') b++;
        if (!isdigit((unsigned char)*a) && !isdigit((unsigned char)*b)) break;
    }
    return 0;
}

static int sha256_file(const char *path, char hex[65])
{
    hex[0] = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    BCRYPT_ALG_HANDLE alg = NULL; BCRYPT_HASH_HANDLE h = NULL;
    int ok = 0;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) == 0 && BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0) == 0) {
        static unsigned char buf[65536];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) BCryptHashData(h, buf, (ULONG)n, 0);
        unsigned char d[32];
        if (BCryptFinishHash(h, d, 32, 0) == 0) {
            for (int i = 0; i < 32; i++) sprintf(hex + i * 2, "%02x", d[i]);
            ok = 1;
        }
    }
    if (h) BCryptDestroyHash(h);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    fclose(f);
    return ok;
}

/* GET url into a file (to) or into memory (mem, up to cap bytes); GitHub's release links redirect. */
static int http_get(const char *url, const char *to, char *mem, size_t cap, size_t *got)
{
    int ok = 0;
    HINTERNET net = InternetOpenA("Def Jam Access/" MOD_VERSION, INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!net) return 0;
    DWORD ms = 20000;
    InternetSetOptionA(net, INTERNET_OPTION_CONNECT_TIMEOUT, &ms, sizeof ms);
    InternetSetOptionA(net, INTERNET_OPTION_RECEIVE_TIMEOUT, &ms, sizeof ms);
    HINTERNET u = InternetOpenUrlA(net, url, "Accept: */*\r\n", (DWORD)-1,
                                   INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_UI | INTERNET_FLAG_SECURE, 0);
    if (u) {
        DWORD status = 0, len = sizeof status;
        HttpQueryInfoA(u, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &len, NULL);
        if (status == 200) {
            FILE *f = to ? fopen(to, "wb") : NULL;
            if (!to || f) {
                char buf[16384]; DWORD n = 0; size_t total = 0; ok = 1;
                while (InternetReadFile(u, buf, sizeof buf, &n) && n > 0) {
                    if (f && fwrite(buf, 1, n, f) != n) { ok = 0; break; }
                    if (mem) { if (total + n >= cap) { ok = 0; break; } memcpy(mem + total, buf, n); }
                    total += n;
                    if (g_unloading || g_closing) { ok = 0; break; }
                }
                if (mem && ok) mem[total] = 0;
                if (got) *got = total;
                if (f) fclose(f);
            }
        } else logf_("update: %s answered %lu", url, status);
        InternetCloseHandle(u);
    } else logf_("update: could not reach %s (error %lu)", url, GetLastError());
    InternetCloseHandle(net);
    return ok;
}

static void make_dirs_for(const char *path)   /* every folder above a file */
{
    char d[MAX_PATH];
    snprintf(d, sizeof d, "%s", path);
    for (char *c = d + 3; *c; c++) if (*c == '\\') { *c = 0; CreateDirectoryA(d, NULL); *c = '\\'; }
}

/* Put what waits in access\update\ in place. The running loader can be renamed though not overwritten: it
   becomes .old (deleted at the next start). core.dll goes last, as it starts the new mod. Returns how many
   files are still waiting (in use). */
static int apply_walk(const char *dir, const char *rel, int core_pass, int *left)
{
    char pattern[MAX_PATH];
    snprintf(pattern, sizeof pattern, "%s%s*", dir, rel);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int moved = 0;
    do {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        char r[MAX_PATH], from[MAX_PATH], to[MAX_PATH];
        snprintf(r, sizeof r, "%s%s", rel, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            strncat(r, "\\", sizeof r - strlen(r) - 1);
            moved += apply_walk(dir, r, core_pass, left);
            continue;
        }
        int is_core = !_stricmp(r, "access\\core.dll");
        if (is_core != core_pass) continue;
        snprintf(from, sizeof from, "%s%s", dir, r);
        snprintf(to, sizeof to, "%s%s", g_dir, r);
        make_dirs_for(to);
        int ok;
        if (!_stricmp(r, "xinput1_4.dll")) {
            char old[MAX_PATH];
            snprintf(old, sizeof old, "%s.old", to);
            DeleteFileA(old);
            ok = (MoveFileExA(to, old, MOVEFILE_REPLACE_EXISTING) || GetFileAttributesA(to) == INVALID_FILE_ATTRIBUTES)
                 && MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED);
        } else ok = MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED);
        if (ok) { moved++; logf_("update: %s put in place", r); }
        else { (*left)++; logf_("update: %s is in use; it goes in when the game next starts", r); }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return moved;
}

/* Delete what is in a folder (files too, or only empty folders), and the folder itself if it ends up
   empty. Returns whether anything is left. */
static int clear_tree(const char *dir, int files_too)
{
    char pattern[MAX_PATH];
    snprintf(pattern, sizeof pattern, "%s*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    int left = 0;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
            char p[MAX_PATH];
            snprintf(p, sizeof p, "%s%s", dir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { strncat(p, "\\", sizeof p - strlen(p) - 1); left |= clear_tree(p, files_too); }
            else if (!files_too || !DeleteFileA(p)) left = 1;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    if (!left) { char d[MAX_PATH]; snprintf(d, sizeof d, "%s", dir); d[strlen(d) - 1] = 0; RemoveDirectoryA(d); }
    return left;
}

static int apply_pending(int with_core)
{
    char dir[MAX_PATH];
    snprintf(dir, sizeof dir, "%supdate\\", g_access);
    int left = 0;
    apply_walk(dir, "", 0, &left);
    if (with_core) apply_walk(dir, "", 1, &left);
    clear_tree(dir, 0);
    return left;
}

static DWORD WINAPI updater(LPVOID unused)
{
    (void)unused;
    for (int i = 0; i < 80 && !g_unloading && !g_closing; i++) Sleep(100);   /* let the game start first */
    if (g_unloading || g_closing || !g_set.updates) return 0;
    static char list[65536];
    size_t got = 0;
    if (!http_get("https://github.com/" UPDATE_REPO "/releases/latest/download/update.txt", NULL, list, sizeof list, &got)) {
        logf_("update: no answer from GitHub; trying again next time");
        return 0;
    }
    if (strncmp(list, "DEF JAM ACCESS UPDATE 1", 23)) { logf_("update: update.txt is not one this version reads"); return 0; }
    char version[32] = "", tag[48] = "";
    for (char *line = list; line && *line; ) {
        char *next = strchr(line, '\n'); if (next) *next++ = 0;
        char *cr = strchr(line, '\r'); if (cr) *cr = 0;
        if (!strncmp(line, "version\t", 8)) snprintf(version, sizeof version, "%s", line + 8);
        else if (!strncmp(line, "tag\t", 4)) snprintf(tag, sizeof tag, "%s", line + 4);
        if (next) next[-1] = '\n';
        line = next;
    }
    if (!version[0] || !tag[0]) return 0;
    if (!version_newer(version, MOD_VERSION)) { logf_("update: %s is the latest (GitHub has %s)", MOD_VERSION, version); return 0; }
    logf_("update: version %s is out (this is %s)", version, MOD_VERSION);
    int fetched = 0, failed = 0;
    for (char *line = list; line && *line && !g_unloading && !g_closing; ) {
        char *next = strchr(line, '\n'); if (next) *next++ = 0;
        char *cr = strchr(line, '\r'); if (cr) *cr = 0;
        char sha[80], asset[128], rel[MAX_PATH]; long size;
        if (sscanf(line, "file\t%79[^\t]\t%ld\t%127[^\t]\t%259[^\t]", sha, &size, asset, rel) == 4) {
            /* only the mod's own places: xinput1_4.dll and what is under access\, nothing above */
            int safe = !strstr(rel, "..") && !strchr(rel, ':') && rel[0] != '\\' &&
                       (!_stricmp(rel, "xinput1_4.dll") || !_strnicmp(rel, "access\\", 7)) && _stricmp(rel, "access\\settings.ini");
            for (char *c = asset; *c; c++) if (!isalnum((unsigned char)*c) && !strchr("._-", *c)) safe = 0;
            char here[MAX_PATH], hex[65];
            snprintf(here, sizeof here, "%s%s", g_dir, rel);
            if (safe && !(sha256_file(here, hex) && !_stricmp(hex, sha))) {
                char into[MAX_PATH], url[400];
                snprintf(into, sizeof into, "%supdate.part\\%s", g_access, rel);
                make_dirs_for(into);
                snprintf(url, sizeof url, "https://github.com/" UPDATE_REPO "/releases/download/%s/%s", tag, asset);
                if (http_get(url, into, NULL, 0, NULL) && sha256_file(into, hex) && !_stricmp(hex, sha)) { fetched++; logf_("update: got %s", rel); }
                else { failed++; DeleteFileA(into); logf_("update: %s did not download properly", rel); }
            }
        }
        line = next;
    }
    char part[MAX_PATH]; snprintf(part, sizeof part, "%supdate.part\\", g_access);
    if (failed || g_unloading || g_closing) {
        /* nothing half done: what came down is thrown away and it is all fetched again next time */
        logf_("update: stopped (%d files did not come down); trying again next time", failed);
        clear_tree(part, 1);
        return 0;
    }
    if (!fetched) return 0;
    {   /* all of it is here: only now does it become the update that is put in place */
        char dir[MAX_PATH], from[MAX_PATH];
        snprintf(dir, sizeof dir, "%supdate", g_access);
        snprintf(from, sizeof from, "%s", part); from[strlen(from) - 1] = 0;
        char old[MAX_PATH]; snprintf(old, sizeof old, "%s\\", dir); clear_tree(old, 1);
        if (!MoveFileExA(from, dir, 0)) { logf_("update: could not get the update ready (error %lu)", GetLastError()); clear_tree(part, 1); return 0; }
    }
    char note[MAX_PATH];      /* the new version says it is in, whenever it starts */
    snprintf(note, sizeof note, "%supdated.txt", g_access);
    FILE *f = fopen(note, "w");
    if (f) { fprintf(f, "%s\n", version); fclose(f); }
    /* not in the middle of a fight, a movie or the start-up: on the title screen or a menu */
    while (!g_unloading && !g_closing && (g_fighting || g_playing[0] || !g_screen[0])) Sleep(2000);
    if (g_unloading || g_closing) return 0;      /* put in place as the game closes, or at the next start */
    say("Updating Def Jam Access.", 0);
    Sleep(1500);
    apply_pending(1);      /* core.dll last: the loader starts the new mod from it */
    return 0;
}

static void update_start(int reloaded)
{
    char v[32] = "";
    char note[MAX_PATH];
    snprintf(note, sizeof note, "%supdated.txt", g_access);
    FILE *f = fopen(note, "r");
    if (f) {
        if (fgets(v, sizeof v, f)) v[strcspn(v, "\r\n")] = 0;
        fclose(f);
        DeleteFileA(note);
        char line[160];
        char dir[MAX_PATH]; snprintf(dir, sizeof dir, "%supdate\\", g_access);
        int waiting = GetFileAttributesA(dir) != INVALID_FILE_ATTRIBUTES && clear_tree(dir, 0);
        snprintf(line, sizeof line, "Def Jam Access is updated to version %s.%s", MOD_VERSION,
                 waiting ? " The rest goes in the next time you start the game." : "");
        say(line, 0);
    }
    (void)reloaded;
    char part[MAX_PATH]; snprintf(part, sizeof part, "%supdate.part\\", g_access);
    clear_tree(part, 1);      /* a download the game closed in the middle of */
    char checked[8];
    if (GetEnvironmentVariableA("DJACCESS_UPDATE_CHECKED", checked, sizeof checked)) return;   /* once a run */
    SetEnvironmentVariableA("DJACCESS_UPDATE_CHECKED", "1");
    g_update_thread = CreateThread(NULL, 0, updater, NULL, 0, NULL);
}
