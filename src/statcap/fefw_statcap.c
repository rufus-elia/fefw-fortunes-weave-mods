/* FEFW Stat Cap 200 - Fire Emblem: Fortune's Weave (update 131072) on Obelisk Chamber (a code mod DLL, mod API v5).
 *
 * Raises the stat limit of Speed (速さ, stat 4) and Dex (技, stat 3; "Technique" in the data) from 99 to 200 for the player's units.
 *
 * How the game caps a stat (0x6df260, and the same inline in the stat total 0x6def30):
 *     cap = min(class limit JobData+0x14c[i], character limit PersonData+0x232[i]) + class modifier JobData+0x136[i]
 * Both limits are 99 for every class and character, so this mod raises them in the loaded game data (Job.bin and Person.bin
 * records in memory; nothing is written to the game files or the save):
 *   - every class: Speed and Dex limit 200;
 *   - every character in the player's lists (army 0, lists 4..7), checked again every 2 seconds for new recruits: 200.
 * Enemies keep their 99 (their character limit stays), so enemy stats are unchanged. The class modifier still applies
 * (an armoured class with -2 Speed caps at 198). Every part of the game reads the cap from that data: level ups, stat
 * boosters, the stat total, the status screen.
 *
 * Turning it off: rename the mod folder with a leading "_" and restart. Stats already over 99 then show as over the cap
 * (the game holds the total at the cap: 0x6defd0); nothing is lost from the save.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nxrt/mod_api.h"

#define VERSION       "1.0"
#define NEW_CAP       200
#define OLD_CAP       99
static const int kStats[] = {3, 4};       /* Dex (技), Speed (速さ) */

#define OFF_JOBLIST   0x22098a8u   /* std::vector<JobData*>: every class */
#define OFF_POOL      0x220a350u   /* -> unit manager; [+0x38] + 0x87be0 + force * 0x18 = the force's unit list */
#define FORCE_LISTS   0x87be0u
#define U_PERSON      0x188
#define U_NEXT        0x1b0
#define J_LIMIT       0x14c        /* s16[11]: class stat limits */
#define P_LIMIT       0x232        /* s16[11]: character stat limits */
static const uint8_t kForces[] = {0, 4, 5, 6, 7};

static const NxModApi* g_api;
static uint64_t g_base;
static int g_jobs, g_people;          /* raised so far (shown in the panel) */
static volatile int g_shown_jobs, g_shown_people;

static int mapped(uint64_t a, uint64_t n) { return a && g_api->is_mapped(a, n); }
static uint64_t grd64(uint64_t a) { uint64_t v = 0; if (mapped(a, 8)) memcpy(&v, (const void*)(uintptr_t)a, 8); return v; }

static void logf_(int level, const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (g_api && g_api->log) g_api->log(g_api, level, buf);
}

/* the record's ID string (+8) starts with prefix */
static int has_id(uint64_t rec, const char* prefix) {
    uint64_t s = grd64(rec + 8);
    size_t n = strlen(prefix);
    return s && mapped(s, n) && !memcmp((const void*)(uintptr_t)s, prefix, n);
}

/* raises the two limits of one record from 99 (or anything lower) to 200; 1 if it changed */
static int raise(uint64_t rec, int off) {
    int changed = 0;
    for (size_t i = 0; i < sizeof kStats / sizeof *kStats; i++) {
        volatile int16_t* p = (volatile int16_t*)(uintptr_t)(rec + off + 2 * kStats[i]);
        if (*p < NEW_CAP) { *p = NEW_CAP; changed = 1; }
    }
    return changed;
}

