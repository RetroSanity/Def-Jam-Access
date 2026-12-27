/* ---- fight sounds and the mod menu -------------------------------------------------------------
 * Included into access.c (after the guest-memory helpers and before hooks_start).
 *
 *   A little mixer of its own (waveOut, 44.1 kHz stereo) plays the mod's sounds over the game's:
 *     in-reach knock    when the one you target is close enough to punch or grab
 *     hit chime         when an attack of yours takes health off an opponent
 *     grab thud         when you grab an opponent
 *   Fighter records and the hit and health functions come from the port's own research
 *   (src/patches/cheats.c, src/hooks/test_telemetry.c, test_observations.c).
 *
 *   The mod menu: Back on the title screen or the main menu (both say so). Up and down move (it wraps), A selects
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
/* Who a fighter is up against and who is on his side: the first two words of his record point at fighter
 * records, +0x00 at the one he is targeting (in a one on one, each other) and +0x04 at his partner in a team
 * match (0 otherwise). Seen in two on twos at the Chop Shop: targets 2,2,1,1 and partners 1,0,3,2. */
static int actor_slot(uint32_t rec);
#define F_TARGET  0x00u
/* Knocked out of a team match or a free-for-all: no health left and lying in state 21 for good (a knocked-out
 * fighter stays in it to the end; the state also passes by for a moment in ordinary falls). */
static DWORD g_ko_since[4];       /* when the fighter went into state 21 with no health; 0 if not */
static void ko_track(void)
{
    DWORD now = GetTickCount();
    for (int s = 0; s < 4; s++) {
        int lying = actor_active(s) && mem32(actor(s) + 0x30u) == 21 && *(float *)guest(actor(s) + 0x350u) <= 0;
        if (!lying) g_ko_since[s] = 0;
        else if (!g_ko_since[s]) g_ko_since[s] = now ? now : 1;
    }
}
static int is_ko(int s) { return s >= 0 && s < 4 && g_ko_since[s] && GetTickCount() - g_ko_since[s] >= 2500; }
#define F_PARTNER 0x04u
static int partner_slot(void)
{
    int me = human_slot();
    if (me < 0) return -1;
    int p = actor_slot(mem32(actor(me) + F_PARTNER));
    return p >= 0 && p != me && actor_active(p) ? p : -1;
}
static int target_slot(void)
{
    int me = human_slot();
    if (me < 0) return -1;
    int t = actor_slot(mem32(actor(me) + F_TARGET));
    return t >= 0 && t != me && actor_active(t) && t != partner_slot() ? t : -1;
}
static int is_partner(int s) { return s >= 0 && s == partner_slot(); }
static int foes_in_fight(void)
{
    int n = 0, me = human_slot(), p = partner_slot();
    for (int s = 0; s < 4; s++) if (s != me && s != p && actor_active(s)) n++;
    return n;
}
static const char *foe_label(int s)
{
    static char buf[4][64];
    if (is_partner(s)) {
        snprintf(buf[s], sizeof buf[s], "Your partner%s%s", g_slot_name[s][0] ? " " : "", g_slot_name[s]);
        return buf[s];
    }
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
    int clicks, click_volume, chime, thud, volume, descriptions, record, spatial, voice, rate, updates, weapons, hazards, targets, grabwarn, autocounter, blockwarn, geiger;
} g_set = {1, 60, 1, 1, 80, 1, 0, 1, 0, 50, 1, 1, 1, 1, 1, 0, 1, 1};

static void settings_save(void)
{
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%ssettings.ini", g_access);
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "# Def Jam Access settings (the mod menu changes these)\nclicks=%d\nclick_volume=%d\nchime=%d\nthud=%d\nvolume=%d\ndescriptions=%d\nrecord=%d\nspatial=%d\nvoice=%d\nrate=%d\nupdates=%d\nweapons=%d\nhazards=%d\ntargets=%d\ngrabwarn=%d\nautocounter=%d\nblockwarn=%d\ngeiger=%d\n",
            g_set.clicks, g_set.click_volume, g_set.chime, g_set.thud, g_set.volume, g_set.descriptions, g_set.record, g_set.spatial, g_set.voice, g_set.rate, g_set.updates, g_set.weapons, g_set.hazards, g_set.targets, g_set.grabwarn, g_set.autocounter, g_set.blockwarn, g_set.geiger);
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
        else if (sscanf(line, "weapons=%d", &v) == 1) g_set.weapons = v;
        else if (sscanf(line, "hazards=%d", &v) == 1) g_set.hazards = v;
        else if (sscanf(line, "targets=%d", &v) == 1) g_set.targets = v;
        else if (sscanf(line, "autocounter=%d", &v) == 1) g_set.autocounter = v;
        else if (sscanf(line, "blockwarn=%d", &v) == 1) g_set.blockwarn = v < 0 || v > 2 ? 1 : v;
        else if (sscanf(line, "geiger=%d", &v) == 1) g_set.geiger = v;
        else if (sscanf(line, "grabwarn=%d", &v) == 1) g_set.grabwarn = v < 0 || v > 2 ? 1 : v;
    }
    g_record = g_set.record;
    if (g_set.voice < 0 || g_set.voice > 2) g_set.voice = 0;
    g_voice_want = g_set.voice;
    g_voice_rate = g_set.rate;
    fclose(f);
}

/* ---- the mixer ---- */
#define RATE 44100
#define BUF_FRAMES 512      /* about 12 ms a buffer: the grab warning has to be heard at once */
#define NBUF 5
enum { SND_CLICK, SND_CHIME, SND_THUD, SND_WEAPON, SND_HAZARD, SND_REACH, SND_GRAB, SND_BLOCK, SND_COUNT };
static short *g_snd[SND_COUNT];
static int g_snd_len[SND_COUNT];
typedef struct { int sound, pos; float gain, pan; int chan; } Voice;   /* chan: 0 panned, else a 3D channel (CH_...) */
enum { CH_NONE, CH_FOE, CH_WEAPON, CH_HAZARD, CH_WARN, CH_COUNT };
static Voice g_voices[24];
static CRITICAL_SECTION g_mix_lock;
static HWAVEOUT g_wave;
static WAVEHDR g_hdr[NBUF];
static short g_buf[NBUF][BUF_FRAMES * 2];
static HANDLE g_mix_thread, g_mix_event;
static volatile LONG g_mix_stop;
static volatile LONG g_click_ms;      /* 0: no clicks; else the time between clicks */
static volatile LONG g_hum_on;        /* the in-reach hum: on while the one you target is close enough to hit or grab */
static volatile float g_hum_level;    /* 0 at the edge of grab reach, 1 close enough for a punch: louder and higher */
static volatile DWORD g_hum_until;    /* and until this time, to try it out from the mod menu */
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
static IPLBinauralEffect g_ipl_bin[CH_COUNT];
static ipl_ctx_release_fn g_ipl_ctx_release;
static ipl_hrtf_release_fn g_ipl_hrtf_release;
static ipl_bin_release_fn g_ipl_bin_release;
static ipl_bin_apply_fn g_ipl_bin_apply;
static int g_spatial_ok;
static volatile float g_src_x = 0.0f, g_src_z = -1.0f;   /* the opponent, as Steam Audio's listener sees it: x right, -z ahead */
/* the other 3D channels: the nearest weapon you can get, and the hazard by your opponent */
static volatile float g_ch_x[CH_COUNT] = {0, 0, 0, 0, 0}, g_ch_z[CH_COUNT] = {-1, -1, -1, -1, -1};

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
    for (int c = 1; c < CH_COUNT; c++)      /* one per sound source, so each keeps its own direction */
        if (bin_create(g_ipl_ctx, &as, &bs, &g_ipl_bin[c]) != IPL_STATUS_SUCCESS) { logf_("steam audio: no binaural effect"); return; }
    g_spatial_ok = 1;
    logf_("steam audio: binaural 3D sound ready");
}

static void spatial_stop(void)
{
    g_spatial_ok = 0;
    for (int c = 1; c < CH_COUNT; c++) { if (g_ipl_bin[c] && g_ipl_bin_release) g_ipl_bin_release(&g_ipl_bin[c]); g_ipl_bin[c] = NULL; }
    if (g_ipl_hrtf && g_ipl_hrtf_release) g_ipl_hrtf_release(&g_ipl_hrtf);
    if (g_ipl_ctx && g_ipl_ctx_release) g_ipl_ctx_release(&g_ipl_ctx);
    g_ipl_hrtf = NULL; g_ipl_ctx = NULL;
    if (g_phonon) { FreeLibrary(g_phonon); g_phonon = NULL; }
}

