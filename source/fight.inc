/* ---- fight sounds and the mod menu -------------------------------------------------------------
 * Included into access.c (after the guest-memory helpers and before hooks_start).
 *
 *   A little mixer of its own (waveOut, 44.1 kHz stereo) plays the mod's sounds over the game's:
 *     proximity clicks  like a Geiger counter: faster the closer your opponent is
 *     hit chime         when an attack of yours takes health off an opponent
 *     grab thud         when you grab an opponent
 *   Fighter records and the hit and health functions come from the port's own research
 *   (src/patches/cheats.c, src/hooks/test_telemetry.c, test_observations.c).
 *
 *   The mod menu: Back on the title screen or the main menu. Up and down move (it wraps), A selects
 *   or switches, left and right change a value, B or Back closes. While it is open the game gets no
 *   pad input. Settings are kept in access\settings.ini. */

#define ACTORS        0x003B92E0u
#define ACTOR_STRIDE  0x12E8u
#define F_SLOT        0x28u
#define F_STATE       0x30u
#define F_POS_X       0x44u
#define F_POS_Z       0x4Cu
#define F_HEALTH      0x350u
#define F_HEALTH_MAX  0x354u
#define F_CONTROL     0x937u          /* bit 0: the computer plays it */
/* From the port's cheat code (src/patches/cheats.c): */
#define F_HEALTH_TANK 0x358u          /* the health that can still come back by itself */
#define F_METER       0x364u          /* the momentum meter, 0 to 99 */
#define F_BLAZIN_TIME 0x368u          /* Blazin' time left, from 1800 */
#define F_BLAZIN      0x93Eu          /* bit 0 Blazin' ready, bit 1 Blazin' running */
#define G_PHASE       0x003B8F30u     /* 0 starting, 1 fighting, 2 decided, 3 finished */
#define G_MATCH_STATE 0x00376F80u     /* 5 and 8: the fight simulation runs */

static uint32_t mem32(uint32_t va) { return *(uint32_t *)guest(va); }
static uint8_t mem8(uint32_t va) { return *(uint8_t *)guest(va); }
static float memf(uint32_t va) { float f; memcpy(&f, guest(va), 4); return f; }
static uint32_t actor(int slot) { return ACTORS + (uint32_t)slot * ACTOR_STRIDE; }
/* The match setup (game data = MEM32(0x2FB148 + 0x18 * 4)) keeps each slot's fighter coreID at +0x168
   (src/patches/cheats.c); fighters.txt turns it into our fighter ID and name. */
static int fighter_by_core(int core, char *name, int cap);
static volatile int g_practice;   /* the developer menu was opened from the mod menu */
static int fight_opponent_id(int slot, char *name, int cap)
{
    uint32_t gd = mem32(0x2FB148u + 0x18u * 4u);
    if (!gd || (gd & 0x7FFFFFFFu) >= 0x08000000u) return -1;
    int core = (int)mem32(gd + 0x168u + (uint32_t)slot * 4u);
    if (core <= 0 && slot < 4 && g_dev_core[slot] > 0) {      /* a practice match from the developer menu */
        typedef int (*int_fn)(void);
        int_fn dev_active = (int_fn)sym("dev_module_active");
        if (g_practice || (dev_active && dev_active())) core = g_dev_core[slot];
    }
    int id = core >= 0 && core < 100000 ? fighter_by_core(core, name, cap) : -1;
    logf_("fight: slot %d is coreID %d -> fighter %d", slot, core, id);
    return id;
}
static int actor_active(int slot) { return mem32(actor(slot) + F_SLOT) != 0xFFFFFFFFu; }
/* The other fighters' names, taken at the start of a match: with more than one opponent (a free-for-all)
 * the callouts name him ("Havoc at half health"), with one he is just "Opponent". */
static char g_slot_name[4][48];
static int human_slot(void);
static int foes_in_fight(void)
{
    int n = 0, me = human_slot();
    for (int s = 0; s < 4; s++) if (s != me && actor_active(s)) n++;
    return n;
}
static const char *foe_label(int s)
{
    static char buf[4][48];
    if (foes_in_fight() <= 1) return "Opponent";
    if (g_slot_name[s][0]) return g_slot_name[s];
    snprintf(buf[s], sizeof buf[s], "Opponent %d", s + 1);
    return buf[s];
}
static int actor_cpu(int slot) { return mem8(actor(slot) + F_CONTROL) & 1; }
static int actor_slot(uint32_t rec)
{
    if (rec < ACTORS || rec >= ACTORS + 4 * ACTOR_STRIDE || (rec - ACTORS) % ACTOR_STRIDE) return -1;
    return (int)((rec - ACTORS) / ACTOR_STRIDE);
}

/* ---- settings ---- */
static struct {
    int clicks, click_volume, chime, thud, volume, descriptions, record, spatial, voice, rate, updates;
} g_set = {1, 60, 1, 1, 80, 1, 0, 1, 0, 50, 1};

static void settings_save(void)
{
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%ssettings.ini", g_access);
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "# Def Jam Access settings (the mod menu changes these)\nclicks=%d\nclick_volume=%d\nchime=%d\nthud=%d\nvolume=%d\ndescriptions=%d\nrecord=%d\nspatial=%d\nvoice=%d\nrate=%d\nupdates=%d\n",
            g_set.clicks, g_set.click_volume, g_set.chime, g_set.thud, g_set.volume, g_set.descriptions, g_set.record, g_set.spatial, g_set.voice, g_set.rate, g_set.updates);
    fclose(f);
}

static void settings_load(void)
{
    char path[MAX_PATH], line[128];
    snprintf(path, sizeof path, "%ssettings.ini", g_access);
    FILE *f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        int v;
        if (sscanf(line, "clicks=%d", &v) == 1) g_set.clicks = v;
        else if (sscanf(line, "click_volume=%d", &v) == 1) g_set.click_volume = v;
        else if (sscanf(line, "chime=%d", &v) == 1) g_set.chime = v;
        else if (sscanf(line, "thud=%d", &v) == 1) g_set.thud = v;
        else if (sscanf(line, "volume=%d", &v) == 1) g_set.volume = v;
        else if (sscanf(line, "descriptions=%d", &v) == 1) g_set.descriptions = v;
        else if (sscanf(line, "record=%d", &v) == 1) g_set.record = v;
        else if (sscanf(line, "spatial=%d", &v) == 1) g_set.spatial = v;
        else if (sscanf(line, "voice=%d", &v) == 1) g_set.voice = v;
        else if (sscanf(line, "rate=%d", &v) == 1) g_set.rate = v;
        else if (sscanf(line, "updates=%d", &v) == 1) g_set.updates = v;
    }
    g_record = g_set.record;
    if (g_set.voice < 0 || g_set.voice > 2) g_set.voice = 0;
    g_voice_want = g_set.voice;
    g_voice_rate = g_set.rate;
    fclose(f);
}

/* ---- the mixer ---- */
#define RATE 44100
#define BUF_FRAMES 1024
#define NBUF 4
enum { SND_CLICK, SND_CHIME, SND_THUD, SND_COUNT };
static short *g_snd[SND_COUNT];
static int g_snd_len[SND_COUNT];
typedef struct { int sound, pos; float gain, pan; } Voice;
static Voice g_voices[24];
static CRITICAL_SECTION g_mix_lock;
static HWAVEOUT g_wave;
static WAVEHDR g_hdr[NBUF];
static short g_buf[NBUF][BUF_FRAMES * 2];
static HANDLE g_mix_thread, g_mix_event;
static volatile LONG g_mix_stop;
static volatile LONG g_click_ms;      /* 0: no clicks; else the time between clicks */
static double g_click_next;           /* in frames */
static unsigned g_rand = 12345;
static float frand(void) { g_rand = g_rand * 1103515245u + 12345u; return (float)((g_rand >> 8) & 0xFFFF) / 65535.0f; }


/* ---- 3D sound: Steam Audio (phonon.dll in the access folder) renders the clicks and the thud
 * binaurally from where your opponent is: to your left or right on screen, and nearer the camera
 * (behind you) or further in (in front). Without it they are panned left and right. ---- */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#include "phonon.h"
#pragma GCC diagnostic pop
typedef IPLerror (IPLCALL *ipl_ctx_create_fn)(IPLContextSettings *, IPLContext *);
typedef void (IPLCALL *ipl_ctx_release_fn)(IPLContext *);
typedef IPLerror (IPLCALL *ipl_hrtf_create_fn)(IPLContext, IPLAudioSettings *, IPLHRTFSettings *, IPLHRTF *);
typedef void (IPLCALL *ipl_hrtf_release_fn)(IPLHRTF *);
typedef IPLerror (IPLCALL *ipl_bin_create_fn)(IPLContext, IPLAudioSettings *, IPLBinauralEffectSettings *, IPLBinauralEffect *);
typedef void (IPLCALL *ipl_bin_release_fn)(IPLBinauralEffect *);
typedef IPLAudioEffectState (IPLCALL *ipl_bin_apply_fn)(IPLBinauralEffect, IPLBinauralEffectParams *, IPLAudioBuffer *, IPLAudioBuffer *);
static HMODULE g_phonon;
static IPLContext g_ipl_ctx;
static IPLHRTF g_ipl_hrtf;
static IPLBinauralEffect g_ipl_bin;
static ipl_ctx_release_fn g_ipl_ctx_release;
static ipl_hrtf_release_fn g_ipl_hrtf_release;
static ipl_bin_release_fn g_ipl_bin_release;
static ipl_bin_apply_fn g_ipl_bin_apply;
static int g_spatial_ok;
static volatile float g_src_x = 0.0f, g_src_z = -1.0f;   /* the opponent, as Steam Audio's listener sees it: x right, -z ahead */

static void spatial_start(void)
{
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%sphonon.dll", g_access);
    g_phonon = LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!g_phonon) { logf_("steam audio: %s not loaded (%lu)", path, GetLastError()); return; }
    ipl_ctx_create_fn ctx_create = (ipl_ctx_create_fn)GetProcAddress(g_phonon, "iplContextCreate");
    ipl_hrtf_create_fn hrtf_create = (ipl_hrtf_create_fn)GetProcAddress(g_phonon, "iplHRTFCreate");
    ipl_bin_create_fn bin_create = (ipl_bin_create_fn)GetProcAddress(g_phonon, "iplBinauralEffectCreate");
    g_ipl_ctx_release = (ipl_ctx_release_fn)GetProcAddress(g_phonon, "iplContextRelease");
    g_ipl_hrtf_release = (ipl_hrtf_release_fn)GetProcAddress(g_phonon, "iplHRTFRelease");
    g_ipl_bin_release = (ipl_bin_release_fn)GetProcAddress(g_phonon, "iplBinauralEffectRelease");
    g_ipl_bin_apply = (ipl_bin_apply_fn)GetProcAddress(g_phonon, "iplBinauralEffectApply");
    if (!ctx_create || !hrtf_create || !bin_create || !g_ipl_bin_apply) { logf_("steam audio: functions missing"); return; }
    IPLContextSettings cs; memset(&cs, 0, sizeof cs);
    cs.version = STEAMAUDIO_VERSION;
    if (ctx_create(&cs, &g_ipl_ctx) != IPL_STATUS_SUCCESS) { logf_("steam audio: no context"); return; }
    IPLAudioSettings as = {RATE, BUF_FRAMES};
    IPLHRTFSettings hs; memset(&hs, 0, sizeof hs);
    hs.type = IPL_HRTFTYPE_DEFAULT; hs.volume = 1.0f; hs.normType = IPL_HRTFNORMTYPE_NONE;
    if (hrtf_create(g_ipl_ctx, &as, &hs, &g_ipl_hrtf) != IPL_STATUS_SUCCESS) { logf_("steam audio: no HRTF"); return; }
    IPLBinauralEffectSettings bs; bs.hrtf = g_ipl_hrtf;
    if (bin_create(g_ipl_ctx, &as, &bs, &g_ipl_bin) != IPL_STATUS_SUCCESS) { logf_("steam audio: no binaural effect"); return; }
    g_spatial_ok = 1;
    logf_("steam audio: binaural 3D sound ready");
}