static void apply(void) {
    uint64_t b = grd64(g_base + OFF_JOBLIST), e = grd64(g_base + OFF_JOBLIST + 8);
    if (b && e > b && (e - b) / 8 <= 4096 && mapped(b, e - b)) {
        for (uint64_t p = b; p < e; p += 8) {
            uint64_t j = grd64(p);
            if (!j || !mapped(j, 0x230) || !has_id(j, "JID_")) continue;
            g_jobs += raise(j, J_LIMIT);
        }
    }
    uint64_t pool = grd64(g_base + OFF_POOL);
    uint64_t mgr = pool ? grd64(pool + 0x38) : 0;
    if (!mgr) return;
    for (size_t f = 0; f < sizeof kForces; f++) {
        uint64_t list = mgr + FORCE_LISTS + kForces[f] * 0x18ull;
        if (!mapped(list, 0x18)) return;
        uint64_t u = grd64(list);
        for (int guard = 0; u && guard < 1024; guard++) {
            if (!mapped(u, 0x760)) break;
            uint64_t per = grd64(u + U_PERSON);
            if (per && mapped(per, 0x2c0) && has_id(per, "PID_")) g_people += raise(per, P_LIMIT);
            u = grd64(u + U_NEXT);
        }
    }
    g_shown_jobs = g_jobs;
    g_shown_people = g_people;
}

static void on_frame(Ctx* c, void* user) {
    (void)c; (void)user;
    static unsigned n = 0;
    if (n++ % 120 == 0) {                 /* every ~2 seconds: cheap (a few hundred records) */
        int j = g_jobs, p = g_people;
        apply();
        if (g_jobs != j || g_people != p) logf_(2, "Speed / Dex limit %d: %d classes, %d characters raised so far", NEW_CAP, g_jobs, g_people);
    }
}

static void panel(const NxModUi* ui, void* user) {
    (void)user;
    char buf[160];
    snprintf(buf, sizeof buf, "Speed and Dex limit: %d (class modifiers still apply)", NEW_CAP);
    ui->text(buf);
    snprintf(buf, sizeof buf, "Raised: %d classes, %d of your characters (enemies keep 99)", g_shown_jobs, g_shown_people);
    ui->text_disabled(buf);
}

/* ---- entry --------------------------------------------------------------------------------------------------------------- */
typedef struct { uint32_t off; uint32_t words[4]; } Sig;
static const Sig kSigs[] = {
    {0x6df284, {0x3940002a, 0x8b0a0529, 0x79446529, 0xb40006c8}},   /* cap: character limit +0x232 */
    {0x6df294, {0x8b0a0508, 0x13003d29, 0x79c2990a, 0x79c26d08}},   /* ... min(class limit +0x14c, it) + modifier +0x136 */
    {0x6defa0, {0x79c46508, 0x79c3a96b, 0x79c3b14a, 0x0b0b0129}},   /* stat total: character limit */
    {0x6defb8, {0x8b13044a, 0x79c2994b, 0x79c26d4a, 0x6b08017f}},   /* ... class limit, modifier */
    {0x6c66a0, {0xf9401d08, 0x91421d08, 0x912f8109, 0x52800308}},   /* the force lists at +0x87be0 */
    {0x856700, {0x9122a108, 0xa9406d1a, 0x14000002, 0x9100235a}},   /* the class list at 0x22098a8 */
};

__declspec(dllexport) int nxmod_init(const NxModApi* api, const char* mod_dir) {
    (void)mod_dir;
    g_api = api;
    if (!api || api->version < 5 || api->size < offsetof(NxModApi, panel_visible)) {
        if (api && api->log) api->log(api, 0, "FEFW Stat Cap needs mod API version 5 (Obelisk Chamber 0.3.1 or newer)");
        return 1;
    }
    if (api->game_id && strcmp(api->game_id, "fefw")) { logf_(0, "not Fire Emblem: Fortune's Weave (%s)", api->game_id); return 1; }
    g_base = api->main_base;
    for (size_t i = 0; i < sizeof kSigs / sizeof *kSigs; i++) {
        uint64_t a = g_base + kSigs[i].off;
        if (!mapped(a, 16) || memcmp((const void*)(uintptr_t)a, kSigs[i].words, 16)) {
            logf_(0, "game code at 0x%x differs: this mod is for update 131072, not loaded", kSigs[i].off);
            return 1;
        }
    }
    api->on_frame(on_frame, NULL);
    api->add_panel("FEFW Stat Cap", panel, NULL);
    logf_(2, "FEFW Stat Cap " VERSION " ready: Speed and Dex limit %d", NEW_CAP);
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID r) { (void)h; (void)reason; (void)r; return TRUE; }