/* mono (the positional sounds of one channel) into the stereo mix, from that channel's direction */
static void spatial_mix(const float *mono, float *acc, int ch)
{
    float x = ch == CH_FOE ? g_src_x : g_ch_x[ch], z = ch == CH_FOE ? g_src_z : g_ch_z[ch], len = sqrtf(x * x + z * z);
    if (len < 1e-4f) { x = 0; z = -1; len = 1; }
    x /= len; z /= len;
    if (g_spatial_ok && g_set.spatial && g_ipl_bin[ch]) {
        static float in[BUF_FRAMES], outl[BUF_FRAMES], outr[BUF_FRAMES];
        memcpy(in, mono, sizeof in);
        float *ip[1] = {in}, *op[2] = {outl, outr};
        IPLAudioBuffer ib = {1, BUF_FRAMES, ip}, ob = {2, BUF_FRAMES, op};
        IPLBinauralEffectParams bp; memset(&bp, 0, sizeof bp);
        bp.direction.x = x; bp.direction.y = 0; bp.direction.z = z;
        bp.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
        bp.spatialBlend = 1.0f;
        bp.hrtf = g_ipl_hrtf;
        g_ipl_bin_apply(g_ipl_bin[ch], &bp, &ib, &ob);
        for (int f = 0; f < BUF_FRAMES; f++) { acc[f * 2] += outl[f] * 1.4f; acc[f * 2 + 1] += outr[f] * 1.4f; }
    } else {
        /* equal-power pan from left-right only */
        float a = (x + 1) * 0.785398f, gl = cosf(a), gr = sinf(a);
        for (int f = 0; f < BUF_FRAMES; f++) { acc[f * 2] += mono[f] * gl * 1.41f; acc[f * 2 + 1] += mono[f] * gr * 1.41f; }
    }
}

static void make_sounds2(void);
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
    make_sounds2();
}

/* weapon: a short metallic clink (inharmonic partials, like a bar of steel tapped), 150 ms;
   hazard: a low two-note warning horn, falling, 320 ms */
static void make_sounds2(void)
{
    const double pi = 3.14159265358979;
    int n = RATE * 150 / 1000;
    g_snd[SND_WEAPON] = (short *)calloc(n, sizeof(short)); g_snd_len[SND_WEAPON] = n;
    for (int i = 0; i < n; i++) {
        double t = (double)i / RATE, env = exp(-t / 0.035) * (i < 30 ? i / 30.0 : 1);
        g_snd[SND_WEAPON][i] = (short)(11000 * env * (sin(2 * pi * 2093 * t) + 0.7 * sin(2 * pi * 5730 * t) + 0.45 * sin(2 * pi * 3410 * t)));
    }
    n = RATE * 320 / 1000;
    g_snd[SND_HAZARD] = (short *)calloc(n, sizeof(short)); g_snd_len[SND_HAZARD] = n;
    double ph = 0;
    for (int i = 0; i < n; i++) {
        double t = (double)i / RATE, f = t < 0.15 ? 392 : 262;
        double seg = t < 0.15 ? t : t - 0.16, env = (seg < 0 ? 0 : exp(-seg / 0.09) * (seg < 0.006 ? seg / 0.006 : 1));
        ph += 2 * pi * f / RATE;
        /* a reedy tone: odd harmonics */
        g_snd[SND_HAZARD][i] = (short)(9000 * env * (sin(ph) + 0.33 * sin(3 * ph) + 0.15 * sin(5 * ph)));
    }
    /* grab warning: a sharp rising zip, 600 to 1800 Hz in 110 ms, square-ish so it cuts through */
    n = RATE * 110 / 1000;
    g_snd[SND_GRAB] = (short *)calloc(n, sizeof(short)); g_snd_len[SND_GRAB] = n;
    ph = 0;
    for (int i = 0; i < n; i++) {
        double t = (double)i / RATE, f = 600 + 1200 * t / 0.11, env = (i < 40 ? i / 40.0 : 1) * (t > 0.09 ? (0.11 - t) / 0.02 : 1);
        ph += 2 * pi * f / RATE;
        g_snd[SND_GRAB][i] = (short)(14000 * env * (sin(ph) + 0.3 * sin(3 * ph)));
    }
    /* block warning: two quick falling notes, "da-dum" (880 then 587 Hz, 70 ms each), brassy */
    n = RATE * 160 / 1000;
    g_snd[SND_BLOCK] = (short *)calloc(n, sizeof(short)); g_snd_len[SND_BLOCK] = n;
    ph = 0;
    for (int i = 0; i < n; i++) {
        double t = (double)i / RATE, f = t < 0.08 ? 880 : 587, seg = t < 0.08 ? t : t - 0.08;
        double env = (seg < 0.004 ? seg / 0.004 : 1) * exp(-seg / 0.05);
        ph += 2 * pi * f / RATE;
        g_snd[SND_BLOCK][i] = (short)(12000 * env * (sin(ph) + 0.5 * sin(2 * ph) + 0.25 * sin(3 * ph)));
    }
    /* in reach: a hollow wooden knock, a pitch falling fast from 1100 to 700 Hz, 90 ms */
    n = RATE * 90 / 1000;
    g_snd[SND_REACH] = (short *)calloc(n, sizeof(short)); g_snd_len[SND_REACH] = n;
    ph = 0;
    for (int i = 0; i < n; i++) {
        double t = (double)i / RATE, f = 700 + 400 * exp(-t / 0.01), env = exp(-t / 0.022) * (i < 20 ? i / 20.0 : 1);
        ph += 2 * pi * f / RATE;
        g_snd[SND_REACH][i] = (short)(20000 * env * (sin(ph) + 0.25 * sin(2.01 * ph)));
    }
}