static void spatial_stop(void)
{
    g_spatial_ok = 0;
    if (g_ipl_bin && g_ipl_bin_release) g_ipl_bin_release(&g_ipl_bin);
    if (g_ipl_hrtf && g_ipl_hrtf_release) g_ipl_hrtf_release(&g_ipl_hrtf);
    if (g_ipl_ctx && g_ipl_ctx_release) g_ipl_ctx_release(&g_ipl_ctx);
    g_ipl_bin = NULL; g_ipl_hrtf = NULL; g_ipl_ctx = NULL;
    if (g_phonon) { FreeLibrary(g_phonon); g_phonon = NULL; }
}

/* mono (the positional sounds) into the stereo mix, from the opponent's direction */
static void spatial_mix(const float *mono, float *acc)
{
    float x = g_src_x, z = g_src_z, len = sqrtf(x * x + z * z);
    if (len < 1e-4f) { x = 0; z = -1; len = 1; }
    x /= len; z /= len;
    if (g_spatial_ok && g_set.spatial) {
        static float in[BUF_FRAMES], outl[BUF_FRAMES], outr[BUF_FRAMES];
        memcpy(in, mono, sizeof in);
        float *ip[1] = {in}, *op[2] = {outl, outr};
        IPLAudioBuffer ib = {1, BUF_FRAMES, ip}, ob = {2, BUF_FRAMES, op};
        IPLBinauralEffectParams bp; memset(&bp, 0, sizeof bp);
        bp.direction.x = x; bp.direction.y = 0; bp.direction.z = z;
        bp.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
        bp.spatialBlend = 1.0f;
        bp.hrtf = g_ipl_hrtf;
        g_ipl_bin_apply(g_ipl_bin, &bp, &ib, &ob);
        for (int f = 0; f < BUF_FRAMES; f++) { acc[f * 2] += outl[f] * 1.4f; acc[f * 2 + 1] += outr[f] * 1.4f; }
    } else {
        /* equal-power pan from left-right only */
        float a = (x + 1) * 0.785398f, gl = cosf(a), gr = sinf(a);
        for (int f = 0; f < BUF_FRAMES; f++) { acc[f * 2] += mono[f] * gl * 1.41f; acc[f * 2 + 1] += mono[f] * gr * 1.41f; }
    }
}

static void make_sounds(void)
{
    const double pi = 3.14159265358979;
    /* click: 4 ms of noise falling away fast, like a Geiger counter's tick */
    int n = RATE * 4 / 1000;
    g_snd[SND_CLICK] = (short *)calloc(n, sizeof(short)); g_snd_len[SND_CLICK] = n;
    for (int i = 0; i < n; i++) g_snd[SND_CLICK][i] = (short)((frand() * 2 - 1) * 26000 * exp(-i / (RATE * 0.0007)));
    /* chime: two bright partials, 300 ms */
    n = RATE * 300 / 1000;
    g_snd[SND_CHIME] = (short *)calloc(n, sizeof(short)); g_snd_len[SND_CHIME] = n;
    for (int i = 0; i < n; i++) {
        double t = (double)i / RATE, env = exp(-t / 0.08) * (i < 40 ? i / 40.0 : 1);
        g_snd[SND_CHIME][i] = (short)(9000 * env * (sin(2 * pi * 1568 * t) + 0.6 * sin(2 * pi * 2352 * t) + 0.3 * sin(2 * pi * 3136 * t)));
    }
    /* thud: a deep falling note with a soft knock, 220 ms */
    n = RATE * 220 / 1000;
    g_snd[SND_THUD] = (short *)calloc(n, sizeof(short)); g_snd_len[SND_THUD] = n;
    double phase = 0;
    for (int i = 0; i < n; i++) {
        double t = (double)i / RATE, f = 45 + 90 * exp(-t / 0.04), env = exp(-t / 0.07) * (i < 60 ? i / 60.0 : 1);
        phase += 2 * pi * f / RATE;
        double knock = (frand() * 2 - 1) * exp(-t / 0.006);
        g_snd[SND_THUD][i] = (short)(26000 * env * (0.9 * sin(phase)) + 7000 * knock);
    }
}

static void play(int sound, float gain, float pan)
{
    EnterCriticalSection(&g_mix_lock);
    for (int i = 0; i < 24; i++)
        if (g_voices[i].sound < 0) { g_voices[i] = (Voice){sound, 0, gain, pan}; break; }
    LeaveCriticalSection(&g_mix_lock);
}

static void mix(short *out)
{
    static float acc[BUF_FRAMES * 2];
    memset(acc, 0, sizeof acc);
    float master = g_set.volume / 100.0f;
    EnterCriticalSection(&g_mix_lock);
    /* the clicks: started inside the mixer so their timing is exact */
    for (int f = 0; f < BUF_FRAMES; f++) {
        LONG ms = g_click_ms;
        if (!ms) { g_click_next = 0; continue; }
        if (g_click_next <= 0) {
            for (int i = 0; i < 24; i++)
                if (g_voices[i].sound < 0) { g_voices[i] = (Voice){SND_CLICK, -f, g_set.click_volume / 100.0f, 0}; break; }
            /* a Geiger counter is irregular: each gap is the average, give or take a third */
            g_click_next = ms * RATE / 1000.0 * (0.67 + 0.66 * frand());
        }
        g_click_next -= 1;
    }
    static float mono[BUF_FRAMES];
    memset(mono, 0, sizeof mono);
    int any_pos = 0;
    for (int i = 0; i < 24; i++) {
        Voice *v = &g_voices[i];
        if (v->sound < 0) continue;
        const short *s = g_snd[v->sound];
        int len = g_snd_len[v->sound];
        int positional = (v->sound == SND_CLICK || v->sound == SND_THUD) && v->pan == 0;
        float gl = v->gain * master * (v->pan > 0 ? 1 - v->pan : 1), gr = v->gain * master * (v->pan < 0 ? 1 + v->pan : 1);
        for (int f = 0; f < BUF_FRAMES; f++) {
            int p = v->pos + f;
            if (p < 0) continue;
            if (p >= len) break;
            if (positional) { mono[f] += s[p] * v->gain * master; any_pos = 1; }
            else { acc[f * 2] += s[p] * gl; acc[f * 2 + 1] += s[p] * gr; }
        }
        v->pos += BUF_FRAMES;
        if (v->pos >= len) v->sound = -1;
    }
    LeaveCriticalSection(&g_mix_lock);
    /* the binaural effect keeps a short tail: run it on silence too, so the tail plays out */
    static int tail;
    if (any_pos) tail = 4;
    if (any_pos || tail > 0) { spatial_mix(mono, acc); if (!any_pos) tail--; }
    for (int i = 0; i < BUF_FRAMES * 2; i++) {
        float x = acc[i];
        out[i] = (short)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
    }
}

static DWORD WINAPI mixer(LPVOID unused)
{
    (void)unused;
    while (!g_mix_stop) {
        WaitForSingleObject(g_mix_event, 100);
        for (int b = 0; b < NBUF && !g_mix_stop; b++)
            if (g_hdr[b].dwFlags & WHDR_DONE) {
                mix(g_buf[b]);
                g_hdr[b].dwFlags &= ~WHDR_DONE;
                waveOutWrite(g_wave, &g_hdr[b], sizeof(WAVEHDR));
            }
    }
    return 0;
}

