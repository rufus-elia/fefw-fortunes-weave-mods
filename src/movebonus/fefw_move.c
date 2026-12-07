/* FEFW Move Bonus - Fire Emblem: Fortune's Weave (update 131072) on Obelisk Chamber (a code mod DLL, mod API v5).
 *
 * In a battle, press the hotkey (F7 unless fefw_move.ini says otherwise) with the map cursor on one of your units: that unit gets
 * +5 Move (also set in the ini) until the turn or phase changes. One unit at a time; pressing again on another unit moves it.
 *
 * How (see fefw-movebonus.md in the project):
 *   - Move is stat 10. With bonuses on (0x6dec50 flag 1, what the map's movement range and the AI use), the stat formula 0x6def30
 *     adds the unit's temporary bonus record unit+0x2cc+8*stat {s16 add, s16 add after the cap, f32 rate} (0x6df050..0x6df0a0).
 *     The game rebuilds that array from the unit's skills and items on every refresh (0x6c89a0 -> 0x902540, which resets each
 *     record to 0 / 0 / 1.0), so nothing there is permanent or saved: the mod adds 5 to Move's "after the cap" value
 *     (unit+0x31e) and adds it again whenever the game has rebuilt it. When the bonus ends it takes it off again.
 *   - The highlighted unit: map cursor [[main+0x220d190]+0x30] +8 x, +0xc y (s32); the map's unit grid [[main+0x220a340]+0x60]
 *     + 8 + x + y * 32 holds the unit's id; unit = units + (id - 1) * 0x8b0 (as 0x73a178 does). Only units of the army list.
 *   - The turn: the battle [main+0x220a338] +0x1a turn (u16), +0x18 phase (as the rewind log records them, 0x124a630).
 *     The bonus ends when either changes or the battle is gone.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nxrt/mod_api.h"
#include "names.h"                 /* the English names (the FEFW Editor's table, from Person.msbt) */

#define VERSION       "1.0"
#define OFF_CURSOR    0x220d190u   /* -> map::Cursor; +0x30 impl: +8 x, +0xc y */
#define OFF_GRID      0x220a340u   /* -> map; +0x60 the tile grid, 32 wide: byte +8 = the unit id on the tile */
#define OFF_BATTLE    0x220a338u   /* -> battle: +0x18 phase, +0x1a turn */
#define OFF_POOL      0x220a350u   /* -> unit manager; [+0x38] = units (0x8b0 each, id - 1) and +0x87be0 + force * 0x18 the lists */
#define FORCE_LISTS   0x87be0u
#define UNIT_SIZE     0x8b0
#define U_NEXT        0x1b0
#define U_MOVE_ADD    0x31e        /* s16: Move's bonus after the cap (record 10 of the bonus array at +0x2cc, +2) */
#define U_PERSON      0x188

static const NxModApi* g_api;
static uint64_t g_base;
static int g_vk = VK_F7, g_bonus = 5;
static char g_keyname[32] = "F7";
static int g_keydown;

/* the bonus in effect */
static uint64_t g_unit;               /* 0 none */
static int g_turn, g_phase;
static int16_t g_game, g_written;     /* the game's own value, and what the mod wrote (game + bonus) */
static volatile int g_shown_turn;     /* for the panel */
static char g_who[48], g_msg[160];
static SRWLOCK g_lock = SRWLOCK_INIT;

static int mapped(uint64_t a, uint64_t n) { return a && g_api->is_mapped(a, n); }
static uint64_t grd64(uint64_t a) { uint64_t v = 0; if (mapped(a, 8)) memcpy(&v, (const void*)(uintptr_t)a, 8); return v; }
static uint32_t grd32(uint64_t a) { uint32_t v = 0; if (mapped(a, 4)) memcpy(&v, (const void*)(uintptr_t)a, 4); return v; }
static uint16_t grd16(uint64_t a) { uint16_t v = 0; if (mapped(a, 2)) memcpy(&v, (const void*)(uintptr_t)a, 2); return v; }
static uint8_t grd8(uint64_t a) { return mapped(a, 1) ? *(volatile uint8_t*)(uintptr_t)a : 0; }

static void logf_(int level, const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (g_api && g_api->log) g_api->log(g_api, level, buf);
}
static void say(const char* fmt, ...) {
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    AcquireSRWLockExclusive(&g_lock);
    memcpy(g_msg, buf, sizeof buf);
    ReleaseSRWLockExclusive(&g_lock);
    logf_(2, "%s", buf);
}