static void play_at(int sound, float gain, int chan)
{
    EnterCriticalSection(&g_mix_lock);
    for (int i = 0; i < 24; i++)
        if (g_voices[i].sound < 0) { g_voices[i] = (Voice){sound, 0, gain, 0, chan}; break; }
    LeaveCriticalSection(&g_mix_lock);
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
    static float mono[CH_COUNT][BUF_FRAMES];
    memset(mono, 0, sizeof mono);
    int any_pos[CH_COUNT] = {0};
    for (int i = 0; i < 24; i++) {
        Voice *v = &g_voices[i];
        if (v->sound < 0) continue;
        const short *s = g_snd[v->sound];
        int len = g_snd_len[v->sound];
        int ch = v->chan ? v->chan : (v->sound == SND_CLICK || v->sound == SND_THUD || v->sound == SND_REACH) && v->pan == 0 ? CH_FOE : CH_NONE;
        int positional = ch != CH_NONE;
        float gl = v->gain * master * (v->pan > 0 ? 1 - v->pan : 1), gr = v->gain * master * (v->pan < 0 ? 1 + v->pan : 1);
        for (int f = 0; f < BUF_FRAMES; f++) {
            int p = v->pos + f;
            if (p < 0) continue;
            if (p >= len) break;
            if (positional) { mono[ch][f] += s[p] * v->gain * master; any_pos[ch] = 1; }
            else { acc[f * 2] += s[p] * gl; acc[f * 2 + 1] += s[p] * gr; }
        }
        v->pos += BUF_FRAMES;
        if (v->pos >= len) v->sound = -1;
    }
    LeaveCriticalSection(&g_mix_lock);
    /* the in-reach hum: a steady low tone with a soft pulse, faded in and out over 40 ms, from your target */
    {
        static double ph1, ph2, ph3; static float amp;
        const double pi = 3.14159265358979;
        int testing = g_hum_until && GetTickCount() < g_hum_until;
        float lvl = testing ? 1.0f : g_hum_level;
        float want = g_hum_on || testing ? g_set.click_volume / 100.0f * master * (0.45f + 0.55f * lvl) : 0, step = 1.0f / (RATE * 0.04f);
        if (want > 0 || amp > 0) {
            for (int f = 0; f < BUF_FRAMES; f++) {
                if (amp < want) { amp += step; if (amp > want) amp = want; }
                else if (amp > want) { amp -= step; if (amp < want) amp = want; }
                double fb = 196.0 + 98.0 * lvl;        /* G3 at the edge of reach up to D4 when close */
                ph1 += 2 * pi * fb / RATE; ph2 += 2 * pi * fb * 2.003 / RATE; ph3 += 2 * pi * (4.0 + 4.0 * lvl) / RATE;
                double pulse = 0.75 + 0.25 * sin(ph3);
                mono[CH_FOE][f] += (float)(6500 * amp * pulse * (sin(ph1) + 0.35 * sin(ph2)));
            }
            if (ph1 > 2 * pi * 1000) { ph1 = fmod(ph1, 2 * pi); ph2 = fmod(ph2, 2 * pi); ph3 = fmod(ph3, 2 * pi); }
            any_pos[CH_FOE] = 1;
        }
    }
    /* the binaural effect keeps a short tail: run it on silence too, so the tail plays out */
    static int tail[CH_COUNT];
    for (int c = 1; c < CH_COUNT; c++) {
        if (any_pos[c]) tail[c] = 4;
        if (any_pos[c] || tail[c] > 0) { spatial_mix(mono[c], acc, c); if (!any_pos[c]) tail[c]--; }
    }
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
static int cam_rel(float dx, float dz, float *right, float *ahead);
static int partner_slot(void);
static void grab_warn_step(void);
static void hook_step(void) { g_step_at = GetTickCount(); g_step_fn(); grab_warn_step(); }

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
static volatile DWORD g_ls_until;
static volatile SHORT g_ls_x, g_ls_y;
static int g_match_result = -1;          /* from the last knockout: 1 you won, 0 you lost, -1 not known */
static volatile DWORD g_you_rs_at;       /* when you last pushed the right stick in a fight (Blazin') */
static DWORD g_you_blazin_at, g_foe_blazin_at;
static int g_blazin_seeded;      /* 0: take the Blazin' flags as they are (a new match, or back from a pause) */
static volatile DWORD g_grab_warned_at;
static volatile int g_status_wanted;
static volatile int g_weapons_wanted;     /* LB in a fight: what weapons are around */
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

/* ---- weapons and hazards in a fight ----
 * Weapons: the game's weapon controller (CWeaponControll) is one of three static objects, picked by the game
 * mode the way the game's own getter (0x44AC0) picks it; 16 weapons of 0xD0 bytes from +0xC: +4 the weapon's
 * kind (its place in weapon.xml, -1 for none), +8 who has it (0 to 3 a fighter's slot, 4 and up someone in the
 * crowd, -1 flying through the air, -2 on the floor), its matrix at +0xC with the position at +0x3C. A fighter's +0x8D4 bit 0 is set while he
 * holds a weapon, and +0x8D0 picks his entry (0xA4 bytes) at 0x3BE778, whose +4 is the weapon's kind.
 * Hazards: the venue's collision walls (the .cli file, loaded as "CLLX": the count at 0x3BF1C0, the data at
 * 0x3BF1C8). Each wall points at its kind's 0x30-byte entry; a kind with an environment attack number
 * (+0x10, +0x14 or +0x18) is something a fighter can be thrown into: the rail, a pillar, a juice machine. */
#define WEAPON_TABLE 0x003BE778u
#define F_WEAPON_IDX 0x8D0u
#define F_WEAPON     0x8D4u
#define G_COLL_COUNT 0x003BF1C0u
#define G_COLL_DATA  0x003BF1C8u
static const unsigned char g_wkind_an[64] = {   /* weapon.xml in order: each entry's <an>, the kind of weapon */
    1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,10,10,11,11,11,11,12,12,13,14,14,14,15,15,15,16,16,16,17,17,17,18,19,
    20,20,21,22,23,24,25,25,26,26,27,28,29,30,0,0,0,0,0,0,0,0,0,0};
static const char *g_wname[31][2] = {
    {"a", "weapon"}, {"a", "pool cue"}, {"a", "shovel"}, {"a", "broom"}, {"a", "baseball bat"}, {"a", "welding torch"},
    {"a", "tyre iron"}, {"a", "metal pipe"}, {"a", "long metal pipe"}, {"a", "sledgehammer"}, {"some", "bolt cutters"},
    {"a", "wooden plank"}, {"a", "barbed-wire plank"}, {"a", "cane"}, {"a", "drain pipe"}, {"an", "exhaust pipe"},
    {"a", "crowbar"}, {"a", "hammer"}, {"a", "fluorescent tube"}, {"a", "golf club"}, {"a", "wrench"},
    {"a", "spirit level"}, {"a", "mop"}, {"a", "hockey stick"}, {"a", "light cover"}, {"a", "wire brush"},
    {"a", "windscreen wiper"}, {"a", "brick"}, {"a", "steel bar"}, {"a", "beer bottle"}, {"a", "champagne bottle"}};
static int wkind_an(int kind) { return kind >= 0 && kind < 64 ? g_wkind_an[kind] : 0; }
static const char *wname(int kind) { return g_wname[wkind_an(kind)][1]; }
static const char *wart(int kind) { return g_wname[wkind_an(kind)][0]; }
static int va_ok(uint32_t va) { return va && (va & 0x7FFFFFFFu) < 0x08000000u - 0x100u; }

/* from you to a point, along the camera's right and into the screen; 0 when the camera is not known */
static int cam_rel(float dx, float dz, float *right, float *ahead)
{
    uint32_t view = mem32(0x2FB158u);
    if (!view || (view & 0x7FFFFFFFu) >= 0x08000000u) return 0;
    float ex = memf(view + 0x4C), ez = memf(view + 0x54), tx = memf(view + 0x5C), tz = memf(view + 0x64);
    float fx = tx - ex, fz = tz - ez, fl = sqrtf(fx * fx + fz * fz);
    if (!(fl > 1e-3f) || !isfinite(fl)) return 0;
    fx /= fl; fz /= fl;
    float rx = -fz, rz = fx;
    *right = dx * rx + dz * rz; *ahead = dx * fx + dz * fz;
    return 1;
}

static uint32_t weapon_ctrl(void)
{
    uint32_t p = mem32(0x2FB148u + 9 * 4), mode = 1;
    if (va_ok(p)) mode = mem32(p + 0x2A0);
    uint32_t c = mode == 1 ? 0x376144u : mode == 4 ? 0x379D30u : mode == 7 ? 0x3486A0u : 0;
    return c && mem32(c) == 0x0029EBF8u ? c : 0;
}

/* the nearest point of a hazard to (x, z), and how far it is; -1 when the venue has none */
static float hazard_near(float x, float z, float *hx, float *hz)
{
    uint32_t n = mem32(G_COLL_COUNT), hdr = mem32(G_COLL_DATA);
    if (!va_ok(hdr) || mem32(hdr) != 0x584C4C43u || n == 0 || n > 4000) return -1;
    uint32_t kinds = mem32(hdr + 4);
    if (kinds > 512) return -1;
    uint32_t recs = hdr + 8 + kinds * 0x30, cell0 = hdr + 8;
    float best = -1;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t r = recs + i * 0x48, cell = mem32(r);
        if (cell < cell0 || cell >= recs || !va_ok(cell)) continue;
        if (!(mem32(cell + 0x10) | mem32(cell + 0x14) | mem32(cell + 0x18))) continue;
        if (fabsf(memf(r + 0x3C)) > 0.5f) continue;          /* a floor or a ledge: not a wall to be thrown into */
        /* a wall: its four corners seen from above make a line; take its two ends */
        float px[4], pz[4];
        for (int k = 0; k < 4; k++) { px[k] = memf(r + 8 + k * 12); pz[k] = memf(r + 16 + k * 12); }
        int a = 0, b = 1; float far2 = -1;
        for (int k = 0; k < 4; k++) for (int m = k + 1; m < 4; m++) {
            float d2 = (px[k] - px[m]) * (px[k] - px[m]) + (pz[k] - pz[m]) * (pz[k] - pz[m]);
            if (d2 > far2) { far2 = d2; a = k; b = m; }
        }
        float vx = px[b] - px[a], vz = pz[b] - pz[a], t = far2 > 1e-6f ? ((x - px[a]) * vx + (z - pz[a]) * vz) / far2 : 0;
        if (t < 0) t = 0;
        if (t > 1) t = 1;
        float cx = px[a] + vx * t, cz = pz[a] + vz * t, d = sqrtf((x - cx) * (x - cx) + (z - cz) * (z - cz));
        if (!isfinite(d)) continue;
        if (best < 0 || d < best) { best = d; *hx = cx; *hz = cz; }
    }
    return best;
}

/* The venue the fight is in, from the game itself: a global at 0x34978C points at the venue's file name
 * ("V2BG_12A"). The venue choosers are not always where a fight comes from (a sparring match in the gym),
 * so this comes first. The names are the game's own, with words the venue tips look for. */
static const char *stage_name(void)
{
    static const char *names[24] = {
        NULL, "Hunt's Point Scrapyard", "The Foundation", "Syn Energy Power Plant", "125th Street Station, the subway",
        "The Dragon House", "The Heights", "Red Hook Tire Co.", "D-Mob's alley", "Club 357", "The Gauntlet",
        "Stapleton Athletics, Blaze's gym", "The Chop Shop", "The Pit", "Club Murder", "Crow's office", "Crow's alley",
        "Gun Hill Garage", "The warehouse", "The Terror Dome", "The Limit", "Babylon", "7th Heaven", "The Red Room"};
    uint32_t p = mem32(0x0034978Cu);
    if (!va_ok(p)) return NULL;
    char t[12]; memcpy(t, guest(p), 11); t[11] = 0;
    if (strncmp(t, "V2BG_", 5) || !isdigit((unsigned char)t[5]) || !isdigit((unsigned char)t[6])) return NULL;
    int n = (t[5] - '0') * 10 + (t[6] - '0');
    return n > 0 && n < 24 ? names[n] : NULL;
}