static void audio_start(void)
{
    InitializeCriticalSection(&g_mix_lock);
    for (int i = 0; i < 24; i++) g_voices[i].sound = -1;
    make_sounds();
    spatial_start();
    WAVEFORMATEX fmt = {WAVE_FORMAT_PCM, 2, RATE, RATE * 4, 4, 16, 0};
    g_mix_event = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (waveOutOpen(&g_wave, WAVE_MAPPER, &fmt, (DWORD_PTR)g_mix_event, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        logf_("sounds: no audio device");
        g_wave = NULL;
        return;
    }
    for (int b = 0; b < NBUF; b++) {
        g_hdr[b].lpData = (LPSTR)g_buf[b];
        g_hdr[b].dwBufferLength = sizeof g_buf[b];
        waveOutPrepareHeader(g_wave, &g_hdr[b], sizeof(WAVEHDR));
        mix(g_buf[b]);
        waveOutWrite(g_wave, &g_hdr[b], sizeof(WAVEHDR));
    }
    g_mix_thread = CreateThread(NULL, 0, mixer, NULL, 0, NULL);
    logf_("sounds: ready");
}

static void audio_stop(void)
{
    if (!g_wave) return;
    InterlockedExchange(&g_mix_stop, 1);
    SetEvent(g_mix_event);
    if (g_mix_thread) { WaitForSingleObject(g_mix_thread, 1000); CloseHandle(g_mix_thread); }
    waveOutReset(g_wave);
    for (int b = 0; b < NBUF; b++) waveOutUnprepareHeader(g_wave, &g_hdr[b], sizeof(WAVEHDR));
    waveOutClose(g_wave);
    g_wave = NULL;
    spatial_stop();
}

/* ---- the fight ---- */
static volatile LONG g_hit_attacker = -1, g_hit_defender = -1;
static volatile DWORD g_hit_at;
static void (*g_hit_fn)(void), (*g_health_fn)(void);
static void (*g_step_fn)(void);
static volatile DWORD g_step_at;
static void hook_step(void) { g_step_at = GetTickCount(); g_step_fn(); }

/* sub_001A5DD0(attacker, defender): an attack connects (it may still be blocked). */
static void hook_hit(void)
{
    uint32_t sp = *reg(g_reg_esp);
    InterlockedExchange(&g_hit_attacker, actor_slot(mem32(sp + 4)));
    InterlockedExchange(&g_hit_defender, actor_slot(mem32(sp + 8)));
    g_hit_at = GetTickCount();
    g_hit_fn();
}

static int human_slot(void)
{
    for (int s = 0; s < 4; s++) if (actor_active(s) && !actor_cpu(s)) return s;
    return -1;
}

/* sub_001A50B0(record, delta, flags, extra): health changes. A loss just after your attack connected
 * with that fighter is your hit landing. */
static void hook_health(void)
{
    uint32_t sp = *reg(g_reg_esp);
    int defender = actor_slot(mem32(sp + 4));
    float delta; uint32_t bits = mem32(sp + 8); memcpy(&delta, &bits, 4);
    g_health_fn();
    if (defender >= 0 && delta < -1) logf_("fight: health slot %d %+.1f (last hit check slot %ld on slot %ld, %lu ms ago)", defender, delta, g_hit_attacker, g_hit_defender, GetTickCount() - g_hit_at);
}

static int g_fighting;
static volatile DWORD g_rs_until;
static volatile SHORT g_rs_x, g_rs_y;
static int g_match_result = -1;          /* from the last knockout: 1 you won, 0 you lost, -1 not known */
static volatile DWORD g_you_rs_at;       /* when you last pushed the right stick in a fight (Blazin') */
static DWORD g_you_blazin_at, g_foe_blazin_at;
static int g_blazin_seeded;      /* 0: take the Blazin' flags as they are (a new match, or back from a pause) */
static DWORD g_grab_warned_at;
static volatile int g_status_wanted;
static volatile int g_tips_wanted;       /* L3 in a fight or on Choose Opponent */     /* R3 in a fight, outside the tutorial */          /* when "Grab!" was said for his reach */   /* when you / your opponent went Blazin' (the meter lasts a while) */
#define BLAZIN_MS 60000           /* Blazin' lasts until the move is used or the meter runs down */
/* The two fighters' states come in pairs, the grabber on the lower number: 31/32 a grab takes hold, 33/34
   holding (a Blazin' move is thrown from here with the right stick), 35/36, 37/38, 48/49 and 50/51 other grabs,
   52/53 a throw, 97/98 a big throw on a dazed opponent (95/96 dazed), 101/102 a big throw from a hold,
   103/104 an attack on the ground. Down: 24 knocked down, 104 on the floor after a throw. */
#define IS_GRABBING(v) ((v) == 31 || (v) == 33 || (v) == 35 || (v) == 37 || (v) == 48 || (v) == 50)
#define IS_GRABBED(v)  ((v) == 32 || (v) == 34 || (v) == 36 || (v) == 38 || (v) == 49 || (v) == 51)
#define IS_DOWN(v)     ((v) == 24 || (v) == 104)
static int g_health_band[4];             /* per fighter: 0 above half, 1 half said, 2 ten percent said */
static volatile int g_fight_paused;
static int g_was_live;
static uint32_t g_live_serial;
static uint32_t g_last_state[4];
static DWORD g_dist_log_at;

/* What a grab looks like in the fighter's state: learned from the log (see "fight: state"). */
static int is_grab_state(uint32_t s);

static void fight_poll(void)
{
    if (!g_mem_offset) return;
    if (g_tips_wanted) {          /* L3: tips for the fighter you face (or the one highlighted) and the venue */
        g_tips_wanted = 0;
        char line[1400] = ""; int n = 0;
        if (g_fighting) {
            int you = human_slot();
            for (int s2 = 0; s2 < 4; s2++) if (actor_active(s2) && s2 != you) {
                char nm[48] = ""; int id = fight_opponent_id(s2, nm, sizeof nm);
                const char *t = id >= 0 ? fighter_tip(id) : NULL;
                if (t) { size_t tl = strlen(t); n += snprintf(line + n, sizeof line - n, "%s%s ", t, tl && strchr(".!?", t[tl - 1]) ? "" : "."); }
            }
        } else {
            const char *t = fighter_tip(g_opp_id);
            if (t) n += snprintf(line + n, sizeof line - n, "%s ", t);
        }
        const char *v = g_venue_line[0] ? venue_tip(g_venue_line) : NULL;
        if (v && n < (int)sizeof line) n += snprintf(line + n, sizeof line - n, "Venue: %s", v);
        if (!n) snprintf(line, sizeof line, "No tips for this fight.");
        logf_("tips: %s", line);
        say(line, 1);
    }
    uint32_t phase = mem32(G_PHASE), mstate = mem32(G_MATCH_STATE);
    /* The fighters' records stay behind after a match is quit, so a fight also needs the game's step running
       lately (a pause of more than a few seconds counts as no fight; the clicks are silent while paused anyway). */
    int live = phase == 1 && (mstate == 5 || mstate == 8) && (!g_step_fn || GetTickCount() - g_step_at < 3000);
    /* a cut-in during a match (phase 3 while the game keeps running): a Blazin' move or a KO */
    static uint32_t last_phase;
    if (phase != last_phase) {
        int running = g_step_fn && GetTickCount() - g_step_at < 300;
        logf_("fight: phase %u -> %u (match state %u, %s)", last_phase, phase, mstate, running ? "running" : "stopped");
        if ((phase == 2 || phase == 3) && running && last_phase == 1) {
            char st[96]; int k = 0;
            for (int s2 = 0; s2 < 4; s2++) if (actor_active(s2)) k += snprintf(st + k, sizeof st - k, " slot %d state %u;", s2, mem32(actor(s2) + F_STATE));
            logf_("fight: cut-in:%s", st);
            /* The game cuts in for a knockout: a fighter down (state 24), or a finishing move from a hold
               (Blazin' moves are thrown from a hold). Say who did it to whom. */
            int you = human_slot(), down = -1, holder = -1, held = -1;
            for (int s2 = 0; s2 < 4; s2++) {
                if (!actor_active(s2)) continue;
                uint32_t v = mem32(actor(s2) + F_STATE);
                if (v == 24) down = s2;
                if (IS_GRABBING(v)) holder = s2;
                if (IS_GRABBED(v)) held = s2;
            }
            int blazer = -1, blazed = -1;
            for (int s2 = 0; s2 < 4; s2++) if (actor_active(s2)) {
                uint32_t v = mem32(actor(s2) + F_STATE);
                if (v == 97 || v == 101) blazer = s2;      /* a big throw (97 on a dazed fighter, 101 from a hold) */
                if (v == 98 || v == 102) blazed = s2;
            }
            DWORD tnow = GetTickCount();
            int you_blazin = g_you_blazin_at && tnow - g_you_blazin_at < BLAZIN_MS;
            int foe_blazin = g_foe_blazin_at && tnow - g_foe_blazin_at < BLAZIN_MS;
            char line[200] = "";
            if (blazer >= 0 && blazed >= 0) {
                snprintf(line, sizeof line, "%s", blazer == you
                    ? "Knockout! Your big throw finishes him."
                    : "Knocked out by your opponent's big throw.");
                g_match_result = blazer == you;
            } else if (holder >= 0 && held >= 0) {
                /* a Blazin' move is thrown from the hold: the screen flashes white, and the knockout freezes in red */
                if (holder == you && you_blazin)
                    snprintf(line, sizeof line, "%s", "Knockout! Your Blazin' move: you slam him to the floor, leap high and crash down on him in a white flash. K O. You stand over him.");
                else if (holder != you && foe_blazin)
                    snprintf(line, sizeof line, "%s", "Knocked out by your opponent's Blazin' move.");
                else
                    snprintf(line, sizeof line, "%s", holder == you ? "Finishing move from the hold! You take your opponent down." : "Finishing move from the hold! Your opponent takes you down.");
            }
            else if (down >= 0)
                snprintf(line, sizeof line, "%s", down == you ? "You are knocked out." : "Knockout! Your opponent is down.");
            if (g_match_result < 0 || !(blazer >= 0 && blazed >= 0)) {
                if (holder >= 0 && held >= 0) g_match_result = holder == you;
                else if (down >= 0) g_match_result = down != you;
            }
            if (!line[0] && you >= 0) {
                /* some other finish: whoever has less health left is the one knocked out */
                float mine = 0, theirs = 1e9f;
                for (int s2 = 0; s2 < 4; s2++) if (actor_active(s2)) {
                    float h = memf(actor(s2) + F_HEALTH), mh = memf(actor(s2) + F_HEALTH_MAX), f = mh > 0 ? h / mh : 1;
                    if (s2 == you) mine = f; else if (f < theirs) theirs = f;
                }
                g_match_result = mine > theirs;
                snprintf(line, sizeof line, "%s", g_match_result ? "Knockout! Your opponent is down." : "You are knocked out.");
            }
            if (line[0]) { logf_("fight: %s", line); say(line, 1); }
            rec_moment(holder >= 0 && held >= 0 ? "finishing move" : "knockout", line[0] ? line : "cut-in");
        }
        last_phase = phase;
    }
    /* Going Blazin': the game stops the fight (match state 7) for a short cut-in with the camera up close on
       the fighter's face. Whose it is: the fighter the camera is nearest a moment in (a right-stick push of
       yours just before only breaks a tie). */
    {
        static uint32_t last_mstate; static DWORD in7_at; static int decided;
        static unsigned run_before;      /* whose Blazin' was already running before the cut-in */
        DWORD tnow = GetTickCount();
        if (mstate != 7) {
            run_before = 0;
            for (int s2 = 0; s2 < 4; s2++) if (actor_active(s2) && (mem8(actor(s2) + F_BLAZIN) & 2)) run_before |= 1u << s2;
        }
        if (phase == 1 && mstate == 7 && last_mstate != 7 && last_mstate) { in7_at = tnow; decided = 0; }
        if (phase == 1 && mstate == 7 && in7_at && !decided && tnow - in7_at >= 500) {
            decided = 1;
            int you = human_slot(), nearest = -1; float nd = 1e9f, yd = -1, od = -1;
            uint32_t view = mem32(0x2FB158u);
            if (view && (view & 0x7FFFFFFFu) < 0x08000000u) {
                float ex = memf(view + 0x4C), ez = memf(view + 0x54);
                for (int s2 = 0; s2 < 4; s2++) if (actor_active(s2)) {
                    float dx = memf(actor(s2) + F_POS_X) - ex, dz = memf(actor(s2) + F_POS_Z) - ez, d = sqrtf(dx * dx + dz * dz);
                    if (s2 == you) yd = d; else if (od < 0 || d < od) od = d;
                    if (d < nd) { nd = d; nearest = s2; }
                }
            }
            int rs = tnow - g_you_rs_at < 2500;
            int yours = (yd >= 0 && od >= 0 && fabsf(yd - od) > 2.0f) ? nearest == you : rs;
            /* the game's own flags settle it: the fighter whose Blazin' is running */
            /* one whose Blazin' has only just started running is the one in the cut-in, even when the other's
               is still running from before */
            int by_flag = -1, fresh = -1;
            for (int s2 = 0; s2 < 4; s2++) if (actor_active(s2) && (mem8(actor(s2) + F_BLAZIN) & 2)) {
                if (!(run_before & (1u << s2)) && fresh < 0) fresh = s2;
                if (by_flag < 0 || s2 == you) by_flag = s2;
            }
            if (fresh >= 0) by_flag = fresh;
            else if (run_before & (1u << you)) {   /* yours was already running: the cut-in is his */
                for (int s2 = 0; s2 < 4; s2++) if (s2 != you && actor_active(s2) && !(mem8(actor(s2) + F_BLAZIN) & 2) && (mem8(actor(s2) + F_BLAZIN) & 1)) by_flag = s2;
            }
            if (by_flag >= 0) yours = by_flag == you;
            logf_("fight: Blazin' cut-in: camera %.1f from you, %.1f from the opponent; right stick %s; running flag on slot %d -> %s",
                  yd, od, rs ? "just pushed" : "not pushed", by_flag, yours ? "yours" : "his");
            if (yours) g_you_blazin_at = tnow; else g_foe_blazin_at = tnow;
            char named[200];
            snprintf(named, sizeof named, "%s goes Blazin'! He roars as the crowd goes wild. Don't let him grab you.",
                     by_flag >= 0 ? foe_label(by_flag) : "Your opponent");
            const char *line = yours
                ? "You go Blazin'! Close-up on your face as you roar and the crowd goes wild. Grab him and push the right stick for your Blazin' move."
                : foes_in_fight() > 1 && by_flag >= 0 ? named
                : "Your opponent goes Blazin'! He roars as the crowd goes wild. Don't let him grab you.";
            logf_("fight: %s", line);
            if (g_set.descriptions) say(line, 1);
        }
        if (mstate != 7) in7_at = 0;
        last_mstate = mstate;
    }
    int me = live ? human_slot() : -1;
    if (!live || me < 0) {
        if (g_fighting) logf_("fight: not live (phase %u, state %u)", phase, mstate);
        g_fighting = 0;
        g_rec_fight = 0;
        g_fight_paused = 0;
        InterlockedExchange(&g_click_ms, 0);
        return;
    }
    if (!g_fighting) {   /* start from where the fighters are, so coming back from a pause mid-grab is no new grab */
        logf_("fight: live, you are slot %d", me);
        g_match_result = -1;
        g_blazin_seeded = 0;
        rec_stop_scene();
        for (int s = 0; s < 4; s++) {
            g_last_state[s] = actor_active(s) ? mem32(actor(s) + F_STATE) : 0xFFFFFFFFu;
            /* coming back from a pause: what was already said stays said */
            float h = memf(actor(s) + F_HEALTH), mh = memf(actor(s) + F_HEALTH_MAX);
            float pct = mh > 0 ? h * 100.0f / mh : 100;
            int band = pct <= 0 ? 3 : pct <= 10 ? 2 : pct <= 50 ? 1 : 0;
            if (pct > 75 || band > g_health_band[s]) g_health_band[s] = band;   /* a little health back doesn't say it all again */
        }
        /* a new match (everyone at full health): who you face, where, and that L3 has tips */
        int fresh = 1, nfighters = 0;
        for (int s = 0; s < 4; s++) if (actor_active(s)) {
            nfighters++;
            float h = memf(actor(s) + F_HEALTH), mh = memf(actor(s) + F_HEALTH_MAX);
            if (!(mh > 0) || h < mh * 0.98f) fresh = 0;
        }
        if (fresh) {
            char who[200] = "", one[48];
            int n = 0;
            int total = 0, k = 0;
            for (int s = 0; s < 4; s++) if (actor_active(s) && s != me) total++;
            for (int s = 0; s < 4; s++) if (actor_active(s) && s != me) {
                int id = fight_opponent_id(s, one, sizeof one);
                snprintf(g_slot_name[s], sizeof g_slot_name[s], "%s", id >= 0 ? one : "");
                k++;
                n += snprintf(who + n, sizeof who - n, "%s%s", k == 1 ? "" : k == total ? " and " : ", ", id >= 0 ? one : "your opponent");
            }
            char venue[80] = "";
            if (g_venue_line[0]) {
                const char *dot = strchr(g_venue_line, '.');
                snprintf(venue, sizeof venue, "%.*s", dot ? (int)(dot - g_venue_line) : 60, g_venue_line);
                if (!_stricmp(venue, "Map") && dot) {       /* "Map. The gym. ..." */
                    const char *d2 = strchr(dot + 2, '.');
                    snprintf(venue, sizeof venue, "%.*s", d2 ? (int)(d2 - dot - 2) : 60, dot + 2);
                }
            }
            char line[400];
            const char *hazard = venue_hazard(g_venue_line);
            snprintf(line, sizeof line, "You against %s%s%s.%s%s L3 for tips, R3 for how the fight stands.", who,
                     venue[0] ? " at " : "", venue, hazard ? " " : "", hazard ? hazard : "");
            logf_("fight: %s (fighters %d)", line, nfighters);
            say(line, 0);
        }
    }
    g_fighting = 1;
    g_rec_fight = 1;
    g_was_live = 1;
    g_live_serial = g_screen_loads;
    float mx = memf(actor(me) + F_POS_X), mz = memf(actor(me) + F_POS_Z);
    float best = 1e9f; int foe = -1;
    /* An opponent with no health left is in the DANGER zone, still fighting until he is finished off, so he
       still counts; one at zero only loses out to another who still has health (a team match). */
    for (int pass = 0; pass < 2 && foe < 0; pass++)
        for (int s = 0; s < 4; s++) {
            if (s == me || !actor_active(s) || (pass == 0 && memf(actor(s) + F_HEALTH) <= 0)) continue;
            float dx = memf(actor(s) + F_POS_X) - mx, dz = memf(actor(s) + F_POS_Z) - mz, d = sqrtf(dx * dx + dz * dz);
            if (d < best) { best = d; foe = s; }
        }
    /* where the opponent is for the 3D sound: from you, along the camera's right and into the screen
       (camera: the view record at 0x2FB158, eye at +0x4C and target at +0x5C, as the port's photo mode reads it) */
    if (foe >= 0) {
        uint32_t view = mem32(0x2FB158u);
        float dx = memf(actor(foe) + F_POS_X) - mx, dz = memf(actor(foe) + F_POS_Z) - mz;
        if (view && (view & 0x7FFFFFFFu) < 0x08000000u) {
            float ex = memf(view + 0x4C), ez = memf(view + 0x54), tx = memf(view + 0x5C), tz = memf(view + 0x64);
            float fx = tx - ex, fz = tz - ez, fl = sqrtf(fx * fx + fz * fz);
            if (fl > 1e-3f && isfinite(fl)) {
                fx /= fl; fz /= fl;                     /* into the screen */
                float rx = -fz, rz = fx;                /* the camera's right: {-cos(yaw), 0, sin(yaw)} with yaw = atan2(fx, fz) */
                float right = dx * rx + dz * rz, ahead = dx * fx + dz * fz;
                g_src_x = right; g_src_z = -ahead;
            }
        } else { g_src_x = 0; g_src_z = -1; }
    }
    /* states, for learning what grabs and the rest look like */
    for (int s = 0; s < 4; s++) {
        if (!actor_active(s)) continue;
        uint32_t st = mem32(actor(s) + F_STATE);
        if (st != g_last_state[s]) {
            logf_("fight: state slot %d%s %u -> %u (distance %.2f)", s, s == me ? " (you)" : "", g_last_state[s], st, foe >= 0 ? best : -1.0);
            if (s == me && g_set.thud && is_grab_state(st) && !is_grab_state(g_last_state[s])) play(SND_THUD, 1.0f, 0);
            if (s == me) {
                /* grabs, being grabbed and going down, said as they happen (the states are above IS_GRABBING) */
                uint32_t was = g_last_state[s];
                const char *line = NULL;
                if (IS_GRABBING(st) && !IS_GRABBING(was)) line = "You grab him.";
                else if (IS_GRABBED(st) && !IS_GRABBED(was)) line = GetTickCount() - g_grab_warned_at < 1500 ? "Got you!" : "You're grabbed!";
                else if (IS_DOWN(st) && !IS_DOWN(was)) line = "You're down!";
                if (line) { logf_("fight: %s", line); say(line, 1); }
            }
            /* a big throw: seen in the pictures as a lift and slam, worth thousands of points. 97 comes on a
               dazed fighter (95/96), 101 from a hold. Not a Blazin' move: those came before going Blazin'. */
            if ((st == 97 || st == 101) && g_last_state[s] != st) {
                const char *line = st == 97
                    ? (s == me ? "Big throw! You grab him while he's dazed, lift him up and slam him into the floor."
                               : "Big throw! You're dazed, and your opponent lifts you up and slams you into the floor.")
                    : (s == me ? "Big throw! You swing him around and slam him into the floor."
                               : "Big throw! Your opponent swings you around and slams you into the floor.");
                logf_("fight: %s", line);
                if (g_set.descriptions) say(line, 1);
            }
            /* the opponent reaches for a grab (state 30): about half a second before it takes hold, so warn now */
            if (s != me && s == foe && st == 30 && g_last_state[s] != 30) {
                logf_("fight: opponent reaches for a grab");
                say("Grab!", 1);
                g_grab_warned_at = GetTickCount();
            }
            /* the fighter you face is dazed */
            if (s != me && st == 96 && g_last_state[s] != 95 && g_last_state[s] != 96) { logf_("fight: opponent dazed"); say("He's dazed. Grab him!", 0); }
            if (s == me && st == 96 && g_last_state[s] != 95 && g_last_state[s] != 96) logf_("fight: you are dazed");   /* not said: strikes on you stay quiet */
            g_last_state[s] = st;
        }
    }
    /* Blazin' moves: thrown from a hold (33/34) while that fighter is Blazin', and they take a big piece of
       health (seen at 16:16:13: Blazin' at 06, a grab, a hold, then the knockout from the hold). An ordinary
       grab after going Blazin' is not one, so it waits for the damage. */
    {
        static DWORD you_said_for, foe_said_for, hold_at; static float hold_hp_foe, hold_hp_me; static int was_hold;
        DWORD tnow = GetTickCount();
        uint32_t mst = mem32(actor(me) + F_STATE);
        int hold = mst == 33 ? 1 : mst == 34 ? 2 : 0;
        float hm = memf(actor(me) + F_HEALTH), mhm = memf(actor(me) + F_HEALTH_MAX);
        int other = foe;
        for (int s2 = 0; s2 < 4 && other < 0; s2++) if (s2 != me && actor_active(s2)) other = s2;
        float hf = other >= 0 ? memf(actor(other) + F_HEALTH) : 0, mhf = other >= 0 ? memf(actor(other) + F_HEALTH_MAX) : 0;
        if (hold != was_hold) { hold_hp_me = hm; hold_hp_foe = hf; hold_at = tnow; }
        /* an ordinary hold lasts 3 seconds at most (measured); a Blazin' move keeps it about 6 */
        int long_hold = hold && tnow - hold_at > 3200;
        if (hold == 1 && mhf > 0 && g_you_blazin_at && tnow - g_you_blazin_at < BLAZIN_MS && you_said_for != g_you_blazin_at
            && (hold_hp_foe - hf >= 0.2f * mhf || long_hold)) {
            you_said_for = g_you_blazin_at;
            const char *line = "Blazin' move! The screen flashes white as you unleash it on him.";
            logf_("fight: %s", line);
            if (g_set.descriptions) say(line, 1);
            rec_moment("blazin move", "your Blazin' move");
        }
        if (hold == 2 && mhm > 0 && g_foe_blazin_at && tnow - g_foe_blazin_at < BLAZIN_MS && foe_said_for != g_foe_blazin_at
            && (hold_hp_me - hm >= 0.2f * mhm || long_hold)) {
            foe_said_for = g_foe_blazin_at;
            const char *line = "Blazin' move! Your opponent unleashes his Blazin' move on you.";
            logf_("fight: %s", line);
            if (g_set.descriptions) say(line, 1);
            rec_moment("blazin move", "the opponent's Blazin' move");
        }
        was_hold = hold;
    }
    /* The Blazin' meter, from the game's own flags (+0x93E): bit 0 ready, bit 1 running. */
    {
        static uint8_t last_flags[4];
        if (!g_blazin_seeded) { for (int s2 = 0; s2 < 4; s2++) last_flags[s2] = actor_active(s2) ? mem8(actor(s2) + F_BLAZIN) & 3 : 0; g_blazin_seeded = 1; }
        DWORD tnow = GetTickCount();
        for (int s2 = 0; s2 < 4; s2++) {
            if (!actor_active(s2)) { last_flags[s2] = 0; continue; }
            uint8_t f = mem8(actor(s2) + F_BLAZIN) & 3, was = last_flags[s2];
            int mine = s2 == me;
            if ((f & 1) && !(was & 1) && !(f & 2)) {
                char named[96];
                snprintf(named, sizeof named, "%s's Blazin' is ready. Watch out.", foe_label(s2));
                const char *line = mine ? "Blazin' ready! Flick the right stick to go Blazin'."
                                 : foes_in_fight() > 1 ? named : "His Blazin' is ready. Watch out.";
                logf_("fight: slot %d Blazin' ready", s2); say(line, 0);
            }
            if ((f & 2) && !(was & 2)) { if (mine) g_you_blazin_at = tnow; else g_foe_blazin_at = tnow; }
            if (!(f & 2) && (was & 2)) {
                logf_("fight: slot %d Blazin' over", s2);
                if (mine) { g_you_blazin_at = 0; say("Your Blazin' has run out.", 0); }
                else {
                    g_foe_blazin_at = 0;
                    char named[96]; snprintf(named, sizeof named, "%s's Blazin' is over.", foe_label(s2));
                    say(foes_in_fight() > 1 ? named : "His Blazin' is over.", 0);
                }
            }
            last_flags[s2] = f;
        }
    }
    /* R3 outside the tutorial: how the fight stands */
    if (g_status_wanted) {
        g_status_wanted = 0;
        char line[300]; int n = 0;
        for (int pass = 0; pass < 2; pass++)
            for (int s2 = 0; s2 < 4; s2++) {
                if (!actor_active(s2) || (pass == 0) != (s2 == me)) continue;
                float h = memf(actor(s2) + F_HEALTH), mh = memf(actor(s2) + F_HEALTH_MAX), m = memf(actor(s2) + F_METER);
                uint8_t f = mem8(actor(s2) + F_BLAZIN);
                int pct = mh > 0 ? (int)(h * 100 / mh + 0.5f) : 0; if (pct < 0) pct = 0;
                const char *who = s2 == me ? "You" : foes_in_fight() > 1 ? foe_label(s2) : "Him";
                n += snprintf(line + n, sizeof line - n, "%s: health %d%s, %s. ", who, pct, pct <= 0 ? ", in danger" : " percent",
                              (f & 2) ? "Blazin'" : (f & 1) ? "Blazin' ready" : "");
                if (!(f & 3)) { n -= 2; n += snprintf(line + n, sizeof line - n, "meter %d percent. ", (int)(m + 0.5f)); }
            }
        logf_("fight: status %s", line); say(line, 1);
    }
    /* a big hit (a quarter of anyone's health inside 1.5 seconds, like a Blazin' move): keep the pictures */
    {
        static float hp_was[4]; static DWORD hp_at[4];
        DWORD tnow = GetTickCount();
        for (int s = 0; s < 4; s++) {
            if (!actor_active(s)) continue;
            float h = memf(actor(s) + F_HEALTH), mh = memf(actor(s) + F_HEALTH_MAX);
            if (!(mh > 0)) continue;
            if (tnow - hp_at[s] > 4000) { hp_was[s] = h; hp_at[s] = tnow; continue; }   /* fresh start */
            if (hp_was[s] - h >= 0.25f * mh) {
                char note[96];
                snprintf(note, sizeof note, "big hit on %s: %.0f%% to %.0f%%", s == me ? "you" : "the opponent", hp_was[s] * 100 / mh, h * 100 / mh);
                logf_("fight: %s", note);
                /* (no pictures for big hits any more: they are described) */
                hp_was[s] = h; hp_at[s] = tnow;
            } else if (tnow - hp_at[s] >= 1500 || h > hp_was[s]) { hp_was[s] = h; hp_at[s] = tnow; }
        }
    }
    /* Health, yours and your opponents': said once at half and once at 10 percent; back above 75 (a new round) resets. */
    int opponents = 0;
    for (int s = 0; s < 4; s++) if (s != me && actor_active(s)) opponents++;
    for (int s = 0; s < 4; s++) {
        if (!actor_active(s)) continue;
        float h = memf(actor(s) + F_HEALTH), mh = memf(actor(s) + F_HEALTH_MAX);
        if (!(mh > 0)) continue;
        if (h < 0) h = 0;
        float pct = h * 100.0f / mh;
        char who[32], line[96];
        if (s == me) snprintf(who, sizeof who, "Your health is");
        else snprintf(who, sizeof who, "%s", foe_label(s));
        if (pct > 75) g_health_band[s] = 0;     /* health comes back by itself: only well above half starts again */
        if (g_health_band[s] < 1 && pct <= 50 && pct > 10) {
            g_health_band[s] = 1;
            if (s == me) snprintf(line, sizeof line, "%s at half.", who); else snprintf(line, sizeof line, "%s at half health.", who);
            logf_("fight: slot %d at %.0f%%", s, pct); say(line, 0);
        }
        if (g_health_band[s] < 2 && pct <= 10 && pct > 0) {
            g_health_band[s] = 2;
            if (s == me) snprintf(line, sizeof line, "%s at 10 percent.", who); else snprintf(line, sizeof line, "%s at 10 percent health.", who);
            logf_("fight: slot %d at %.0f%%", s, pct); say(line, 0);
        }
        /* no health left: the DANGER zone, where a Blazin' move, a big throw or a finisher knocks him out */
        if (g_health_band[s] < 3 && pct <= 0) {
            g_health_band[s] = 3;
            if (s == me) snprintf(line, sizeof line, "You're in danger! One more big move knocks you out.");
            else snprintf(line, sizeof line, "%s in danger! Finish him with a Blazin' move or a big grab.", opponents > 1 ? who : "Opponent");
            logf_("fight: slot %d in danger", s); say(line, 0);
        }
    }
    if (GetTickCount() - g_dist_log_at > 1000) {
        g_dist_log_at = GetTickCount();
        logf_("fight: opponent %.1f to the right, %.1f into the screen", g_src_x, -g_src_z);

        logf_("fight: distance %.2f to slot %d; you %.2f %.2f %.2f, them %.2f %.2f %.2f", best, foe, mx, memf(actor(me) + 0x48), mz,
              foe >= 0 ? memf(actor(foe) + F_POS_X) : 0, foe >= 0 ? memf(actor(foe) + 0x48) : 0, foe >= 0 ? memf(actor(foe) + F_POS_Z) : 0);
    }
    int paused = g_step_fn && GetTickCount() - g_step_at > 300;
    if (paused != g_fight_paused) {
        g_fight_paused = paused;
        logf_("fight: %s", paused ? "paused" : "running");
    }
    if (foe < 0 || !g_set.clicks || paused) { InterlockedExchange(&g_click_ms, 0); return; }
    /* Measured in fights: fighters touch (grabs, hits) at about 7 to 9 units; the far side of a venue is 50 or more.
       In reach: about 16 clicks a second. Across the room: about one a second. */
    float near_d = 7.5f, far_d = 45.0f, t = (best - near_d) / (far_d - near_d);
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    InterlockedExchange(&g_click_ms, (LONG)(60 + powf(t, 1.3f) * 940));
}

/* ---- the pause menu in a fight ----
 * Not a Flash screen: the game draws it itself. Found by snapshots: a global at 0x3795FC points at an object
 * whose +0x2C is the pause menu's state: +0x28 the highlighted row (0 music, 1 sound effects, 2 announcer,
 * 3 vibration, 4 quit, 5 accept changes), the volumes as floats from +0x08, vibration from +0x20. */
#define G_PAUSE_OWNER 0x003795FCu
static int g_pause_choice = -1;
static DWORD g_pause_box_at;
static int g_pause_row = -1;
static char g_pause_value[64];
static uint32_t pause_state(void)
{
    uint32_t owner = mem32(G_PAUSE_OWNER);
    if (!heap_ok(owner, 0x30)) return 0;
    uint32_t st = mem32(owner + 0x2C);
    if (!heap_ok(st, 0x30) || mem32(st) != 0xFFFFFFFFu) return 0;
    uint32_t row = mem32(st + 0x28);
    return row < 6 ? st : 0;
}
static void pause_row_words(uint32_t st, int row, char *label, int lcap, char *value, int vcap)
{
    static const char *names[] = {"Music", "Sound effects", "Announcer", "Vibration", "Quit", "Accept changes"};
    snprintf(label, lcap, "%s", names[row]);
    value[0] = 0;
    if (row <= 2) {
        float v = memf(st + 0x08 + 4 * row);
        if (v >= 0 && v <= 100.5f) snprintf(value, vcap, "%d percent", (int)(v + 0.5f));
    } else if (row == 3) snprintf(value, vcap, "%s", *(uint8_t *)guest(st + 0x21) ? "on" : "off");
}
static void pause_poll(void)
{
    /* In a match whose step has stopped, with no menu screen loaded since the fight was last running. */
    uint32_t mstate = mem32(G_MATCH_STATE);
    uint32_t phase = mem32(G_PHASE);   /* 3 while the pause menu is up */
    int in_match = phase == 3 && (mstate == 5 || mstate == 8) && g_step_fn &&
                   GetTickCount() - g_step_at > 300 && g_live_serial == g_screen_loads;
    if (!in_match) { g_pause_row = -1; g_pause_choice = -1; return; }
    uint32_t st = pause_state();
    if (!st) return;
    int row = (int)mem32(st + 0x28);
    char label[32], value[64], line[160];
    /* +0x24 is 4 while "Quit? ... Yes / No" is up; the choice is a global, 0 yes, 1 no. */
    uint32_t mode = mem32(st + 0x24);
    /* The box opens on No; left is Yes and right is No (followed from the pad, see pad_filter). */
    if (mode == 4) {
        /* said after the box's own words ("Quit? Either all current progress ...") */
        if (g_pause_choice < 0) { g_pause_choice = 1; g_pause_box_at = GetTickCount(); logf_("pause: quit box"); }
        if (g_pause_box_at && GetTickCount() - g_pause_box_at > 900) { g_pause_box_at = 0; if (g_pause_choice == 1) say("No", 0); }
        return;
    }
    if (g_pause_choice >= 0) {   /* back from the box: No says the row again; Yes is leaving the fight */
        int was_yes = g_pause_choice == 0;
        g_pause_choice = -1;
        g_pause_box_at = 0;
        if (was_yes) { g_pause_row = row; return; }
        g_pause_row = -1;
    }
    pause_row_words(st, row, label, sizeof label, value, sizeof value);
    if (row != g_pause_row) {
        int first = g_pause_row < 0;
        g_pause_row = row;
        snprintf(g_pause_value, sizeof g_pause_value, "%s", value);
        snprintf(line, sizeof line, "%s%s%s%s, %d of 6", label, value[0] ? ", " : "", value, "", row + 1);
        logf_("pause: row %d (%s %s), state %08X: %08X %08X %08X %08X %08X %08X %08X %08X %08X", row, label, value, st,
              mem32(st + 8), mem32(st + 12), mem32(st + 16), mem32(st + 20), mem32(st + 24), mem32(st + 28), mem32(st + 32), mem32(st + 36), mem32(st + 0x2C));
        say(line, !first);
    } else if (strcmp(value, g_pause_value)) {
        snprintf(g_pause_value, sizeof g_pause_value, "%s", value);
        logf_("pause: %s now %s", label, value);
        say(value, 1);
    }
}

/* ---- the Story tutorial fight ----
 * The game fetches every instruction at once as the tutorial starts; they are not read out. R3 says the
 * instruction on screen now. Found by snapshots taken at each lesson: a small heap record holds the number
 * of lessons (9) and then the lesson on screen (+0x04), which also counts the step inside a lesson (2 is
 * "grab him", 3 "now attack" while holding). The record ends in the heap's 0D0D0D0D guard at +0x24. */
static volatile int g_tutorial;          /* from Game.EnterTutorialMode() until the next screen loads */
static uint32_t g_tutorial_loads, g_tutorial_rec;
static volatile int g_r3_wanted;
static const char *g_tutorial_steps[] = {
    "Press Y to punch, and X to kick.",
    "Hold the left trigger and press Y or X to throw hard attacks.",
    "Press A to grab your opponent.",
    "While you hold him, press Y or X to attack. If he gets free, grab him again with A.",
    "Hold the left trigger and press A to hard grapple your opponent.",
    "While you hold him in the hard grapple, press Y or X to land attacks.",
    "Press A to grab your opponent.",
    "While you hold him, move the left stick and press A to throw him.",
    "Pull the right trigger to block his attacks.",
    "Move the right stick to blaze.",
    "Press A to grab your opponent.",
    "Move the right stick to knock him out while he is in danger.",
};
#define TUTORIAL_STEPS ((int)(sizeof g_tutorial_steps / sizeof g_tutorial_steps[0]))
static int tutorial_rec_ok(uint32_t va)
{
    if (!heap_ok(va - 4, 0x30)) return 0;
    return mem32(va) == 9 && mem32(va - 4) == 1 && mem32(va + 4) < 16 && mem32(va + 0x10) < 16 && mem32(va + 0x24) == 0x0D0D0D0Du;
}
static int tutorial_step(void)
{
    if (!(g_tutorial_rec && tutorial_rec_ok(g_tutorial_rec))) {
        g_tutorial_rec = 0;
        if (tutorial_rec_ok(0x81009E10u)) g_tutorial_rec = 0x81009E10u;   /* where it was found */
        else
            for (uint32_t va = 0x81000000u; va < 0x84000000u && !g_tutorial_rec; va += 0x1000) {
                if (!heap_ok(va, 0x1000)) continue;
                const uint32_t *w = (const uint32_t *)guest(va);
                for (int i = 1; i + 9 < 0x400; i++)
                    if (w[i] == 9 && w[i - 1] == 1 && w[i + 9] == 0x0D0D0D0Du && tutorial_rec_ok(va + i * 4)) { g_tutorial_rec = va + i * 4; break; }
            }
        if (g_tutorial_rec) logf_("tutorial: lesson record at %08X", g_tutorial_rec);
    }
    return g_tutorial_rec ? (int)mem32(g_tutorial_rec + 4) : -1;
}
static void tutorial_poll(void)
{
    if (g_tutorial_carry) { g_tutorial_carry = 0; g_tutorial = 1; g_tutorial_loads = g_screen_loads; logf_("tutorial: still on"); }
    if (g_tutorial && g_screen_loads != g_tutorial_loads) { g_tutorial = 0; g_tutorial_rec = 0; logf_("tutorial: over"); }
    if (!g_r3_wanted) return;
    if (!g_tutorial) { g_r3_wanted = 0; return; }
    int n = tutorial_step();
    logf_("tutorial: R3, instruction %d", n);
    if (n >= 0 && n < TUTORIAL_STEPS) { g_r3_wanted = 0; say(g_tutorial_steps[n], 1); return; }
    if (++g_r3_wanted > 6) { g_r3_wanted = 0; say("The first instruction is not on screen yet.", 1); }   /* try again for a moment */
}
static void tutorial_begin(void)
{
    g_tutorial = 1; g_tutorial_loads = g_screen_loads; g_tutorial_rec = 0;
    logf_("tutorial: started");
    say("Tutorial fight. Press R3, the right stick, at any time to hear what to do next.", 0);
}
/* While the tutorial runs, only the pause menu's words are read. */
static int tutorial_quiet(const char *t)
{
    if (!g_tutorial) return 0;
    return strcmp(t, "GAME PAUSED") && strcmp(t, "YES") && strcmp(t, "NO") && strncmp(t, "QUIT?", 5) &&
           strncmp(t, "WILL BE LOST", 12);
}

/* The pause menu's labels are fetched together as it opens: the row reader says them one at a time instead. */
static int pause_word(const char *t)
{
    static const char *w[] = {"MUSIC", "SOUND EFFECTS", "ANNOUNCER", "QUIT", "ACCEPT CHANGES", "VIBRATION", "ON", "OFF", NULL};
    uint32_t phase = mem32(G_PHASE), mstate = mem32(G_MATCH_STATE);
    if (!((phase == 1 || phase == 3) && (mstate == 5 || mstate == 8) && g_live_serial == g_screen_loads)) return 0;
    for (int i = 0; w[i]; i++) if (!strcmp(t, w[i])) return 1;
    return 0;
}

/* ---- the match summary: who won, and each side's score, points and earnings (numbers drawn as text
 * inside playerContent1 for player 1 and playerContent2 for the other side). ---- */
static void summary_clean(const char *in, char *out, int cap)
{
    while (*in == '$' && in[1] == '$') in++;             /* "$$0" is "$0" */
    if (*in == '$' && in[1] && (in[1] == '-' || isdigit((unsigned char)in[1]))) in++;   /* "$750" is a format mark */
    snprintf(out, cap, "%s", in);
}
static void summary_side(Placed *content, char *out, int cap, const char *who)
{
    char score[32] = "", pts[32] = "", cash[32] = "", purse[32] = "", earn[32] = "", name[64] = "", t[64];
    char bonus[600] = "";
    int nb = 0;
    Placed *list = NULL;
    for (int i = 0; i < g_nplaced; i++) {
        Placed *c = &g_placed[i];
        if (c->parent != content->va) continue;
        if (!strcmp(c->name, "scoreText") && text_of(c, t, sizeof t)) summary_clean(t, score, sizeof score);
        else if (!strcmp(c->name, "points") && inner_text(c->va, t, sizeof t)) summary_clean(t, pts, sizeof pts);
        else if (!strcmp(c->name, "cash") && inner_text(c->va, t, sizeof t)) summary_clean(t, cash, sizeof cash);
        else if (!strcmp(c->name, "purse") && inner_text(c->va, t, sizeof t)) summary_clean(t, purse, sizeof purse);
        else if (!strcmp(c->name, "earnings") && inner_text(c->va, t, sizeof t)) summary_clean(t, earn, sizeof earn);
        else if (!strcmp(c->name, "szFighterNameMov")) text_of(c, name, sizeof name);
        else if (!strcmp(c->name, "listContents")) list = c;
    }
    /* the bonuses: leftItemN (what for) and rightItemN (points) */
    if (list) for (int k = 0; k < 40; k++) {
        char ln[16], rn[16], lt[64] = "", rt[32] = "", v[32];
        snprintf(ln, sizeof ln, "leftItem%d", k); snprintf(rn, sizeof rn, "rightItem%d", k);
        Placed *l = NULL, *r = NULL;
        for (int i = 0; i < g_nplaced; i++) if (g_placed[i].parent == list->va) {
            if (!strcmp(g_placed[i].name, ln)) l = &g_placed[i];
            else if (!strcmp(g_placed[i].name, rn)) r = &g_placed[i];
        }
        if (!l) break;
        if (!inner_text(l->va, lt, sizeof lt)) continue;
        if (r) inner_text(r->va, rt, sizeof rt);
        summary_clean(rt, v, sizeof v);
        for (char *q = lt + 1; *q; q++) if (q[-1] != ' ') *q = (char)tolower((unsigned char)*q);   /* COLD COCK: Cold Cock */
        nb += snprintf(bonus + nb, sizeof bonus - nb, "%s %s, ", lt, v);
        if (nb >= (int)sizeof bonus) { nb = sizeof bonus - 1; break; }
    }
    if (!name[0]) snprintf(name, sizeof name, "%s", who);
    int n = snprintf(out, cap, "%s: score %s. %s", name, score, bonus);
    if (n < cap) n += snprintf(out + n, cap - n, "total points %s", pts);
    if (n < cap && cash[0]) n += snprintf(out + n, cap - n, ", %s dollars from points", cash);
    if (n < cap && purse[0]) n += snprintf(out + n, cap - n, ", purse %s dollars", purse);
    if (n < cap) snprintf(out + n, cap - n, ", total earnings %s dollars", earn);
}
static void summary_poll(void)
{
    /* the numbers count up after the screen appears: speak once they have stopped changing for 2 s */
    static char last[1600];
    static DWORD same_since, started;
    DWORD now = GetTickCount();
    if (!g_summary_at || now < g_summary_at) return;
    if (!started) { started = now; last[0] = 0; same_since = now; }
    g_summary_at = now + 250;
    scan_placed();
    Placed *p1 = placed_named("playerContent1"), *p2 = placed_named("playerContent2");
    if (!p1) { if (now - started > 20000) { g_summary_at = 0; started = 0; } return; }
    char a[700], b[700] = "", line[1600];
    summary_side(p1, a, sizeof a, "You");
    if (p2) summary_side(p2, b, sizeof b, "Opponent");
    snprintf(line, sizeof line, "%s%s%s%s%s", g_match_result == 1 ? "You win! " : g_match_result == 0 ? "You lose. " : "", a,
             b[0] ? ". " : "", b, ".");
    if (strcmp(line, last)) { snprintf(last, sizeof last, "%s", line); same_since = now; }
    int any = 0;
    for (const char *q = line; *q; q++) if (*q >= '1' && *q <= '9') { any = 1; break; }
    if ((now - same_since < 2000 || (!any && now - started < 12000)) && now - started < 20000) return;
    g_summary_at = 0; started = 0;
    logf_("summary: %s", line);
    say(line, 0);
}

/* ---- the rewards card: rewardItemHeaderN (what kind) with item0.. (what was won), read top to bottom ---- */
static void rewards_poll(void)
{
    if (!g_rewards_at || GetTickCount() - g_rewards_at < 900) return;
    g_rewards_at = 0;
    scan_placed();
    Placed *hdr[12]; int nh = 0;
    for (int i = 0; i < g_nplaced && nh < 12; i++) if (!strncmp(g_placed[i].name, "rewardItemHeader", 16)) hdr[nh++] = &g_placed[i];
    for (int a = 0; a < nh; a++) for (int b = a + 1; b < nh; b++) if (hdr[b]->y < hdr[a]->y) { Placed *t = hdr[a]; hdr[a] = hdr[b]; hdr[b] = t; }
    char line[1200] = ""; int n = 0;
    for (int h = 0; h < nh; h++) {
        char head[96] = "", items[400] = ""; int ni = 0;
        for (int i = 0; i < g_nplaced; i++) {
            Placed *c = &g_placed[i];
            if (c->parent != hdr[h]->va) continue;
            char t[128];
            if (!c->name[0] && text_of(c, t, sizeof t)) snprintf(head, sizeof head, "%s", t);
            else if (!strncmp(c->name, "item", 4) && inner_text(c->va, t, sizeof t)) ni += snprintf(items + ni, sizeof items - ni, "%s%s", ni ? ", " : "", t);
        }
        if (n < (int)sizeof line) n += snprintf(line + n, sizeof line - n, "%s: %s. ", head, items);
    }
    if (!n) return;
    logf_("rewards: %s", line);
    say(line, 0);
}

/* ---- the mod menu ---- */
/* A problem report on the desktop: the mod's version, the game's folder, the settings, and the logs of this
   run and the one before (access.log is started again each time the game starts). */
static void report_append(FILE *out, const char *title, const char *path)
{
    fprintf(out, "\r\n===== %s =====\r\n", title);
    FILE *in = fopen(path, "rb");
    if (!in) { fprintf(out, "(none)\r\n"); return; }
    char buf[16384]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) fwrite(buf, 1, n, out);
    fclose(in);
}
static void save_report(void)
{
    char desk[MAX_PATH] = "", path[MAX_PATH], src[MAX_PATH];
    if (!GetEnvironmentVariableA("USERPROFILE", desk, sizeof desk)) { say("The report could not be saved.", 1); return; }
    /* the desktop, also when OneDrive keeps it */
    char test[MAX_PATH]; snprintf(test, sizeof test, "%s\\OneDrive\\Desktop", desk);
    if (GetFileAttributesA(test) != INVALID_FILE_ATTRIBUTES) snprintf(path, sizeof path, "%s\\Def Jam Access report.txt", test);
    else snprintf(path, sizeof path, "%s\\Desktop\\Def Jam Access report.txt", desk);
    FILE *out = fopen(path, "wb");
    if (!out) { say("The report could not be saved.", 1); return; }
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(out, "Def Jam Access %s problem report, %04d-%02d-%02d %02d:%02d\r\nGame folder: %s\r\n",
            MOD_VERSION, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, g_dir);
    snprintf(src, sizeof src, "%ssettings.ini", g_access); report_append(out, "settings.ini", src);
    if (g_log) fflush(g_log);
    snprintf(src, sizeof src, "%saccess.log", g_access); report_append(out, "this run (access.log)", src);
    snprintf(src, sizeof src, "%saccess-previous.log", g_access); report_append(out, "the run before (access-previous.log)", src);
    fclose(out);
    logf_("report: saved to %s", path);
    say("Report saved on your desktop as Def Jam Access report dot t x t. Attach it when you report the problem on GitHub.", 1);
}