/* ---- the ini: key = F7 (F1..F24, A..Z, 0..9, NUMPAD0..9, or a number such as 0x76), bonus = 5 ---------------------------------- */
static int parse_key(const char* s) {
    char k[32];
    size_t n = 0;
    while (*s == ' ' || *s == '\t') s++;
    for (; *s && *s != ' ' && *s != '\t' && *s != '\r' && *s != '\n' && *s != ';' && n + 1 < sizeof k; s++)
        k[n++] = (char)((*s >= 'a' && *s <= 'z') ? *s - 32 : *s);
    k[n] = 0;
    if (!n) return 0;
    if (k[0] == 'F' && n >= 2 && n <= 3) { int f = atoi(k + 1); if (f >= 1 && f <= 24) return VK_F1 + f - 1; }
    if (n == 1 && ((k[0] >= 'A' && k[0] <= 'Z') || (k[0] >= '0' && k[0] <= '9'))) return k[0];
    if (!strncmp(k, "NUMPAD", 6) && n == 7 && k[6] >= '0' && k[6] <= '9') return VK_NUMPAD0 + (k[6] - '0');
    if (!strcmp(k, "INSERT")) return VK_INSERT;
    if (!strcmp(k, "HOME")) return VK_HOME;
    if (!strcmp(k, "END")) return VK_END;
    if (!strcmp(k, "PAGEUP")) return VK_PRIOR;
    if (!strcmp(k, "PAGEDOWN")) return VK_NEXT;
    char* e = NULL;
    long v = strtol(k, &e, 0);
    return (e && !*e && v > 0 && v < 256) ? (int)v : 0;
}

static void load_ini(const char* mod_dir) {
    char path[1100];
    snprintf(path, sizeof path, "%s/fefw_move.ini", mod_dir ? mod_dir : ".");
    FILE* f = fopen(path, "r");
    if (!f) { logf_(2, "no fefw_move.ini: key F7, +5 Move"); return; }
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == ';' || *p == '#' || *p == '[') continue;
        char* eq = strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        char* v = eq + 1;
        for (char* q = eq - 1; q >= p && (*q == ' ' || *q == '\t'); q--) *q = 0;
        if (!_stricmp(p, "key")) {
            int vk = parse_key(v);
            if (vk) {
                g_vk = vk;
                size_t n = 0;
                while (*v == ' ' || *v == '\t') v++;
                for (; v[n] && v[n] != '\r' && v[n] != '\n' && v[n] != ' ' && v[n] != ';' && n + 1 < sizeof g_keyname; n++) g_keyname[n] = v[n];
                g_keyname[n] = 0;
            } else logf_(1, "fefw_move.ini: key \"%s\" not understood, keeping F7", v);
        } else if (!_stricmp(p, "bonus")) {
            int b = atoi(v);
            if (b >= 1 && b <= 20) g_bonus = b; else logf_(1, "fefw_move.ini: bonus must be 1..20, keeping 5");
        }
    }
    fclose(f);
}

/* ---- the game ---------------------------------------------------------------------------------------------------------- */
static uint64_t battle(void) { return grd64(g_base + OFF_BATTLE); }

/* the army unit under the map cursor, 0 none */
static uint64_t cursor_unit(void) {
    uint64_t cur = grd64(g_base + OFF_CURSOR), impl = cur ? grd64(cur + 0x30) : 0;
    uint64_t map = grd64(g_base + OFF_GRID), grid = map ? grd64(map + 0x60) : 0;
    uint64_t pool = grd64(g_base + OFF_POOL), mgr = pool ? grd64(pool + 0x38) : 0;
    if (!impl || !grid || !mgr || !mapped(impl + 8, 8)) return 0;
    int32_t x = (int32_t)grd32(impl + 8), y = (int32_t)grd32(impl + 0xc);
    uint32_t idx = (uint32_t)(x + y * 32);
    if (idx >= 0x400) idx = 0;                   /* as the game does (0x73a19c) */
    uint8_t id = grd8(grid + idx + 8);
    if (!id || id > 0xfa) return 0;
    uint64_t u = mgr + (uint64_t)(id - 1) * UNIT_SIZE;
    uint64_t v = grd64(mgr + FORCE_LISTS);       /* must be in the army list */
    for (int guard = 0; v && guard < 1024; guard++) {
        if (v == u) return mapped(u, UNIT_SIZE) && grd64(u + U_PERSON) ? u : 0;
        v = grd64(v + U_NEXT);
    }
    return 0;
}

static void name_of(uint64_t u, char* out, size_t n) {
    uint64_t p = grd64(u + U_PERSON), s = p ? grd64(p + 0x20) : 0;   /* MPID_ */
    char id[96];
    size_t i = 0;
    for (; s && i + 1 < sizeof id && mapped(s + i, 1); i++) { id[i] = *(volatile char*)(uintptr_t)(s + i); if (!id[i]) break; }
    id[i < sizeof id ? i : sizeof id - 1] = 0;
    int lo = 0, hi = (int)(sizeof kPersonNames / sizeof *kPersonNames) - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2, c = strcmp(id, kPersonNames[mid].id);
        if (!c) { snprintf(out, n, "%s", kPersonNames[mid].name); return; }
        if (c < 0) hi = mid - 1; else lo = mid + 1;
    }
    snprintf(out, n, "%s", !strncmp(id, "MPID_", 5) ? id + 5 : "the unit");
}

static int16_t* move_add(uint64_t u) { return (int16_t*)(uintptr_t)(u + U_MOVE_ADD); }

static void end_bonus(const char* why) {
    if (!g_unit) return;
    if (mapped(g_unit + U_MOVE_ADD, 2) && *move_add(g_unit) == g_written) *move_add(g_unit) = g_game;   /* the game's own value back */
    say("Move +%d for %s ended (%s)", g_bonus, g_who, why);
    g_unit = 0;
}