/* An opponent going for a grab on you (state 30, with you as his target): it takes hold about 0.43 to 0.45
 * seconds later. Measured in practice: a punch or kick started within about 0.35 s of his reach reverses it
 * (you 48, him 49) or hits him out of it; held block does not stop a grab, and a grab of your own (A) loses. So the warning has to come at once. Checked every game step, on the game's own thread, and
 * played as a sound (speech would come too late): a sharp rising zip from where he is. */
static volatile LONG g_counter_delay = -1;     /* auto counter: strike this many ms after a grab starts (-1 off) */
static volatile DWORD g_counter_at, g_counter_end;
static volatile WORD g_counter_button = 0x4000;  /* X */
static volatile LONG g_counter_dur = 90;
/* test: a press after an opponent's strike starts (-1 off) */
static volatile LONG g_sresp_delay = -1, g_sresp_dur = 300;
static volatile WORD g_sresp_button = 0x0200;
static volatile LONG g_steplog;                   /* test: log every state change from the game step */
static volatile LONG g_getup;                     /* test: pull block while you lie on the floor, to roll and get up */
static volatile WORD g_press_button;              /* the button the press going on now uses */
static void grab_warn_step(void)
{
    static uint32_t last[4];
    int me = -1;
    for (int s = 0; s < 4; s++) if (actor_active(s) && !actor_cpu(s)) { me = s; break; }
    if (me < 0 || mem32(G_PHASE) != 1) { for (int s = 0; s < 4; s++) last[s] = 0; return; }
    int partner = partner_slot();
    if (g_steplog) {
        static uint32_t lg[4];
        for (int s = 0; s < 4; s++) if (actor_active(s)) {
            uint32_t st = mem32(actor(s) + F_STATE);
            if (st != lg[s]) {
                float dx = memf(actor(s) + F_POS_X) - memf(actor(me) + F_POS_X), dz = memf(actor(s) + F_POS_Z) - memf(actor(me) + F_POS_Z);
                logf_("step: slot %d %u -> %u, %.1f from you, health %.0f", s, lg[s], st, sqrtf(dx * dx + dz * dz), memf(actor(s) + F_HEALTH));
                lg[s] = st;
            }
        }
    }
    if (g_getup) {
        uint32_t mine = mem32(actor(me) + F_STATE);
        DWORD t = GetTickCount();
        if ((mine == 21 || mine == 24 || mine == 104) && !g_counter_at) { g_press_button = 0x0800; g_counter_at = t + 150; g_counter_end = t + 450; }
    }
    /* with several opponents, only the one you are facing (your target) gets the block and grab sounds */
    int facing = target_slot();
    for (int s = 0; s < 4; s++) {
        if (s == me || s == partner || !actor_active(s)) { last[s] = 0; continue; }
        uint32_t st = mem32(actor(s) + F_STATE);
        /* Measured against the CPU in practice: 69 and 71 are quick punches and kicks that land about 0.2 s
           after they start and reach about 19; 70, 72 (a running attack), 73 and 108 to 110 (weapon swings) land
           0.3 to 0.5 s after they start and reach about 24. On the floor, 74 (a stomp), 75, 103, 111 and 112 (weapon
           blows) land about 0.4 s after they start, from up to about 25; block there rolls you away. 100, 107 and 117 are not attacks. */
        uint32_t mine = mem32(actor(me) + F_STATE);
        int down = mine == 21 || mine == 24 || mine == 104;
        int quick = st == 69 || st == 71, slow = st == 70 || st == 72 || st == 73 || (st >= 108 && st <= 110);
        int ground = st == 74 || st == 75 || st == 103 || st == 111 || st == 112;
        if (st != last[s] && g_set.blockwarn && (quick || slow || ground)) {
            int on_me = facing >= 0 ? s == facing : foes_in_fight() <= 1;
            float dx = memf(actor(s) + F_POS_X) - memf(actor(me) + F_POS_X), dz = memf(actor(s) + F_POS_Z) - memf(actor(me) + F_POS_Z);
            float d = sqrtf(dx * dx + dz * dz);
            /* a strike can't come from the one holding you, so being let go of (51, 22) still counts */
            /* knocked off your feet, or being dropped from a throw: you land before his blow does */
            int falling = (mine >= 14 && mine <= 18) || (mine >= 30 && mine <= 55) || mine == 98 || mine == 102;
            int fits = ground ? down || falling : !down;
            float reach = quick ? 19.5f : ground ? 26.0f : 24.0f;
            /* in your fights, many of the hits you weren't warned of came while you were swinging at him too:
               you both close in, so his blow reaches further */
            if (!ground && mine >= 69 && mine <= 80) reach += 8.0f;
            if (on_me && fits && d < reach) {
                float r, a;
                if (cam_rel(dx, dz, &r, &a)) { g_ch_x[CH_WARN] = r; g_ch_z[CH_WARN] = -a; }
                play_at(SND_BLOCK, 1.0f, CH_WARN);
                if (g_set.blockwarn == 2) say(down ? "Roll!" : "Block!", 1);
                if (g_sresp_delay >= 0) { g_press_button = g_sresp_button; g_counter_at = GetTickCount() + (DWORD)g_sresp_delay; g_counter_end = g_counter_at + (DWORD)g_sresp_dur; }
                logf_("fight: slot %d strikes at you (state %u), %.1f away", s, st, d);
            }
        }
        if (st == 30 && last[s] != 30) {
            int on_me = facing >= 0 ? s == facing : foes_in_fight() <= 1;
            float dx = memf(actor(s) + F_POS_X) - memf(actor(me) + F_POS_X), dz = memf(actor(s) + F_POS_Z) - memf(actor(me) + F_POS_Z);
            float d = sqrtf(dx * dx + dz * dz);
            if (on_me && d < 24) {
                float r, a;
                if (cam_rel(dx, dz, &r, &a)) { g_ch_x[CH_WARN] = r; g_ch_z[CH_WARN] = -a; }
                if (g_set.grabwarn) play_at(SND_GRAB, 1.0f, CH_WARN);
                if (g_set.grabwarn == 2) say("Reverse!", 1);
                g_grab_warned_at = GetTickCount();
                LONG cd = g_counter_delay >= 0 ? g_counter_delay : g_set.autocounter ? 0 : -1;
                if (cd >= 0) { g_press_button = g_counter_button; g_counter_at = GetTickCount() + (DWORD)cd; g_counter_end = g_counter_at + (DWORD)g_counter_dur; }
                logf_("fight: slot %d goes for a grab on you, %.1f away", s, d);
            }
        }
        last[s] = st;
    }
}