enum { M_CLICKS, M_CLICK_VOL, M_THUD, M_SPATIAL, M_VOLUME, M_DESC, M_VOICE, M_RATE, M_RECORD, M_UPDATES, M_TEST, M_COMBOS, M_TIPS, M_PRACTICE, M_REPORT, M_CLOSE, M_COUNT };
/* Lists read in the menu with left and right: the game's punch and kick combos (ai.viv's combo database,
   combos.txt) and its general fighting tips (fighting_tips.txt). */
typedef struct { char **line; int n, at; } TextList;
static TextList g_combos, g_ftips;
static void list_load(TextList *l, const char *file)
{
    if (l->line) return;
    char path[MAX_PATH], buf[600];
    snprintf(path, sizeof path, "%s%s", g_access, file);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    l->line = calloc(256, sizeof *l->line);
    while (l->line && l->n < 256 && fgets(buf, sizeof buf, f)) {
        buf[strcspn(buf, "\r\n")] = 0;
        if (buf[0]) l->line[l->n++] = _strdup(buf);
    }
    fclose(f);
    l->at = -1;
}
static void list_step(TextList *l, int dir)
{
    if (!l->n) { say("The list is empty.", 1); return; }
    if (l->at < 0) l->at = dir < 0 ? l->n - 1 : 0;
    else if (dir) l->at = (l->at + (dir > 0 ? 1 : l->n - 1)) % l->n;
    char line[700]; snprintf(line, sizeof line, "%s %d of %d.", l->line[l->at], l->at + 1, l->n);
    say(line, 1);
}
static volatile int g_menu_open, g_menu_item;
static int devmenu_showing(void);
static WORD g_pad_prev, g_pad_swallow;
typedef DWORD (WINAPI *xi_state_fn2)(DWORD, void *);
static xi_state_fn2 g_xi_get, g_xi_get_ex;