static void on_frame(Ctx* c, void* user) {
    (void)c; (void)user;
    uint64_t b = battle();
    int in_battle = b && mapped(b + 0x18, 4);
    int turn = in_battle ? grd16(b + 0x1a) : -1, phase = in_battle ? grd8(b + 0x18) : -1;
    g_shown_turn = turn;
    if (g_unit) {
        if (!in_battle) end_bonus("the battle is over");
        else if (turn != g_turn || phase != g_phase) end_bonus("next phase");
        else if (!mapped(g_unit + U_MOVE_ADD, 2)) g_unit = 0;
        else {
            int16_t now = *move_add(g_unit);
            if (now != g_written) {              /* the game rebuilt the unit's bonuses: add it again */
                g_game = now;
                g_written = (int16_t)(now + g_bonus);
                *move_add(g_unit) = g_written;
            }
        }
    }
    /* the hotkey: only while the game's window has the keyboard */
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    int ours = fg && (GetWindowThreadProcessId(fg, &pid), pid == GetCurrentProcessId());
    int down = ours && (GetAsyncKeyState(g_vk) & 0x8000) != 0;
    int press = down && !g_keydown;
    g_keydown = down;
    if (!press) return;
    if (!in_battle) { say("Move +%d: not in a battle", g_bonus); return; }
    uint64_t u = cursor_unit();
    if (!u) { say("Move +%d: put the cursor on one of your units", g_bonus); return; }
    if (u == g_unit) { say("Move +%d: %s already has it this turn", g_bonus, g_who); return; }
    if (g_unit) end_bonus("given to another unit");
    g_unit = u;
    g_turn = turn;
    g_phase = phase;
    name_of(u, g_who, sizeof g_who);
    g_game = *move_add(u);
    g_written = (int16_t)(g_game + g_bonus);
    *move_add(u) = g_written;
    say("Move +%d for %s this turn (move the cursor off and back, or select the unit, to see the new range)", g_bonus, g_who);
}

static void panel(const NxModUi* ui, void* user) {
    (void)user;
    char buf[200], msg[160];
    AcquireSRWLockShared(&g_lock);
    memcpy(msg, g_msg, sizeof msg);
    ReleaseSRWLockShared(&g_lock);
    snprintf(buf, sizeof buf, "Press %s with the cursor on one of your units: +%d Move until the next phase (fefw_move.ini)", g_keyname, g_bonus);
    ui->text(buf);
    if (g_unit) { snprintf(buf, sizeof buf, "Now: %s has +%d Move (turn %d)", g_who, g_bonus, g_turn); ui->text(buf); }
    if (msg[0]) ui->text_disabled(msg);
}

/* ---- entry --------------------------------------------------------------------------------------------------------------- */
typedef struct { uint32_t off; uint32_t words[4]; } Sig;
static const Sig kSigs[] = {
    {0x73a18c, {0x29412109, 0xf9476d4a, 0xf940014a, 0x0b081528}},   /* cursor x, y (+8, +0xc); grid index x + y * 32 */
    {0x73a19c, {0x7110011f, 0x1a9f3108, 0xf940314a, 0x8b080148}},   /* ... below 0x400, the grid at +0x60 */
    {0x73a1c4, {0xf9401d29, 0x9baa2518, 0xd122c314, 0xfa409a84}},   /* ... unit = units + (id - 1) * 0x8b0 */
    {0x733d88, {0xd000d6c8, 0x91064108, 0xf9400109, 0xeb13013f}},   /* the cursor singleton at 0x220d190 */
    {0x6df00c, {0x910b3118, 0x52800028, 0x1ac92108, 0x721f051f}},   /* stat: the bonus record at +0x2cc + 8 * stat */
    {0x6df09c, {0x79c00709, 0x0b090114, 0x39400028, 0x34000088}},   /* ... its "after the cap" value (+2) */
    {0x902558, {0xd2e7f008, 0xa9002008, 0xa9012008, 0xa9022008}},   /* the game rebuilds the records: 0 / 0 / 1.0 */
    {0x124a630, {0x79403509, 0x79002009, 0x39406108, 0x17ffffa4}},  /* turn +0x1a, phase +0x18 */
    {0x6c66a0, {0xf9401d08, 0x91421d08, 0x912f8109, 0x52800308}},   /* the force lists at +0x87be0 */
};

__declspec(dllexport) int nxmod_init(const NxModApi* api, const char* mod_dir) {
    g_api = api;
    if (!api || api->version < 5 || api->size < offsetof(NxModApi, panel_visible)) {
        if (api && api->log) api->log(api, 0, "FEFW Move Bonus needs mod API version 5 (Obelisk Chamber 0.3.1 or newer)");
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
    load_ini(mod_dir);
    api->on_frame(on_frame, NULL);
    api->add_panel("FEFW Move Bonus", panel, NULL);
    logf_(2, "FEFW Move Bonus " VERSION " ready: %s gives +%d Move", g_keyname, g_bonus);
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID r) { (void)h; (void)reason; (void)r; return TRUE; }