static int g_obj_seeded, g_obj_new_match;   /* new match: weapons may be named again */
static void objects_poll(int me, int foe, float mx, float mz, float foe_dist)
{
    DWORD now = GetTickCount();
    static int had[4], had_kind[4], had_slot[4];
    static DWORD lose_at[4]; static int lose_kind[4], lose_slot[4];
    /* a weapon just gone from his hands is said a moment later, once it is clear where it went; a pick-up too,
       so one knocked straight out of his hands is said as one */
    static DWORD gain_at[4];
    static int wstate[16], wkind[16], wsaid[16];
    static DWORD wheld_at[16];        /* when a fighter last had it: one he let go of doesn't "land in the ring" */
    uint32_t ctrl = weapon_ctrl();
    /* who holds a weapon */
    int has[4] = {0}, kind[4] = {-1, -1, -1, -1}, slot_of[4] = {-1, -1, -1, -1};
    for (int s = 0; s < 4; s++) {
        if (!actor_active(s)) continue;
        has[s] = mem8(actor(s) + F_WEAPON) & 1;
        if (has[s]) {
            uint32_t idx = mem32(actor(s) + F_WEAPON_IDX);
            kind[s] = idx < 16 ? (int)mem32(WEAPON_TABLE + idx * 0xA4 + 4) : -1;
            slot_of[s] = idx < 16 ? (int)mem32(WEAPON_TABLE + idx * 0xA4) : -1;
        }
    }
    if (!g_obj_seeded) {
        g_obj_seeded = 1;
        for (int s = 0; s < 4; s++) { had[s] = has[s]; had_kind[s] = kind[s]; had_slot[s] = slot_of[s]; }
        for (int k = 0; k < 16; k++) {
            uint32_t sl = ctrl + 0xC + k * 0xD0;
            wkind[k] = ctrl ? (int)mem32(sl + 4) : -1; wstate[k] = ctrl ? (int)mem32(sl + 8) : 0;
            if (g_obj_new_match) wsaid[k] = 0;     /* back from a pause or a Blazin' cut-in: what was said stays said */
        }
        g_obj_new_match = 0;
        for (int s = 0; s < 4; s++) lose_at[s] = gain_at[s] = 0;
    }
    if (g_set.weapons) {
        /* picked up, lost, taken */
        int gained = -1, lost = -1;
        for (int s = 0; s < 4; s++) {
            if (has[s] && !had[s]) gained = gained < 0 ? s : gained;
            if (!has[s] && had[s]) lost = lost < 0 ? s : lost;
        }
        for (int pass = 0; pass < 2; pass++)       /* pick-ups first: one taken off another fighter is said once */
        for (int s = 0; s < 4; s++) {
            char line[160] = "";
            const char *who = g_slot_name[s][0] ? g_slot_name[s] : foes_in_fight() > 1 ? foe_label(s) : "Your opponent";
            if (pass == 0 && has[s] && !had[s]) {
                if (lost >= 0 && lost != s && had_kind[lost] == kind[s]) {         /* taken off another fighter */
                    const char *from = g_slot_name[lost][0] ? g_slot_name[lost] : "your opponent";
                    if (s == me) snprintf(line, sizeof line, "You take the %s from %s!", wname(kind[s]), from);
                    else if (lost == me) snprintf(line, sizeof line, "%s takes your %s!", who, wname(kind[s]));
                    else snprintf(line, sizeof line, "%s takes the %s from %s.", who, wname(kind[s]), from);
                    had[lost] = 0; lose_at[lost] = 0;   /* said here: no "loses" as well */
                } else gain_at[s] = now;
            } else if (pass == 1 && !has[s] && had[s]) {
                lose_at[s] = now;
                lose_kind[s] = had_kind[s]; lose_slot[s] = had_slot[s];
            }
            /* where it went: on the floor (dropped, or knocked from his hands), gone (broken), or somewhere else */
            if (pass == 1 && lose_at[s] && !has[s]) {
                int k = lose_slot[s], st = 99, kd = lose_kind[s];
                if (ctrl && k >= 0 && k < 16) { st = (int)mem32(ctrl + 0xC + k * 0xD0 + 8); kd = (int)mem32(ctrl + 0xC + k * 0xD0 + 4); }
                int settled = kd < 0 || st == -1 || st == -2 || st >= 4 || now - lose_at[s] > 400;
                if (settled) {
                    lose_at[s] = 0;
                    if (k >= 0 && k < 16) wsaid[k] = 1;
                    const char *wn = wname(lose_kind[s]);
                    if (gain_at[s]) {       /* only just picked up */
                        gain_at[s] = 0;
                        int pl = !strcmp(wart(lose_kind[s]), "some");     /* bolt cutters: "them" */
                        const char *how = kd < 0 ? (pl ? "they break" : "it breaks")
                                        : st == -1 || st == -2 ? (s == me ? (pl ? "you drop them" : "you drop it") : (pl ? "drops them" : "drops it"))
                                        : (s == me ? (pl ? "you lose them" : "you lose it") : (pl ? "loses them" : "loses it"));
                        if (s == me) snprintf(line, sizeof line, "You pick up %s %s, but %s.", wart(lose_kind[s]), wn, how);
                        else snprintf(line, sizeof line, "%s picks up %s %s, but %s.", who, wart(lose_kind[s]), wn, how);
                    } else if (kd < 0) {
                        const char *brk = strcmp(wart(lose_kind[s]), "some") ? "breaks" : "break";
                        if (s == me) snprintf(line, sizeof line, "Your %s %s.", wn, brk);
                        else snprintf(line, sizeof line, "%s's %s %s.", who, wn, brk);
                    } else if (st == -1 || st == -2) {
                        if (s == me) snprintf(line, sizeof line, "You drop the %s.", wn);
                        else snprintf(line, sizeof line, "%s drops the %s.", who, wn);
                    } else {
                        if (s == me) snprintf(line, sizeof line, "You lose the %s.", wn);
                        else snprintf(line, sizeof line, "%s loses the %s.", who, wn);
                    }
                }
            } else if (has[s]) lose_at[s] = 0;
            if (pass == 1 && !line[0] && gain_at[s] && has[s] && now - gain_at[s] >= 600) {
                gain_at[s] = 0;
                static int hinted;            /* the grab button drops a weapon: said with your first one */
                if (s == me) snprintf(line, sizeof line, "You pick up %s %s.%s", wart(kind[s]), wname(kind[s]), hinted++ ? "" : " Strike with it; A drops it.");
                else snprintf(line, sizeof line, "%s picks up %s %s.", who, wart(kind[s]), wname(kind[s]));
            }
            if (pass == 1 && gain_at[s] && !has[s] && !lose_at[s]) gain_at[s] = 0;
            if (line[0]) { logf_("fight: %s", line); say(line, 0); }
        }
    }
    for (int s = 0; s < 4; s++) { had[s] = has[s]; had_kind[s] = kind[s]; had_slot[s] = slot_of[s]; }
    if (!ctrl) { if (g_weapons_wanted) { g_weapons_wanted = 0; say("No weapons around.", 1); } return; }
    /* weapons free to take: on the floor, or held out by the crowd */
    float wbest = -1, wbx = 0, wbz = 0; int wslot = -1;
    for (int k = 0; k < 16; k++) {
        uint32_t sl = ctrl + 0xC + k * 0xD0;
        int kd = (int)mem32(sl + 4), st = (int)mem32(sl + 8);
        float x = memf(sl + 0x3C), z = memf(sl + 0x44);
        int free_now = kd >= 0 && kd < 64 && (st == -2 || st >= 4) && isfinite(x) && isfinite(z) && fabsf(x) < 1000 && fabsf(z) < 1000;
        int was_free = wkind[k] >= 0 && (wstate[k] == -2 || wstate[k] >= 4);
        /* said once until it goes to a fighter, breaks or changes: not again each time the crowd passes it on */
        if (kd != wkind[k] || (!free_now && st != -1)) wsaid[k] = 0;
        /* one landing on the floor from the crowd (not dropped by a fighter: that was said) */
        if (st >= 0 && st <= 3) wheld_at[k] = now;
        if (0 && g_set.weapons && free_now && st == -2 && wstate[k] != -2 && !(wkind[k] == kd && wheld_at[k] && now - wheld_at[k] < 3000)) {
            char line[120]; snprintf(line, sizeof line, "%s %s lands in the ring.", wart(kd), wname(kd));
            line[0] = (char)toupper((unsigned char)line[0]);
            logf_("fight: %s (weapon %d at %.1f %.1f)", line, k, x, z); say(line, 0);
        }
        if (free_now != was_free || st != wstate[k] || kd != wkind[k])
            logf_("fight: weapon %d: %s, state %d -> %d, at %.1f %.1f", k, kd >= 0 ? wname(kd) : "none", wstate[k], st, x, z);
        wkind[k] = kd; wstate[k] = st;
        if (!free_now) continue;
        float d = sqrtf((x - mx) * (x - mx) + (z - mz) * (z - mz));
        if (wbest < 0 || d < wbest) { wbest = d; wbx = x; wbz = z; wslot = k; }
    }
    static DWORD wnext, hnext;
    /* LB: every weapon you could take, nearest first, with where it is from you */
    if (g_weapons_wanted) {
        g_weapons_wanted = 0;
        char line[600]; int n = 0, said = 0, used[16] = {0};
        /* the nearest first; the same weapon in the same place is said once with a count ("Three beer bottles") */
        struct { int kd, floor; const char *far_, *where; } w[8]; int nw = 0;
        for (int pick = 0; pick < 8; pick++) {
            int bk = -1; float bd = 1e9f;
            for (int k = 0; k < 16; k++) {
                if (used[k]) continue;
                uint32_t sl = ctrl + 0xC + k * 0xD0;
                int kd = (int)mem32(sl + 4), st = (int)mem32(sl + 8);
                if (kd < 0 || kd >= 64 || !(st == -2 || st >= 4)) continue;
                float x = memf(sl + 0x3C), z = memf(sl + 0x44), d = sqrtf((x - mx) * (x - mx) + (z - mz) * (z - mz));
                if (isfinite(d) && d < bd) { bd = d; bk = k; }
            }
            if (bk < 0) break;
            used[bk] = 1;
            uint32_t sl = ctrl + 0xC + bk * 0xD0;
            int kd = (int)mem32(sl + 4), st = (int)mem32(sl + 8);
            float x = memf(sl + 0x3C), z = memf(sl + 0x44), r = 0, a = 1;
            const char *where = "around you";
            if (cam_rel(x - mx, z - mz, &r, &a)) {
                float ang = atan2f(r, a) * 57.2958f;        /* 0 ahead, + right */
                where = ang > -30 && ang < 30 ? "ahead" : ang >= 30 && ang <= 150 ? "to your right" : ang <= -30 && ang >= -150 ? "to your left" : "behind you";
            }
            w[nw].kd = kd; w[nw].floor = st == -2; w[nw].far_ = bd < 12 ? "close" : bd < 30 ? "a few steps" : "far"; w[nw].where = where; nw++;
        }
        static const char *count_word[] = {"", "", "Two", "Three", "Four", "Five", "Six", "Seven", "Eight"};
        int done[8] = {0};
        for (int i = 0; i < nw && said < 4; i++) {
            if (done[i]) continue;
            int c = 0;
            for (int j = i; j < nw; j++)
                if (!done[j] && w[j].kd == w[i].kd && w[j].floor == w[i].floor && w[j].far_ == w[i].far_ && w[j].where == w[i].where) { done[j] = 1; c++; }
            char what[80]; const char *nm = wname(w[i].kd); size_t l = strlen(nm);
            if (c == 1) snprintf(what, sizeof what, "%s", nm);
            else if (l && nm[l - 1] == 's') snprintf(what, sizeof what, "%s %s", count_word[c], nm);          /* bolt cutters */
            else if (l > 2 && !strcmp(nm + l - 2, "fe")) snprintf(what, sizeof what, "%s %.*sves", count_word[c], (int)l - 2, nm);
            else snprintf(what, sizeof what, "%s %ss", count_word[c], nm);
            int at = n + (said ? 1 : 0);
            n += snprintf(line + n, sizeof line - n, "%s%s %s, %s, %s.", said ? " " : "", what, w[i].floor ? "on the floor" : "in the crowd", w[i].far_, w[i].where);
            if (at < (int)sizeof line) line[at] = (char)toupper((unsigned char)line[at]);
            said++;
        }
        if (!said) snprintf(line, sizeof line, "%s", has[me] ? "No other weapons around. You have one." : "No weapons around.");
        else if (has[me]) n += snprintf(line + n, sizeof line - n, " You are holding %s %s.", wart(kind[me]), wname(kind[me]));
        line[0] = (char)toupper((unsigned char)line[0]);
        logf_("fight: weapons: %s", line);
        say(line, 1);
    }
    if (0 && g_set.weapons && wslot >= 0 && !has[me] && wbest < 30) {
        static DWORD said_at;
        if (!wsaid[wslot] && wbest < 16 && now - said_at > 4000) {
            wsaid[wslot] = 1; said_at = now;
            int kd = wkind[wslot];
            char line[120]; snprintf(line, sizeof line, "%s nearby, %s.", wname(kd), wstate[wslot] == -2 ? "on the floor" : "in the crowd");
            line[0] = (char)toupper((unsigned char)line[0]);
            logf_("fight: %s (%.1f away)", line, wbest); say(line, 0);
        }
        float r, a;
        if (cam_rel(wbx - mx, wbz - mz, &r, &a)) { g_ch_x[CH_WEAPON] = r; g_ch_z[CH_WEAPON] = -a; }
        float t = (wbest - 6) / 24; if (t < 0) t = 0; if (t > 1) t = 1;
        if ((LONG)(now - wnext) >= 0) {
            play_at(SND_WEAPON, 1.0f - 0.5f * t, CH_WEAPON);
            wnext = now + (DWORD)(160 + t * 1100);
        }
    }
    /* a hazard by your opponent, while he is near you */
    if (g_set.hazards && foe >= 0 && foe_dist < 16) {
        float fx = memf(actor(foe) + F_POS_X), fz = memf(actor(foe) + F_POS_Z), hx = 0, hz = 0;
        float hd = hazard_near(fx, fz, &hx, &hz);
        static int was_near; static DWORD log_at;
        int near_h = hd >= 0 && hd < 9.5f;
        if (near_h != was_near || (near_h && now - log_at > 3000)) {
            log_at = now;
            logf_("fight: hazard %s (%.1f from your opponent, at %.1f %.1f)", near_h ? "near" : "gone", hd, hx, hz);
        }
        was_near = near_h;
        if (near_h) {
            float r, a;
            if (cam_rel(hx - mx, hz - mz, &r, &a)) { g_ch_x[CH_HAZARD] = r; g_ch_z[CH_HAZARD] = -a; }
            if ((LONG)(now - hnext) >= 0) { play_at(SND_HAZARD, 0.9f, CH_HAZARD); hnext = now + 1000; }
        }
    }
}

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
            for (int s2 = 0; s2 < 4; s2++) if (actor_active(s2) && s2 != you && !is_partner(s2)) {
                char nm[48] = ""; int id = fight_opponent_id(s2, nm, sizeof nm);
                const char *t = id >= 0 ? fighter_tip(id) : NULL;
                if (t) { size_t tl = strlen(t); n += snprintf(line + n, sizeof line - n, "%s%s ", t, tl && strchr(".!?", t[tl - 1]) ? "" : "."); }
            }
        } else {
            const char *t = fighter_tip(g_opp_id);
            if (t) n += snprintf(line + n, sizeof line - n, "%s ", t);
        }
        const char *stage = g_fighting ? stage_name() : NULL;
        const char *v = stage ? venue_tip(stage) : g_venue_line[0] ? venue_tip(g_venue_line) : NULL;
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
            {
                char named[96]; snprintf(named, sizeof named, "Knockout! %s is down.", foe_label(down));
                snprintf(line, sizeof line, "%s", down == you ? "You are knocked out." : foes_in_fight() > 1 ? named : "Knockout! Your opponent is down.");
            }
            if (g_match_result < 0 || !(blazer >= 0 && blazed >= 0)) {
                if (holder >= 0 && held >= 0) g_match_result = holder == you;
                else if (down >= 0) g_match_result = down != you && !is_partner(down);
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
            int pals = by_flag >= 0 && is_partner(by_flag);
            if (yours) g_you_blazin_at = tnow; else if (!pals) g_foe_blazin_at = tnow;
            char named[200];
            if (pals) snprintf(named, sizeof named, "%s goes Blazin'! He roars as the crowd goes wild.", foe_label(by_flag));
            else snprintf(named, sizeof named, "%s goes Blazin'! He roars as the crowd goes wild. Don't let him grab you.",
                     by_flag >= 0 ? foe_label(by_flag) : "Your opponent");
            const char *line = yours
                ? "You go Blazin'! Close-up on your face as you roar and the crowd goes wild. Grab him and push the right stick for your Blazin' move."
                : (foes_in_fight() > 1 || pals) && by_flag >= 0 ? named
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
        InterlockedExchange(&g_hum_on, 0);
        return;
    }
    if (!g_fighting) {   /* start from where the fighters are, so coming back from a pause mid-grab is no new grab */
        logf_("fight: live, you are slot %d", me);
        g_obj_seeded = 0;
        /* names for the callouts, if this match started before the mod (an update mid-fight) */
        for (int s = 0; s < 4; s++) if (s != me && actor_active(s) && !g_slot_name[s][0]) {
            char nm[48] = ""; if (fight_opponent_id(s, nm, sizeof nm) >= 0) snprintf(g_slot_name[s], sizeof g_slot_name[s], "%s", nm);
        }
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
            g_obj_new_match = 1;
            char who[200] = "", one[48];
            int n = 0;
            int total = 0, k = 0;
            int partner = partner_slot();
            char with[80] = "";
            for (int s = 0; s < 4; s++) if (actor_active(s) && s != me && s != partner) total++;
            for (int s = 0; s < 4; s++) if (actor_active(s) && s != me) {
                int id = fight_opponent_id(s, one, sizeof one);
                snprintf(g_slot_name[s], sizeof g_slot_name[s], "%s", id >= 0 ? one : "");
                if (s == partner) { snprintf(with, sizeof with, " and your partner %s", id >= 0 ? one : ""); continue; }
                k++;
                n += snprintf(who + n, sizeof who - n, "%s%s", k == 1 ? "" : k == total ? " and " : ", ", id >= 0 ? one : "your opponent");
            }
            char venue[80] = "";
            const char *stage = stage_name();
            if (stage) snprintf(venue, sizeof venue, "%s", stage);
            else if (g_venue_line[0]) {
                const char *dot = strchr(g_venue_line, '.');
                snprintf(venue, sizeof venue, "%.*s", dot ? (int)(dot - g_venue_line) : 60, g_venue_line);
                if (!_stricmp(venue, "Map") && dot) {       /* "Map. The gym. ..." */
                    const char *d2 = strchr(dot + 2, '.');
                    snprintf(venue, sizeof venue, "%.*s", d2 ? (int)(d2 - dot - 2) : 60, dot + 2);
                }
            }
            char line[400];
            const char *hazard = venue_hazard(stage ? stage : g_venue_line);
            snprintf(line, sizeof line, "You%s against %s%s%s.%s%s L3 for tips, R3 for how the fight stands.", with, who,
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
    ko_track();
    float best = 1e9f; int foe = -1, partner = partner_slot();
    /* An opponent with no health left is in the DANGER zone, still fighting until he is finished off, so he
       still counts; one at zero only loses out to another who still has health (a team match). */
    for (int pass = 0; pass < 2 && foe < 0; pass++)
        for (int s = 0; s < 4; s++) {
            if (s == me || s == partner || !actor_active(s) || is_ko(s) || (pass == 0 && memf(actor(s) + F_HEALTH) <= 0)) continue;
            float dx = memf(actor(s) + F_POS_X) - mx, dz = memf(actor(s) + F_POS_Z) - mz, d = sqrtf(dx * dx + dz * dz);
            if (d < best) { best = d; foe = s; }
        }
    /* the one you are targeting, when the game says (with more than one opponent, the sounds follow him) */
    {
        int t = target_slot();
        if (t >= 0 && t != foe && !is_ko(t)) {
            float dx = memf(actor(t) + F_POS_X) - mx, dz = memf(actor(t) + F_POS_Z) - mz;
            foe = t; best = sqrtf(dx * dx + dz * dz);
        }
        /* a new target is named once it has held for half a second (the game can switch back and forth) */
        static int said_t = -2, cand = -2; static DWORD cand_at;
        if (!g_fighting) said_t = -2;
        if (t != cand) { cand = t; cand_at = GetTickCount(); }
        if (cand != said_t && cand >= 0 && GetTickCount() - cand_at >= 500 && foes_in_fight() > 1) {
            logf_("fight: targeting slot %d", cand);
            if (said_t != -2 && g_set.targets && g_slot_name[cand][0]) { char line[80]; snprintf(line, sizeof line, "Targeting %s.", g_slot_name[cand]); say(line, 0); }
            said_t = cand;
        }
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
                if (st == 48 && !IS_GRABBING(was) && GetTickCount() - g_grab_warned_at < 1500) line = "Reversed!";   /* you struck through his grab */
                else if (IS_GRABBING(st) && !IS_GRABBING(was)) line = "You grab him.";
                else if (IS_GRABBED(st) && !IS_GRABBED(was)) {
                    /* with several opponents, only said when it's the one you face who has hold of you */
                    int facing = target_slot(), grabber = -1;
                    for (int o = 0; o < 4; o++)
                        if (o != me && !is_partner(o) && actor_active(o) && IS_GRABBING(mem32(actor(o) + F_STATE))) grabber = o;
                    if (foes_in_fight() <= 1 || facing < 0 || grabber < 0 || grabber == facing)
                        line = GetTickCount() - g_grab_warned_at < 1500 ? "Grabbed." : "You're grabbed!";
                    else logf_("fight: grabbed by slot %d, not the one you face (%d): not said", grabber, facing);
                }
                else if (IS_DOWN(st) && !IS_DOWN(was)) line = "You're down!";
                if (line) { logf_("fight: %s", line); say(line, 1); }
            }
            /* a big throw: seen in the pictures as a lift and slam, worth thousands of points. 97 comes on a
               dazed fighter (95/96), 101 from a hold. Not a Blazin' move: those came before going Blazin'. */
            uint32_t my_st = mem32(actor(me) + F_STATE);
            if ((st == 97 || st == 101) && g_last_state[s] != st && (s == me || my_st == 98 || my_st == 102)) {
                const char *line = st == 97
                    ? (s == me ? "Big throw! You grab him while he's dazed, lift him up and slam him into the floor."
                               : "Big throw! You're dazed, and your opponent lifts you up and slams you into the floor.")
                    : (s == me ? "Big throw! You swing him around and slam him into the floor."
                               : "Big throw! Your opponent swings you around and slams you into the floor.");
                logf_("fight: %s", line);
                if (g_set.descriptions) say(line, 1);
            }
            /* the opponent reaching for a grab (state 30) is warned of from the game's own step: grab_warn_step */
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
                int pal = is_partner(s2);
                snprintf(named, sizeof named, pal ? "%s's Blazin' is ready." : "%s's Blazin' is ready. Watch out.", foe_label(s2));
                const char *line = mine ? "Blazin' ready! Flick the right stick to go Blazin'."
                                 : foes_in_fight() > 1 || pal ? named : "His Blazin' is ready. Watch out.";
                logf_("fight: slot %d Blazin' ready", s2); say(line, 0);
            }
            if ((f & 2) && !(was & 2)) { if (mine) g_you_blazin_at = tnow; else if (!is_partner(s2)) g_foe_blazin_at = tnow; }
            if (!(f & 2) && (was & 2)) {
                logf_("fight: slot %d Blazin' over", s2);
                if (mine) { g_you_blazin_at = 0; say("Your Blazin' has run out.", 0); }
                else {
                    g_foe_blazin_at = 0;
                    char named[96]; snprintf(named, sizeof named, "%s's Blazin' is over.", foe_label(s2));
                    say(foes_in_fight() > 1 || is_partner(s2) ? named : "His Blazin' is over.", 0);
                }
            }
            last_flags[s2] = f;
        }
    }
    /* Knocked out with the match going on (a team match or a free-for-all): said as it happens */
    {
        static int was_ko[4]; static uint32_t ko_serial;
        if (ko_serial != g_live_serial) { ko_serial = g_live_serial; for (int s2 = 0; s2 < 4; s2++) was_ko[s2] = is_ko(s2); }
        for (int s2 = 0; s2 < 4; s2++) {
            int ko = is_ko(s2);
            if (ko && !was_ko[s2] && (foes_in_fight() > 1 || partner >= 0)) {   /* a one on one ends with its own knockout line */
                char line[120];
                if (s2 == me) snprintf(line, sizeof line, "%s", partner >= 0 && !is_ko(partner) ? "You're knocked out! Your partner fights on." : "You're knocked out!");
                else snprintf(line, sizeof line, "%s is knocked out.", foe_label(s2));
                logf_("fight: %s", line); say(line, 1);
            }
            was_ko[s2] = ko;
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
                const char *who = s2 == me ? "You" : foes_in_fight() > 1 || is_partner(s2) ? foe_label(s2) : "Him";
                if (is_ko(s2)) {
                    n += snprintf(line + n, sizeof line - n, "%s: %s. ", who, s2 == me ? "you are knocked out" : "knocked out");
                    continue;
                }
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
    for (int s = 0; s < 4; s++) if (s != me && s != partner && actor_active(s)) opponents++;
    for (int s = 0; s < 4; s++) {
        if (!actor_active(s)) continue;
        float h = memf(actor(s) + F_HEALTH), mh = memf(actor(s) + F_HEALTH_MAX);
        if (!(mh > 0)) continue;
        if (h < 0) h = 0;
        float pct = h * 100.0f / mh;
        char who[64], line[160];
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
            else if (is_partner(s)) snprintf(line, sizeof line, "%s in danger! Keep them off him.", who);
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
    if (!paused) objects_poll(me, foe, mx, mz, foe >= 0 ? best : 1e9f);
    /* The Geiger counter: clicks from your target, quicker the closer he is. In reach (about 8 units), about
       16 a second; across the room (45 or more), about one a second. */
    if (foe >= 0 && g_set.geiger && !paused && !is_ko(me)) {
        float near_d = 7.5f, far_d = 45.0f, tq = (best - near_d) / (far_d - near_d);
        if (tq < 0) tq = 0;
        if (tq > 1) tq = 1;
        InterlockedExchange(&g_click_ms, (LONG)(60 + powf(tq, 1.3f) * 940));
    } else InterlockedExchange(&g_click_ms, 0);
    /* In reach: a steady hum from where your target is. Fighters touch at about 8.5 (a grab's hold), and an
       opponent who moves won't be caught from much further: at 16 the hum came on too early (said in play).
       It starts at 11.5, quiet and low, and is fullest at 8.5 and closer. */
    static int in_reach;
    if (foe < 0 || !g_set.clicks || paused || is_ko(me)) { in_reach = 0; InterlockedExchange(&g_hum_on, 0); return; }
    if (!in_reach && best <= 11.5f) in_reach = 1;
    else if (in_reach && best > 12.5f) in_reach = 0;
    float lv = (11.5f - best) / 3.0f;
    g_hum_level = lv < 0 ? 0 : lv > 1 ? 1 : lv;
    InterlockedExchange(&g_hum_on, in_reach);
}

/* ---- the pause menu in a fight ----
 * Not a Flash screen: the game draws it itself. Found by snapshots: a global at 0x3795FC points at an object
 * whose +0x2C is the pause menu's state: +0x28 the highlighted row (0 music, 1 sound effects, 2 announcer,
 * 3 vibration, 4 quit, 5 accept changes), the volumes as floats from +0x08, vibration from +0x20. */
#define G_PAUSE_OWNER 0x003795FCu
static int g_pause_choice = -1;
static DWORD g_pause_words_at;     /* when the pause menu's words were last fetched (it opened) */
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
    uint32_t phase = mem32(G_PHASE);   /* 3 while the pause menu is up in a one on one; it stays 1 in a team match */
    int in_match = (phase == 3 || (phase == 1 && g_pause_words_at && GetTickCount() - g_pause_words_at < 600000)) &&
                   (mstate == 5 || mstate == 8) && g_step_fn &&
                   GetTickCount() - g_step_at > 300 && g_live_serial == g_screen_loads;
    if (!in_match) { g_pause_row = -1; g_pause_choice = -1; if (g_step_fn && GetTickCount() - g_step_at < 300 && GetTickCount() - g_pause_words_at > 2000) g_pause_words_at = 0; return; }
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
static int pause_title(const char *t)     /* "GAME PAUSED": the pause menu has opened */
{
    if (!strcmp(t, "GAME PAUSED")) g_pause_words_at = GetTickCount();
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

enum { M_GEIGER, M_CLICKS, M_CLICK_VOL, M_BLOCKWARN, M_GRABWARN, M_AUTOCOUNTER, M_THUD, M_WEAPONS, M_HAZARDS, M_TARGETS, M_SPATIAL, M_VOLUME, M_DESC, M_VOICE, M_RATE, M_RECORD, M_UPDATES, M_TEST, M_COMBOS, M_TIPS, M_PRACTICE, M_REPORT, M_CLOSE, M_COUNT };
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
    case M_CLICKS: snprintf(out, cap, "In-reach hum while the one you target is close enough to punch or grab, %s", g_set.clicks ? "on" : "off"); break;
    case M_CLICK_VOL: snprintf(out, cap, "In-reach hum volume, %d percent", g_set.click_volume); break;
    case M_THUD: snprintf(out, cap, "Grab thud, %s", g_set.thud ? "on" : "off"); break;
    case M_GEIGER: snprintf(out, cap, "Geiger counter: clicks that speed up as the one you target gets closer, %s", g_set.geiger ? "on" : "off"); break;
    case M_BLOCKWARN: snprintf(out, cap, "Warning to block when an opponent throws a punch, kick or weapon swing at you; on the floor, block rolls you away, %s", g_set.blockwarn == 2 ? "da-dum sound and the word Block" : g_set.blockwarn ? "da-dum sound" : "off"); break;
    case M_AUTOCOUNTER: snprintf(out, cap, "Counter grabs for me: the mod strikes the moment an opponent goes for a grab on you, %s", g_set.autocounter ? "on" : "off"); break;
    case M_GRABWARN: snprintf(out, cap, "Reverse warning, when an opponent goes for a grab on you. Let go of block and punch or kick at once to reverse it, %s", g_set.grabwarn == 2 ? "zip sound and the word Reverse" : g_set.grabwarn ? "zip sound" : "off"); break;
    case M_TARGETS: snprintf(out, cap, "Say who you are targeting when it changes, with more than one opponent, %s", g_set.targets ? "on" : "off"); break;
    case M_WEAPONS: snprintf(out, cap, "Say who picks up or drops a weapon, %s. LB in a fight tells you the weapons around", g_set.weapons ? "on" : "off"); break;
    case M_HAZARDS: snprintf(out, cap, "Hazard horn when your opponent is by something you can throw him into, %s", g_set.hazards ? "on" : "off"); break;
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
    g_hum_until = GetTickCount() + 900;          /* the in-reach hum first */
    EnterCriticalSection(&g_mix_lock);
    for (int v = 0; v < 24; v++) if (g_voices[v].sound < 0) { g_voices[v] = (Voice){SND_THUD, -RATE, 1.0f, 0}; break; }
    g_ch_x[CH_WEAPON] = -1; g_ch_z[CH_WEAPON] = -0.3f; g_ch_x[CH_HAZARD] = 1; g_ch_z[CH_HAZARD] = -0.3f;
    for (int k = 0; k < 3; k++)
        for (int v = 0; v < 24; v++) if (g_voices[v].sound < 0) { g_voices[v] = (Voice){SND_WEAPON, -(RATE * 3 / 2 + k * RATE / 4), 1.0f, 0, CH_WEAPON}; break; }
    for (int v = 0; v < 24; v++) if (g_voices[v].sound < 0) { g_voices[v] = (Voice){SND_HAZARD, -(RATE * 5 / 2), 1.0f, 0, CH_HAZARD}; break; }
    for (int v = 0; v < 24; v++) if (g_voices[v].sound < 0) { g_voices[v] = (Voice){SND_GRAB, -(RATE * 13 / 4), 1.0f, 0}; break; }
    for (int v = 0; v < 24; v++) if (g_voices[v].sound < 0) { g_voices[v] = (Voice){SND_BLOCK, -(RATE * 4), 1.0f, 0}; break; }
    for (int k = 0; k < 6; k++)
        for (int v = 0; v < 24; v++) if (g_voices[v].sound < 0) { g_voices[v] = (Voice){SND_CLICK, -(RATE * 9 / 2 + k * RATE / 6), g_set.click_volume / 100.0f, 0}; break; }
    LeaveCriticalSection(&g_mix_lock);
    say(g_spatial_ok && g_set.spatial ? "The in-reach hum and the grab thud from in front of you, the weapon clink from the left, the hazard horn from the right, then the grab warning, the block warning and the Geiger clicks."
                                       : "The in-reach hum, the grab thud, the weapon clink, the hazard horn, the grab warning, the block warning, then the Geiger clicks.", 1);
}

static void menu_change(int dir)    /* dir: +1 / -1 for left and right, 0 for A */
{
    int *flag = NULL, *pct = NULL;
    switch (g_menu_item) {
    case M_CLICKS: flag = &g_set.clicks; break;
    case M_THUD: flag = &g_set.thud; break;
    case M_WEAPONS: flag = &g_set.weapons; break;
    case M_TARGETS: flag = &g_set.targets; break;
    case M_AUTOCOUNTER: flag = &g_set.autocounter; break;
    case M_GEIGER: flag = &g_set.geiger; break;
    case M_HAZARDS: flag = &g_set.hazards; break;
    case M_DESC: flag = &g_set.descriptions; break;
    case M_SPATIAL: flag = &g_set.spatial; break;
    case M_RECORD: flag = &g_set.record; break;
    case M_UPDATES: flag = &g_set.updates; break;
    case M_BLOCKWARN:
        g_set.blockwarn = (g_set.blockwarn + (dir < 0 ? 2 : 1)) % 3;
        if (g_set.blockwarn) play_at(SND_BLOCK, 1.0f, 0);
        settings_save();
        menu_say(0);
        return;
    case M_GRABWARN:
        g_set.grabwarn = (g_set.grabwarn + (dir < 0 ? 2 : 1)) % 3;
        if (g_set.grabwarn) play_at(SND_GRAB, 1.0f, 0);
        settings_save();
        menu_say(0);
        return;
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
        if (pct == &g_set.click_volume) g_hum_until = GetTickCount() + 800;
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
    if (g_ls_until && GetTickCount() < g_ls_until) {   /* injected left-stick pushes (test input) */
        *(SHORT *)((BYTE *)state + 8) = g_ls_x;
        *(SHORT *)((BYTE *)state + 10) = g_ls_y;
    }
    if (g_rs_until && GetTickCount() < g_rs_until) {
        *(SHORT *)((BYTE *)state + 12) = g_rs_x;
        *(SHORT *)((BYTE *)state + 14) = g_rs_y;
    }
    /* the auto counter: a strike pressed for you at the moment a grab on you can be broken */
    if (g_counter_at) {
        DWORD t = GetTickCount();
        if ((LONG)(t - g_counter_at) >= 0 && (LONG)(t - g_counter_end) < 0) *buttons |= g_press_button;
        else if ((LONG)(t - g_counter_end) >= 0) g_counter_at = 0;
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
        /* the loaded Story slot first (src/patches/cheats.c), whose +0xC is the player's profile:
           P + MEM32(P + 0x5AC7C) * 0x5950 + 0x177C, P = MEM32(game data + 4). The profile manager's +0x158 is
           only a fallback: after a fight it can point at the opponent you just beat ("Freeway"). */
        uint32_t prof = 0;
        {
            uint32_t gd = mem32(0x2FB148u + 0x18u * 4u), pp = gd && (gd & 0x7FFFFFFFu) < 0x08000000u ? mem32(gd + 4) : 0;
            uint32_t idx = pp && (pp & 0x7FFFFFFFu) < 0x08000000u ? mem32(pp + 0x5AC7Cu) : 99;
            if (idx < 16) prof = pp + 0x177Cu + idx * 0x5950u + 0xCu;
            int good = prof && (prof & 0x7FFFFFFFu) < 0x08000000u && isalnum(mem8(prof))
                       && (int)mem32(prof + 0x14) >= 0 && (int)mem32(prof + 0x14) < 100000000;
            if (!good) {
                uint32_t mgr = mem32(0x3796BCu);
                prof = mgr && (mgr & 0x7FFFFFFFu) < 0x08000000u ? mem32(mgr + 0x158) : 0;
            }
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
    {   /* LB in a fight: the weapons you could take, where they are */
        static DWORD lb_at;
        if ((pressed & 0x0100) && g_fighting && GetTickCount() - lb_at > 400) { lb_at = GetTickCount(); g_weapons_wanted = 1; }
    }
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