static void menu_item_text(int i, char *out, int cap)
{
    switch (i) {
    case M_CLICKS: snprintf(out, cap, "Proximity clicks, %s", g_set.clicks ? "on" : "off"); break;
    case M_CLICK_VOL: snprintf(out, cap, "Proximity click volume, %d percent", g_set.click_volume); break;
    case M_THUD: snprintf(out, cap, "Grab thud, %s", g_set.thud ? "on" : "off"); break;
    case M_VOLUME: snprintf(out, cap, "Sound effects volume, %d percent", g_set.volume); break;
    case M_DESC: snprintf(out, cap, "Audio description for movies, scenes and Blazin' moves, %s", g_set.descriptions ? "on" : "off"); break;
    case M_SPATIAL: snprintf(out, cap, "3D fight sounds with Steam Audio, %s%s", g_set.spatial ? "on" : "off",
                             g_set.spatial && !g_spatial_ok ? " (Steam Audio did not load: plain left and right)" : ""); break;
    case M_VOICE: snprintf(out, cap, "Speech, %s", voice_name(g_set.voice)); break;
    case M_RATE: snprintf(out, cap, "Windows voice speed, %d percent", g_set.rate); break;
    case M_RECORD: snprintf(out, cap, "Picture recorder for new descriptions, %s", g_set.record ? "on" : "off"); break;
    case M_UPDATES: snprintf(out, cap, "Automatic updates when the game starts, %s. Version %s", g_set.updates ? "on" : "off", MOD_VERSION); break;
    case M_TEST: snprintf(out, cap, "Test the fight sounds"); break;
    case M_COMBOS: list_load(&g_combos, "combos.txt"); snprintf(out, cap, "Combo list, %d combos. Left and right to hear them", g_combos.n); break;
    case M_TIPS: list_load(&g_ftips, "fighting_tips.txt"); snprintf(out, cap, "The game's fighting tips, %d tips. Left and right to hear them", g_ftips.n); break;
    case M_PRACTICE: snprintf(out, cap, "Practice mode: EA's developer menu. Pick any fighters and venue and fight. A to open, Back to leave it"); break;
    case M_REPORT: snprintf(out, cap, "Save a problem report to your desktop. A to save"); break;
    default: snprintf(out, cap, "Close the mod menu"); break;
    }
}

static void menu_say(int with_position)
{
    char t[200], line[260];
    menu_item_text(g_menu_item, t, sizeof t);
    if (with_position) snprintf(line, sizeof line, "%s, %d of %d", t, g_menu_item + 1, M_COUNT);
    else snprintf(line, sizeof line, "%s", t);
    say(line, 1);
}

static void menu_test(void)
{
    for (int i = 0; i < 6; i++) {
        EnterCriticalSection(&g_mix_lock);
        for (int v = 0; v < 24; v++)
            if (g_voices[v].sound < 0) { g_voices[v] = (Voice){SND_CLICK, -(i * RATE / 7), g_set.click_volume / 100.0f, 0}; break; }
        LeaveCriticalSection(&g_mix_lock);
    }
    EnterCriticalSection(&g_mix_lock);
    for (int v = 0; v < 24; v++) if (g_voices[v].sound < 0) { g_voices[v] = (Voice){SND_THUD, -RATE, 1.0f, 0}; break; }
    LeaveCriticalSection(&g_mix_lock);
    say(g_spatial_ok && g_set.spatial ? "Clicks, then the grab thud. With 3D sound they come from in front of you."
                                       : "Clicks, then the grab thud.", 1);
}

static void menu_change(int dir)    /* dir: +1 / -1 for left and right, 0 for A */
{
    int *flag = NULL, *pct = NULL;
    switch (g_menu_item) {
    case M_CLICKS: flag = &g_set.clicks; break;
    case M_THUD: flag = &g_set.thud; break;
    case M_DESC: flag = &g_set.descriptions; break;
    case M_SPATIAL: flag = &g_set.spatial; break;
    case M_RECORD: flag = &g_set.record; break;
    case M_UPDATES: flag = &g_set.updates; break;
    case M_VOICE:
        g_set.voice = (g_set.voice + (dir < 0 ? 2 : 1)) % 3;
        g_voice_want = g_set.voice;
        settings_save();
        menu_say(0);
        return;
    case M_RATE: pct = &g_set.rate; break;
    case M_CLICK_VOL: pct = &g_set.click_volume; break;
    case M_VOLUME: pct = &g_set.volume; break;
    case M_TEST: if (!dir) menu_test(); return;
    case M_COMBOS: list_load(&g_combos, "combos.txt"); list_step(&g_combos, dir ? dir : 1); return;
    case M_TIPS: list_load(&g_ftips, "fighting_tips.txt"); list_step(&g_ftips, dir ? dir : 1); return;
    case M_REPORT:
        if (!dir) save_report();
        return;
    case M_PRACTICE:
        if (!dir) {
            typedef void (*dev_fn)(int);
            dev_fn req = (dev_fn)sym("dev_module_request");
            if (!req) { say("The developer menu was not found in this version of the game.", 1); return; }
            g_menu_open = 0;
            g_practice = 1;
            req(0);
            say("Opening the developer menu.", 1);
        }
        return;
    case M_CLOSE: if (!dir) { g_menu_open = 0; say("Mod menu closed.", 1); } return;
    }
    if (flag) *flag = !*flag;
    if (pct) {
        int step = dir ? dir * 10 : 10;
        *pct += step;
        if (!dir && *pct > 100) *pct = 10;          /* A goes round */
        if (*pct > 100) *pct = 100;
        if (*pct < 10) *pct = 10;
        if (pct == &g_set.click_volume) play(SND_CLICK, g_set.click_volume / 100.0f, 0);
        else if (pct == &g_set.volume) play(SND_THUD, 1.0f, 0);
        else g_voice_rate = g_set.rate;
    }
    g_record = g_set.record;
    settings_save();
    menu_say(0);
}

static int menu_screen(void)
{
    return !strcmp(g_screen, "intMain/preStart.swf") || !strcmp(g_screen, "intMain/mainMenu.swf");
}

/* The pad, between the game and XInput: opens the menu and keeps its presses from the game. */
static void pad_filter(void *state)
{
    WORD *buttons = (WORD *)((BYTE *)state + 4);
    /* injected right-stick pushes (test input: "rs <up|down|left|right> <ms>") */
    if (g_rs_until && GetTickCount() < g_rs_until) {
        *(SHORT *)((BYTE *)state + 12) = g_rs_x;
        *(SHORT *)((BYTE *)state + 14) = g_rs_y;
    }
    /* injected trigger pulls (test input) arrive as the two unused button bits */
    if (*buttons & 0x0400) { *((BYTE *)state + 6) = 255; *buttons &= ~0x0400; }
    if (*buttons & 0x0800) { *((BYTE *)state + 7) = 255; *buttons &= ~0x0800; }
    SHORT *ly = (SHORT *)((BYTE *)state + 10);
    WORD now = *buttons;
    /* the stick as a d-pad, for moving through the menu */
    if (*ly > 20000) now |= 0x0001; else if (*ly < -20000) now |= 0x0002;
    SHORT lx = *(SHORT *)((BYTE *)state + 8);
    if (lx > 20000) now |= 0x0008; else if (lx < -20000) now |= 0x0004;
    WORD pressed = now & ~g_pad_prev;
    g_pad_prev = now;
    /* EA's developer menu only sees a button held for about a quarter of a second, so a quick tap
       of the d-pad, the stick or A is held there a little longer */
    {
        static WORD dev_hold; static DWORD dev_until;
        if ((pressed & 0x100F) && devmenu_showing()) { dev_hold = pressed & 0x100F; dev_until = GetTickCount() + 300; }
        if (dev_hold) { if (GetTickCount() < dev_until) *buttons |= dev_hold; else dev_hold = 0; }
    }
    /* the right stick in a fight (Blazin'): keep the pictures around it */
    {
        static int rs_out; static DWORD rs_at;
        SHORT rx = *(SHORT *)((BYTE *)state + 12), ry = *(SHORT *)((BYTE *)state + 14);
        int out = rx > 20000 || rx < -20000 || ry > 20000 || ry < -20000;
        if (out && !rs_out && g_fighting) g_you_rs_at = GetTickCount();
        (void)rs_at;
        rs_out = out;
    }
    /* L3: your money. The story profile: the record at 0x3796BC points to a block whose +0x158 is the
       profile (the name, then cash at +0x14, the last fight's earnings at +0x18, dev points at +0x1C). */
    static DWORD l3_at;
    if ((pressed & 0x0040) && GetTickCount() - l3_at > 400 && (g_fighting || (g_opp_id >= 0 && g_opp_serial == g_screen_serial))) {
        l3_at = GetTickCount();
        g_tips_wanted = 1;            /* said on the worker thread, where the fight is read */
    } else if ((pressed & 0x0040) && GetTickCount() - l3_at > 400) {
        l3_at = GetTickCount();
        uint32_t mgr = mem32(0x3796BCu), prof = 0;
        if (mgr && (mgr & 0x7FFFFFFFu) < 0x08000000u) prof = mem32(mgr + 0x158);
        if (!prof || (prof & 0x7FFFFFFFu) >= 0x08000000u || !isalnum(mem8(prof))) {
            /* before the first fight after loading: the loaded Story slot (src/patches/cheats.c), whose +0xC is
               the same profile: P + MEM32(P + 0x5AC7C) * 0x5950 + 0x177C, P = MEM32(game data + 4) */
            uint32_t gd = mem32(0x2FB148u + 0x18u * 4u), pp = gd && (gd & 0x7FFFFFFFu) < 0x08000000u ? mem32(gd + 4) : 0;
            uint32_t idx = pp && (pp & 0x7FFFFFFFu) < 0x08000000u ? mem32(pp + 0x5AC7Cu) : 99;
            if (idx < 16) prof = pp + 0x177Cu + idx * 0x5950u + 0xCu;
        }
        char line[160];
        if (prof && (prof & 0x7FFFFFFFu) < 0x08000000u) {
            char name[24] = "";
            memcpy(name, guest(prof), 23);
            int cash = (int)mem32(prof + 0x14), dev = (int)mem32(prof + 0x1C);
            int ok = isalnum((unsigned char)name[0]) && cash >= 0 && cash < 100000000 && dev >= 0 && dev < 10000000;
            /* fighting styles (cheats.c: slot +0x140 main, +0x141/+0x142 others, 0xFF none; this profile
               pointer is that slot + 0xC, cash being slot +0x20 there and +0x14 here) */
            static const char *styles[] = {"Street fighting", "Kickboxing", "Submissions", "Wrestling", "Martial arts"};   /* byte 0: a new fighter who chose Streetfighter */
            char st[120] = ""; int sn = 0;
            uint8_t sb[4]; memcpy(sb, guest(prof + 0x134), 4);
            for (int k = 0; k < 3; k++) if (sb[k] < 5) sn += snprintf(st + sn, sizeof st - sn, "%s%s", sn ? (k == 2 || sb[2] >= 5 ? " and " : ", ") : "", styles[sb[k]]);
            logf_("money: style bytes %02X %02X %02X %02X", sb[0], sb[1], sb[2], sb[3]);
            if (ok && st[0]) snprintf(line, sizeof line, "You have %d dollars and %d dev points. Your styles: %s.", cash, dev, st);
            else if (ok) snprintf(line, sizeof line, "You have %d dollars and %d dev points.", cash, dev);
            else snprintf(line, sizeof line, "Your money is not available here.");
            logf_("money: %s (profile %08X %s)", line, prof, name);
        } else snprintf(line, sizeof line, "Your money is not available here.");
        say(line, 1);
    }
    static DWORD r3_at;
    if ((pressed & 0x0080) && GetTickCount() - r3_at > 400) {   /* R3: the tutorial's instruction, or how the fight stands */
        r3_at = GetTickCount();
        if (g_tutorial) g_r3_wanted = 1; else if (g_fighting) g_status_wanted = 1;
    }
    if (pressed & 0x000C) g_lr_pressed_at = GetTickCount();   /* left/right, for menus that may not change */
    if (pressed && g_playing[0]) logf_("pad: buttons %04X pressed during %s", pressed, g_playing);   /* did a press end a scene? */
    if (g_pause_choice >= 0 && (pressed & 0x000C)) {
        int no = (pressed & 0x0008) ? 1 : 0;
        if (no != g_pause_choice) { g_pause_choice = no; g_pause_box_at = 0; say(no ? "No" : "Yes", 1); }
    }
    if (!g_menu_open && (pressed & 0x0020) && devmenu_showing()) {
        typedef void (*leave_fn)(void);
        leave_fn leave = (leave_fn)sym("dev_module_leave");
        if (leave) { leave(); g_practice = 0; say("Leaving the developer menu.", 1); }
    } else if (!g_menu_open) {
        if ((pressed & 0x0020) && menu_screen()) {
            g_menu_open = 1;
            g_menu_item = 0;
            char t[200], line[300];
            menu_item_text(0, t, sizeof t);
            snprintf(line, sizeof line, "Def Jam Access mod menu. %s, 1 of %d", t, M_COUNT);
            say(line, 1);
        }
    } else {
        if (pressed & 0x0001) { g_menu_item = (g_menu_item + M_COUNT - 1) % M_COUNT; menu_say(1); }
        if (pressed & 0x0002) { g_menu_item = (g_menu_item + 1) % M_COUNT; menu_say(1); }
        if (pressed & 0x0004) menu_change(-1);
        if (pressed & 0x0008) menu_change(+1);
        if (pressed & 0x1000) menu_change(0);
        if (pressed & (0x2000 | 0x0020)) { g_menu_open = 0; say("Mod menu closed.", 1); }
        if (!g_menu_open) g_pad_swallow = now;     /* held as it closed: kept from the game until let go */
    }
    if (g_menu_open || (g_pad_swallow && (*buttons & g_pad_swallow))) {
        if (!g_menu_open) g_pad_swallow &= *buttons;
        memset((BYTE *)state + 4, 0, 12);             /* nothing pressed, sticks centred */
    } else g_pad_swallow = 0;
}

static DWORD WINAPI hook_xi_get(DWORD i, void *s)
{
    DWORD r = g_xi_get(i, s);
    if (i == 0 && r == ERROR_SUCCESS) pad_filter(s);
    return r;
}

static DWORD WINAPI hook_xi_get_ex(DWORD i, void *s)
{
    DWORD r = g_xi_get_ex(i, s);
    if (i == 0 && r == ERROR_SUCCESS) pad_filter(s);
    return r;
}

static void fight_hooks_start(void)
{
    /* (the hit chime was taken out at the user's request: hits and health are no longer hooked) */
    (void)hook_hit; (void)hook_health;
    uint64_t step = sym("sub_00087700");
    if (step && MH_CreateHook((void *)step, (void *)hook_step, (void **)&g_step_fn) == MH_OK && MH_EnableHook((void *)step) == MH_OK)
        logf_("fight: game step hooked (clicks stop while paused)");
    HMODULE loader = GetModuleHandleA("xinput1_4.dll");
    void *get = loader ? (void *)GetProcAddress(loader, "XInputGetState") : NULL;
    void *get_ex = loader ? (void *)GetProcAddress(loader, (LPCSTR)(uintptr_t)100) : NULL;
    int ok = get && MH_CreateHook(get, (void *)hook_xi_get, (void **)&g_xi_get) == MH_OK && MH_EnableHook(get) == MH_OK;
    if (get_ex && MH_CreateHook(get_ex, (void *)hook_xi_get_ex, (void **)&g_xi_get_ex) == MH_OK) MH_EnableHook(get_ex);
    logf_(ok ? "mod menu: Back on the title screen or main menu" : "mod menu: the pad could not be hooked");
}

/* Grab states: access\fight.txt, "grab_states = 41 42", read when the mod starts. */
static uint32_t g_grab_states[32];
static int g_ngrab;
static void fight_load(void)
{
    char path[MAX_PATH], line[256];
    snprintf(path, sizeof path, "%sfight.txt", g_access);
    /* Seen in fights: the grabber goes 30 (reaching) then 31 or 37 when the grab takes hold. */
    g_ngrab = 0;
    g_grab_states[g_ngrab++] = 31;
    g_grab_states[g_ngrab++] = 37;
    FILE *f = fopen(path, "r");
    if (!f) { logf_("fight: %d grab states", g_ngrab); return; }
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "grab_states", 11)) continue;
        g_ngrab = 0;
        char *p = strchr(line, '=');
        while (p && *p && g_ngrab < 32) {
            p++;
            char *e;
            unsigned long v = strtoul(p, &e, 10);
            if (e == p) { if (!*p || *p == '\n') break; continue; }
            g_grab_states[g_ngrab++] = (uint32_t)v;
            p = e - 1;
        }
    }
    fclose(f);
    logf_("fight: %d grab states", g_ngrab);
}
static int is_grab_state(uint32_t s)
{
    for (int i = 0; i < g_ngrab; i++) if (g_grab_states[i] == s) return 1;
    return 0;
}
static int descriptions_enabled(void) { return g_set.descriptions; }
