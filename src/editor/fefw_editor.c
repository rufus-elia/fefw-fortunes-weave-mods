/* FEFW Editor - an in-game editor for Fire Emblem: Fortune's Weave (update 131072) on Obelisk Chamber (a code mod DLL, mod API v5).
 *
 * A section in the overlay's Mods window (F8) and the menu's Mods tab:
 *   - Gold: add, subtract, max, or set an exact amount (the game's own limit is 0..9,999,999).
 *   - Every unit of your army: give unit EXP or whole levels (real level-ups: the game's own stat roll runs once per level, so
 *     growth mods such as +3 stats apply), class EXP, and EXP for each of the 13 skill tracks (weapon ranks, riding, ...).
 *   - Free time (1.5): the in-game clock, the free time deadline and the time left; rewind the clock (1 hour, one time of day,
 *     1 day) through the game's own set-time function.
 *   - Web editor (2.0): the same, as a page in a browser on this PC (http://127.0.0.1:8787, see web_server.inc).
 *   - Inventory (1.1): give any item to a unit, repair, remove or send a unit's item to the convoy; add items to the convoy and
 *     take them out. Through the game's own inventory and convoy functions (see "inventory" below).
 *   - Abilities (2.1): the abilities and combat arts a unit has learned, equip / unequip them with the functions the game's own skill
 *     menu calls (its slot limits apply: 5 abilities, 3 combat arts + extra-slot effects). The game works the learned list out from
 *     level, ranks, class and mastered classes, so the EXP buttons change it; like the game after a battle, the editor then equips
 *     what is new while slots are free.
 *   - Class (2.1): change a unit's class through the game's own class change (0x96be30, as ProcClassChangeSeq::Execute), only to a
 *     class the game's class change menu would let it choose (qualified, allowed for the character), never during a battle.
 *   - Stats (2.4): set a unit's 9 stats directly, up to the game's own cap for each (with FEFW Stat Cap: Speed and Dex 200),
 *     by changing what its level ups added (unit+0x1d4), the field the game's level-up writes.
 *   - Mounts (2.3): give a unit in a mounted class another of the army's mounts, or a new animal of the kind its class rides,
 *     through the game's own ride pool (the Stable's storage, which exists on every route; see fefw-mounts.md).
 *   - Qualify (2.2): what passing a class trial does, without the trial: the game's own trial-pass step (0x96be30 mode 0). The
 *     Divine classes and Dancer use up their one unique item as the trial does, which keeps the game's one-unit-per-class rule.
 *   - Supports (2.5): a unit's support partners among the listed units, with their support level and points; add points through
 *     the game's own function every support gain uses (0x8ec500, GameReliance::Impl::Data), so its limits apply (see emu_support.py).
 *   - Pictures (2.6): the web page shows the game's own faces and item, class, skill and mount icons, read from the game's files
 *     as it loads them and never written anywhere (art.inc). Faces come from the game's own face lookup (0x7ee520), so story
 *     variants match; item icons follow the game's item icon function (0x6f2ab0, checked in emu_art.py).
 *
 * Every change goes through the game's own function for applying battle EXP (0x8cd5a0), which clamps each value, works out the new
 * level and ranks, and leaves class EXP alone while the unit is in a temporary class, exactly as after a battle. Nothing is
 * written to the save until the game saves.
 *
 * Threads: the panel is drawn on the present thread, which must not call the game. It only reads a snapshot and queues commands;
 * the snapshot is built and the commands run in on_frame, on the game's main thread at its frame boundary.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nxrt/mod_api.h"
#include "names.h"

#define VERSION "2.6.1"

/* ---- game addresses (main-relative, update 131072, build DB93B012...) ------------------------------------------------------- */
#define OFF_GAME      0x220ab10u   /* -> game state; +0x48 gold (s32, 0..9,999,999) */
#define OFF_POOL      0x220a350u   /* -> unit manager; [+0x38] + 0x87be0 + force * 0x18 = the force's unit list (head, tail, id) */
#define OFF_LVTAB     0x2219a18u   /* std::vector<u32>: total EXP needed for level i + 1 */
#define OFF_RKTAB     0x2219a58u   /* std::vector<u32>: track EXP needed for rank i + 1 */
#define FN_APPLY      0x8cd5a0u    /* apply an EXP record (unit, unit EXP, class EXP, -, 13 track amounts) */
#define FN_LVROLL     0x6e2680u    /* one level-up's stat roll: (unit, level) */
#define GOLD_MAX      9999999

/* inventory (1.1) */
#define OFF_ITEMFILE  0x22099f8u   /* -> ItemFile; +0x40 / +0x48 = ItemData* table (by item index) */
#define OFF_CONVOY    0x2231830u   /* -> Transporter; +8 -> Impl: +8 entries (12 bytes), +0x48 capacity, +0x54 space used */
#define OFF_CONVOY_SEL 0x21a7728u  /* s32: the convoy entry the convoy menu works on (0x1026530 removes one of it) */
#define FN_UNIT_ADD   0x715100u    /* (slots, &slot out, &item, 0): first free slot of 0..5, spells 6..29; 1 = stored */
#define FN_UNIT_PACK  0x7157a0u    /* (slots, first, count): packs and sorts a slot range */
#define FN_UNIT_GOT   0x122efe0u   /* (unit, slot, 1): what the game does with a new item (equips it when it can) */
#define FN_CONVOY_ADD 0x8fd1e0u    /* (this {-, u8* result}, entry {u16, u16 count, item}): adds count to the convoy */
#define FN_CONVOY_DEL 0x1026530u   /* (): one less of convoy entry [OFF_CONVOY_SEL] */
#define FN_REFRESH1   0x6c6cc0u    /* the game's refresh after an item leaves a unit (0x6d4a08..0x6d4a40) */
#define FN_REFRESH2   0x6c8880u
#define FN_REFRESH3   0x6c89a0u
#define FN_REFRESH4   0x81f860u
#define U_ITEMS       0x33c        /* UnitItem[30]: 0..5 items, 6..29 spells. UnitItem: u16 item, u8 uses spent, u8 flags (bit 0 equipped), u32 (low 4 bits: uses multiplier) */
#define U_FLAGS1A0    0x1a0
#define N_SLOTS       30
#define MAX_ITEMS     4096
#define MAX_CONVOY    2048
/* free time (1.5) */
#define OFF_CLOCK     0x222e310u   /* -> clock: +8 now, +0x14 deadline (s16 year, month, day, hour, minute, second; year 0 = none) */
#define FN_SET_TIME   0x870760u    /* (clock, &date): sets the current time, clamps it below the deadline, updates the time of day */
#define STACK_MASK    0xffbfffffffa39fffull   /* 0x8a25c0: (1 << use) | (1 << (40 + kind)) outside this mask = stacks up to 999 */
#define FORCE_LISTS   0x87be0u
#define N_TRACKS      13
#define MAX_UNITS     160

/* unit fields */
/* abilities and classes (2.1) */
#define OFF_SKILLFILE 0x22099f0u   /* -> SkillFile; +0x40 / +0x48 = SkillData* by index; SkillData +0x20 MSID, +0x68 kind (1 ability, 2 art) */
#define OFF_JOBLIST   0x22098a8u   /* std::vector<JobData*>: every class (0x856700) */
#define FN_ART_ON     0x6ce040u    /* (unit, &entry, flag): equip a combat art (kind 2) into +0x490, at most 3 + extra-slot effects */
#define FN_ART_OFF    0x6ce2a0u    /* (unit, &entry): take it off */
#define FN_ABIL_ON    0x6ce4a0u    /* (unit, &entry, flag): equip an ability (kind 1) into +0x4f0, at most 5 */
#define FN_ABIL_OFF   0x6ce760u    /* (unit, &entry) */
#define FN_SKILLS     0x6c60f0u    /* (unit): works the learned list out again (+0x430), drops equipped skills no longer learned */
#define FN_SKILL_CNT  0x855620u    /* (set, &u64 effect mask): how many of the set's skills have the effect (0x20: an extra art slot) */
#define FN_SKILL_COND 0x6fef80u    /* (SkillData*, unit+0x730): the skill's own conditions hold (the battle's learn step checks it) */
#define FN_CLASS_SET  0x96be30u    /* (1, unit, JobData*): the game's class change */
#define FN_CLASS_OK   0x16e7e40u   /* ClassChangeJobMenuItem (item +0x58 unit, +0x60 job): may the class change menu choose it */
/* 2.2 qualify: what the game does when a class trial is passed (ProcClassTrialSeq 0x8bff00), without the trial itself */
#define FN_ITEM_USE   0x6df990u    /* (unit, slot): the trial uses up its item from the unit (slot cleared, packed, refreshed) */
#define FN_TIER_OPEN  0x96c600u    /* (): the highest class tier the story has opened (story variables 0x19..0x1d: 1..5) */
#define FN_HAS_SKILL  0x8534f0u    /* (set, &entry): the set holds the skill */
#define OFF_SID_GUEST 0x22197a0u   /* u32: SID_ゲスト's entry (0x96c8c8 reads it): guests give no trial item back when they leave */
#define J_TIER        0x31         /* JobData: tier 1 Beginner .. 5 Divine */
#define J_SEX         0x32         /* 0 any */
#define J_ITEM        0x1e0        /* ItemData*: the trial's item (a license; one unique item for each Divine class and Dancer) */
#define J_BARRED_N    0x1e8        /* u16: characters barred from the class, */
#define J_BARRED      0x1f0        /* ... 16-byte elements, PersonData* at +8 */
#define J_FAIL        0x1f8        /* s8: 0 = no class change into it; < 0 = no item needed (everyone holds it) */
#define J_RETURN      0x1f9        /* u8 返還試験: the item comes back when the qualification is returned or the unit leaves */
#define P_SEX         0x1b9        /* PersonData: 1 / 2, 3 = the unit's own (+0x858) */
#define P_FLAGS31     0x31         /* bit 1: may change class */
#define U_SEX         0x858
#define U_STATBONUS   0x1d4        /* s16[9]: what the trial pass raises to the class minimums (0x96c1d0) */
/* 2.4 stats: stat = base (person +0x1c2 or class +0x120) + class modifier + unit+0x1d4 (level ups, -255..255) + difficulty bonus,
 * held at the cap (0x6def30); the level-up adds to +0x1d4 (0x6ea170) and tops up HP (0x6e2770) */
#define FN_STAT       0x6dec50u    /* (unit, &u8 stat, flag): the stat (flag 0 without, 1 with equipment / skill bonuses) */
#define FN_STAT_CAP   0x6df260u    /* (unit, &u8 stat): its cap */
#define OFF_STATMAP   0x1fce4b8u   /* u8* [4] by unit+0x324: stat -> field (swaps Str/Mag, Def/Res) */
#define U_STATMODE    0x324
#define U_HP          0x1ec        /* s16: current HP */
#define U_HP2         0x1ee
#define N_STATS       9
#define CS_QUALIFIED  0x400        /* class EXP slot: qualified */
#define CS_RETURNED   0x800        /* ... the qualification was given back (item returned) */
/* 2.3 mounts (checked by emu_mounts.py) */
#define OFF_RIDEFILE  0x22099e8u   /* -> RideFile; +0x40 = RideData* by index: +0x10 index, +0x20 kind (1 horse, 2 Ornius, 3 pegasus,
                                      4 Bau, 5 elephant), +0x28 name, +0x6c unique (Rocinan, Bucephalus), +0x6d grows (0: class defaults) */
#define OFF_RIDEPOOL  0x22343f8u   /* -> RidePool; +8 impl: +0x78 records (UnitRide, 64 bytes), +0x90 count (200 at most) */
#define FN_RIDE_NEW   0x93caa0u    /* (&UnitRide, RideData*): a fresh animal (+0 RideData index, +1 random byte, empty map / name) */
#define FN_RIDE_SET   0x6d4650u    /* (unit, &UnitRide): the unit rides it (unit+0x758), refreshed */
#define FN_RIDE_SYNC  0x9480e0u    /* (pool, unit): an army unit's ride not in the pool is added and equipped */
#define FN_RIDE_EQUIP 0x948c60u    /* (pool, unit, record): the equip menu's call; the unit's previous one goes back to the pool */
#define FN_RIDE_OFF   0x948fe0u    /* (pool, unit): back to the pool, unit left with none */
#define U_RIDE        0x758        /* UnitRide: +0 RideData index */
#define U_ID          0x828        /* u8: the unit's id (a record's owner, record +3) */
#define J_DEPLOY      0x60         /* JobData: 2 = rides an animal */
#define J_VEHICLE     0x70         /* RideData*: the class's default ride (its kind = the kind the class rides) */
#define RIDE_MAX      200
/* 2.5 supports (checked by emu_support.py): [[main+0x220ab10]+0x80] = GameReliance's impl: +8 / +0x10 a vector of pairs (0x38 each,
 * one for every two characters): +0xa affinity (0 = no support between them), +0xb level, +0xc points (u16), +0x18 / +0x20 the two
 * characters' reliance records. A character's record: [[[PersonData+0x18]+0x6f8]+0x110] (as 0x8d2dd0 finds it). */
#define G_RELIANCE    0x80
#define OFF_SUPTAB    0x2219a78u   /* std::vector<u32>: the points each support level starts at (0, 400, 1400, 2400, 3200) */
#define FN_SUP_ADD    0x8ec500u    /* (pair, amount, 0): adds points as given (1: times the affinity rate); returns the change. Gains stop
                                      at the last level when both characters pass 0x1234e30, else just below the next level */
#define FN_SUP_CHAR   0x8d0000u    /* (record): the character the check reads */
#define FN_SUP_CHECK  0x1234e30u   /* (&character): may their supports rise past the current level */
#define OFF_SUP_VT    0x1fe86d8u   /* the pair's vtable slot +0x10 (0x8ec500) */
/* 2.6: pictures */
#define FN_FACE_FULL  0x7ee8e0u    /* (lookup, unit, key): the face lookup a unit menu runs first (the unit's own conditions) */
#define FN_FACE       0x7ee520u    /* (unit): its fallback, by gender only (a generic face); both give a face record, +8 = "FID_..." */
#define FN_FACE_HIDE  0x1959720u   /* (lookup): the face is hidden ("フェイス非表示") */
#define FN_LOOKUP_DTOR 0x7d56c0u   /* (lookup): frees what the lookup made */
#define OFF_FACE_KEY  0x216af80u   /* the key a unit menu's face lookup passes */
#define FN_REMAINS    FN_HAS_SKILL /* 0x8534f0 (&[item+0x18]+8, &key): the item's skill set holds the key skill: "remains" ("_遺骸") icons */
#define OFF_ICON_KEY  0x216b370u   /* -> an object whose +0x1c0 (low 12 bits) is the key that mark is read with */
#define D_ID          0x08         /* PersonData / JobData / SkillData: the "PID_" / "JID_" / "SID_" string */
#define P_GENDER      0x1b9        /* PersonData: 1 male, 2 female, 3 the avatar (then unit +0x858) */
#define U_SEX         0x858
#define I_ICON        0x1c0        /* ItemData: its own icon name (else one from kind / use) */
#define I_MARKS       0x18
#define I_FOOD        0x5e
#define I_RARITY      0x60
#define ART_NAME      64
#define SUP_PAIR      0x38
#define SUP_PAIRS_MAX 200000
#define MAX_SUP       64           /* partners shown per unit */
#define MAX_SUP_LV    8
#define MAX_RIDES     64
#define U_FLAGS14     0x14         /* u16; bit 0 set by the skill menu and the class change after a change */
#define U_LEARNED     0x450        /* std::vector<u32> (+0x430 set): learned skills (low 12 bits = skill index) */
#define U_ARTS        0x4b0        /* +0x490 set: equipped combat arts */
#define U_ABILS       0x510        /* +0x4f0 set: equipped abilities */
#define U_ACTIVE      0x6d0        /* the set of skills in effect */
#define U_SKILLCOND   0x730
#define MAX_SKILLS    4096
#define MAX_LEARNED   96
#define MAX_EQUIP     12
#define ABIL_SLOTS    5
#define ART_SLOTS     3
#define MAX_CLASSES   256
#define U_PERSON      0x188
#define U_JOB         0x190
#define U_TEMPJOB     0x198
#define U_NEXT        0x1b0
#define U_FORCE       0x1b8
#define U_LEVEL       0x1f2
#define U_EXP         0x1f8
#define U_TRACK_EXP   0x202        /* u16[13] */
#define U_TRACK_RANK  0x21c        /* u8[13] */
#define U_CLASSEXP    0x230        /* std::vector<u16>: low 10 bits = EXP, per class index */
/* PersonData / JobData */
#define D_NAME        0x20         /* MPID_ / MJID_ string */
#define J_INDEX       0x10
#define J_CLASSEXP    0x19c

static const char* const kTrackNames[N_TRACKS] = {"Sword", "Lance", "Axe", "Bow", "Brawl", "Black magic", "White magic", "Special",
                                                  "Infantry", "Riding", "Armor", "Flying", "Command"};
static const uint8_t kForces[] = {0, 4, 5, 6, 7};   /* the player's lists */
static const uint8_t kFoes[] = {1, 2};              /* the enemy lists: units there = a battle map is loaded */

static const NxModApi* g_api;
static uint64_t g_base;
static volatile uint64_t g_web_seen; /* when the web page last asked for the state (now_ms) */
static uint64_t now_ms(void);

/* ---- guest memory ---------------------------------------------------------------------------------------------------------- */
static int mapped(uint64_t a, uint64_t n) { return a && g_api->is_mapped(a, n); }
/* unit items sit at 4-byte alignment (unit+0x33c): read and write through memcpy */
static uint64_t grd64(uint64_t a) { uint64_t v = 0; if (mapped(a, 8)) memcpy(&v, (const void*)(uintptr_t)a, 8); return v; }
static uint32_t grd32(uint64_t a) { uint32_t v = 0; if (mapped(a, 4)) memcpy(&v, (const void*)(uintptr_t)a, 4); return v; }
static uint16_t grd16(uint64_t a) { uint16_t v = 0; if (mapped(a, 2)) memcpy(&v, (const void*)(uintptr_t)a, 2); return v; }
static void gwr64(uint64_t a, uint64_t v) { if (mapped(a, 8)) memcpy((void*)(uintptr_t)a, &v, 8); }
static uint8_t grd8(uint64_t a) { return mapped(a, 1) ? *(volatile uint8_t*)a : 0; }

static void logf_(int level, const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (g_api && g_api->log) g_api->log(g_api, level, buf);
}

/* ---- names ----------------------------------------------------------------------------------------------------------------- */
static const char* lookup(const NameRow* t, int n, const char* id) {
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2, c = strcmp(id, t[mid].id);
        if (!c) return t[mid].name;
        if (c < 0) hi = mid - 1; else lo = mid + 1;
    }
    return NULL;
}

/* the English name of a PersonData (person 1) / JobData (0) / ItemData (2) / SkillData (3), or its ID without the prefix when that is
 * plain ASCII, or "?" */
static void data_name(uint64_t data, int person, char* out, size_t n) {
    char id[96];
    uint64_t s = grd64(data + D_NAME);
    size_t i = 0;
    for (; s && i + 1 < sizeof id && mapped(s + i, 1); i++) {
        id[i] = *(volatile char*)(s + i);
        if (!id[i]) break;
    }
    id[i < sizeof id ? i : sizeof id - 1] = 0;
    const char* en = person == 1 ? lookup(kPersonNames, sizeof kPersonNames / sizeof *kPersonNames, id)
                   : person == 2 ? lookup(kItemNames, sizeof kItemNames / sizeof *kItemNames, id)
                   : person == 3 ? lookup(kSkillNames, sizeof kSkillNames / sizeof *kSkillNames, id)
                                 : lookup(kJobNames, sizeof kJobNames / sizeof *kJobNames, id);
    if (en) { snprintf(out, n, "%s", en); return; }
    const char* p = id;
    if (!strncmp(p, "MPID_", 5) || !strncmp(p, "MJID_", 5) || !strncmp(p, "MIID_", 5) || !strncmp(p, "MSID_", 5)) p += 5;
    int ascii = *p != 0;
    for (const char* q = p; *q; q++) if ((unsigned char)*q >= 0x80) ascii = 0;
    snprintf(out, n, "%s", ascii ? p : "?");
}

/* a guest C string, cut to n - 1 bytes (empty when the pointer is 0 or not mapped) */
static void cstr(uint64_t s, char* out, size_t n) {
    size_t i = 0;
    for (; s && i + 1 < n && mapped(s + i, 1); i++) {
        out[i] = *(volatile char*)(s + i);
        if (!out[i]) break;
    }
    out[i < n ? i : n - 1] = 0;
}

/* ---- the snapshot the panel draws (built on the main thread) --------------------------------------------------------------- */
/* 2.5: one support of a unit with another listed unit */
typedef struct { uint32_t pair; uint16_t points; uint8_t partner, level, held; } SupView;

typedef struct {
    uint64_t unit;
    uint8_t force;
    char name[48], job[48], cjob[48];
    int level, max_level;
    uint32_t exp, exp_next;          /* exp_next 0: max level */
    int cexp_state;                  /* 0 none, 1 ok, 2 temporary class (class EXP is not given) */
    int cexp, cexp_max;
    uint16_t texp[N_TRACKS];
    uint8_t trank[N_TRACKS];
    uint32_t tnext[N_TRACKS];        /* 0: max rank */
    uint64_t slots[N_SLOTS];         /* the unit's UnitItems */
    uint16_t learned[MAX_LEARNED];   /* skill indexes (2.1) */
    uint16_t arts[MAX_EQUIP], abils[MAX_EQUIP];
    uint8_t nlearned, narts, nabils, art_slots;
    uint8_t temp_class;              /* in a temporary class: no class change */
    int16_t stat[N_STATS], cap[N_STATS];   /* 2.4: the stats without bonuses, their caps (0: unknown) */
    uint8_t uid, ride, ride_kind;    /* 2.3: the unit's id, the RideData index it rides, the kind its class rides (0: not mounted) */
    uint8_t nsup, sup_more;          /* 2.5: its supports with listed units (partner = index in the snapshot), how many did not fit */
    uint64_t sup_rec;                /* its reliance record (0: none) */
    SupView sup[MAX_SUP];
    char face[ART_NAME], jid[ART_NAME];   /* 2.6: the face the game shows ("FID_..."), the class ID ("JID_...") */
    uint8_t gender;                  /* 2.6: as the class icon code reads it: 1 male, 2 female, 0 (temporary class) none */
} UnitView;

typedef struct { int entry; uint16_t count; uint64_t item; } ConvoyView;

/* ---- the in-game calendar (as 0x7103a0 normalises it: Gregorian months, leap years counted on year + 4502) ------------------ */
typedef struct { int16_t y, mo, d, h, mi, s; } GDate;
_Static_assert(sizeof(GDate) == 12, "date size");

static int g_leap(int y) { int z = y + 4502; return (z % 4 == 0) && (z % 100 != 0 || z % 400 == 0); }
static int g_mdays(int y, int m) {
    static const int d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return m == 2 && g_leap(y) ? 29 : d[(m - 1) % 12];
}
#define G_BASE_YEAR 1000
/* seconds since 1 Jan of G_BASE_YEAR (dates before it count as 0); -1 for an unset or broken date */
static int64_t g_secs(GDate t) {
    if (t.y < G_BASE_YEAR || t.y > 9999 || t.mo < 1 || t.mo > 12 || t.d < 1 || t.d > 31) return -1;
    int64_t days = 0;
    for (int y = G_BASE_YEAR; y < t.y; y++) days += g_leap(y) ? 366 : 365;
    for (int m = 1; m < t.mo; m++) days += g_mdays(t.y, m);
    days += t.d - 1;
    return ((days * 24 + t.h) * 60 + t.mi) * 60 + t.s;
}
static GDate g_from_secs(int64_t v) {
    GDate t = {G_BASE_YEAR, 1, 1, 0, 0, 0};
    if (v < 0) v = 0;
    int64_t days = v / 86400, rest = v % 86400;
    while (days >= (g_leap(t.y) ? 366 : 365)) { days -= g_leap(t.y) ? 366 : 365; t.y++; }
    while (days >= g_mdays(t.y, t.mo)) { days -= g_mdays(t.y, t.mo); t.mo++; }
    t.d = (int16_t)(days + 1);
    t.h = (int16_t)(rest / 3600);
    t.mi = (int16_t)(rest / 60 % 60);
    t.s = (int16_t)(rest % 60);
    return t;
}

typedef struct {
    int loaded;                      /* the unit lists exist */
    int gold_ok, gold;
    uint32_t track_max;
    int n;
    UnitView u[MAX_UNITS];
    int clock_ok, has_deadline, floor_ok;
    GDate now, deadline, floor;      /* floor: the earliest time seen in this free time (the rewind limit) */
    int convoy_ok, convoy_cap, convoy_used, convoy_n;
    ConvoyView convoy[MAX_CONVOY];
    int battle;                      /* units in the enemy lists: a battle map is loaded (2.1) */
    int pool_ok, pool_n;             /* 2.3: the ride pool: its records (RideData index, owner id; 0 = free) */
    uint8_t pool_ride[RIDE_MAX], pool_owner[RIDE_MAX];
    int sup_ok, sup_nth;             /* 2.5: the support pairs were read; the level thresholds */
    uint32_t sup_th[MAX_SUP_LV];
} Snapshot;

static SRWLOCK g_lock = SRWLOCK_INIT;
static Snapshot g_view;              /* under g_lock */
static Snapshot g_build;             /* main thread only */
static Snapshot g_draw;              /* panel thread only */

typedef struct { uint32_t n; uint64_t p; } U32Vec;
static U32Vec vec32(uint64_t at) {
    U32Vec v = {0, 0};
    uint64_t b = grd64(at), e = grd64(at + 8);
    if (b && e > b && e - b < 4096 && mapped(b, e - b)) { v.p = b; v.n = (uint32_t)((e - b) / 4); }
    return v;
}
static uint32_t vat(U32Vec v, uint32_t i) { return i < v.n ? grd32(v.p + 4ull * i) : 0; }

/* the first rank threshold above x (the EXP the next rank needs), 0 when x is at the last rank's */
static uint32_t next_threshold(U32Vec rk, uint32_t n, uint32_t x) {
    for (uint32_t i = 0; i < n; i++) {
        uint32_t t = vat(rk, i);
        if (t > x) return t;
    }
    return 0;
}

/* the class whose EXP the game's apply function grows (it mirrors 0x8cd820..0x8cd85c), 0 when there is none */
static uint64_t classexp_job(uint64_t u, uint32_t* index_out) {
    uint64_t j = grd64(u + U_JOB);
    if (!j) return 0;
    uint64_t a = grd64(grd64(j + 0x18) + 0x450);
    if (!a) return 0;
    uint64_t k = grd64(grd64(a + 0x18) + 0x450);
    if (!k) return 0;
    uint64_t b = grd64(u + U_CLASSEXP), e = grd64(u + U_CLASSEXP + 8);
    uint32_t idx = grd16(k + J_INDEX);
    if (!b || e < b || idx >= (e - b) / 2) return 0;
    if (index_out) *index_out = idx;
    return k;
}

/* every unit of the player's lists, in list order (army first); n = count */
static int walk_units(uint64_t* out, uint8_t* force, int cap) {
    uint64_t pool = grd64(g_base + OFF_POOL);
    uint64_t mgr = pool ? grd64(pool + 0x38) : 0;
    if (!mgr) return -1;
    int n = 0;
    for (size_t f = 0; f < sizeof kForces; f++) {
        uint64_t list = mgr + FORCE_LISTS + kForces[f] * 0x18ull;
        if (!mapped(list, 0x18)) return -1;
        uint64_t u = grd64(list);
        for (int guard = 0; u && guard < 1024 && n < cap; guard++) {
            if (!mapped(u, 0x760)) break;
            int dup = 0;
            for (int i = 0; i < n; i++) if (out[i] == u) dup = 1;
            if (dup) break;
            out[n] = u;
            force[n] = kForces[f];
            n++;
            u = grd64(u + U_NEXT);
        }
    }
    return n;
}

/* ---- inventory: the item table (built once on the main thread, read-only afterwards) ------------------------------------------ */
typedef struct { char name[44]; uint8_t kind, use, dur, stack, named; } ItemInfo;
static char g_item_icon[MAX_ITEMS][ART_NAME];   /* 2.6: the item's icon name (under g_lock) */
static unsigned g_icons_seq;        /* 2.6: changes when the icon names were worked out again */
static ItemInfo g_items[MAX_ITEMS];
static int g_nitems;                 /* 0 until built; set under g_lock */
static int g_inv_ok;                 /* the inventory functions matched this build (nxmod_init) */
static int g_time_ok;                /* the clock code matched this build (nxmod_init) */
enum { CAT_WEAPON, CAT_MAGIC, CAT_EQUIP, CAT_GIFT, CAT_ITEM, CAT_OTHER, N_CATS };
static const char* const kCatNames[N_CATS] = {"Weapons", "Magic", "Equipment", "Gifts", "Items", "Other"};
static uint16_t g_cat[N_CATS][MAX_ITEMS];
static int g_ncat[N_CATS];

static int is_stack(uint8_t kind, uint8_t use) {
    if (kind > 20 || use > 39) return 0;
    return !(((1ull << use) | (1ull << (40 + kind))) & STACK_MASK);
}

static void build_items(void) {
    uint64_t f = grd64(g_base + OFF_ITEMFILE);
    uint64_t b = f ? grd64(f + 0x40) : 0, e = f ? grd64(f + 0x48) : 0;
    if (!b) return;
    uint64_t lim = (e > b && (e - b) / 8 <= MAX_ITEMS) ? (e - b) / 8 : MAX_ITEMS;
    int n = 0;
    for (uint64_t i = 0; i < lim; i++) {
        uint64_t d = grd64(b + 8 * i);
        if (!d || !mapped(d, 0x158) || grd16(d + 0x10) != i) break;    /* each ItemData knows its own index */
        ItemInfo* it = &g_items[i];
        data_name(d, 2, it->name, sizeof it->name);
        it->kind = grd8(d + 0x48);
        it->use = grd8(d + 0x49);
        it->dur = grd8(d + 0x57);
        it->stack = (uint8_t)is_stack(it->kind, it->use);
        it->named = it->name[0] && strcmp(it->name, "?") && grd64(d + D_NAME);
        n = (int)i + 1;
    }
    if (n < 2) return;
    memset(g_ncat, 0, sizeof g_ncat);
    for (int i = 1; i < n; i++) {
        const ItemInfo* it = &g_items[i];
        if (!it->named) continue;
        /* gifts (the gift seller's goods, Profile.bin likes / dislikes): kind 14, use 19 */
        int c = it->kind <= 4 ? CAT_WEAPON : it->kind <= 6 ? CAT_MAGIC : it->kind == 13 ? CAT_EQUIP
              : it->kind == 14 ? (it->use == 19 ? CAT_GIFT : CAT_ITEM) : CAT_OTHER;
        int dup = 0;                 /* variants with the same name and kind (tutorial copies, ...): offer the first */
        for (int j = 0; j < g_ncat[c] && !dup; j++) {
            const ItemInfo* o = &g_items[g_cat[c][j]];
            dup = o->kind == it->kind && o->use == it->use && o->dur == it->dur && !strcmp(o->name, it->name);
        }
        if (!dup) g_cat[c][g_ncat[c]++] = (uint16_t)i;
    }
    AcquireSRWLockExclusive(&g_lock);
    g_nitems = n;
    ReleaseSRWLockExclusive(&g_lock);
    logf_(2, "items: %d (%d weapons, %d spells, %d equipment, %d gifts, %d items, %d other offered)", n, g_ncat[0], g_ncat[1], g_ncat[2],
          g_ncat[3], g_ncat[4], g_ncat[5]);
}

static uint64_t convoy_impl(int* cap, uint64_t* entries) {
    uint64_t t = grd64(g_base + OFF_CONVOY);
    uint64_t impl = t ? grd64(t + 8) : 0;
    if (!impl || !mapped(impl, 0x60)) return 0;
    uint64_t e = grd64(impl + 8);
    int c = (int)grd32(impl + 0x48);
    if (!e || c <= 0 || c > 8192 || !mapped(e, 12ull * (uint64_t)c)) return 0;
    if (cap) *cap = c;
    if (entries) *entries = e;
    return impl;
}

/* all entries: the 999 single ones, then a standing entry per stacking item ([impl+0x50] = 999 + their number, 0x8a2f40) */
static int convoy_total(uint64_t impl, int cap, uint64_t e) {
    int all = (int)grd32(impl + 0x50);
    if (all < cap || all > 8192 || !mapped(e, 12ull * (uint64_t)all)) all = cap;
    return all;
}

/* how many of item idx the convoy holds (entries with that item, their counts) */
static int convoy_count(uint32_t idx) {
    int cap = 0, total = 0;
    uint64_t e = 0, impl = convoy_impl(&cap, &e);
    if (!impl) return -1;
    int all = convoy_total(impl, cap, e);
    for (int i = 0; i < all; i++)
        if (grd16(e + 12ull * i + 4) == idx) total += grd16(e + 12ull * i + 2);
    return total;
}

/* ---- abilities and classes (2.1): the skill table (built once on the main thread, read-only afterwards) ------------------------ */
typedef struct { char name[40]; uint8_t kind; char sid[ART_NAME]; } SkillInfo;
static SkillInfo g_skills[MAX_SKILLS];
static int g_nskills;                /* 0 until built; set under g_lock */
static int g_skill_ok;               /* the skill and class code matched this build (nxmod_init) */
static int g_qual_ok;                /* 2.2: the class trial code matched too (qualify) */

static uint64_t skill_data(uint32_t idx) {
    uint64_t f = grd64(g_base + OFF_SKILLFILE);
    uint64_t b = f ? grd64(f + 0x40) : 0, e = f ? grd64(f + 0x48) : 0;
    if (!b || idx >= MAX_SKILLS || (e > b && idx >= (e - b) / 8)) return 0;
    uint64_t d = grd64(b + 8ull * idx);
    return d && mapped(d, 0x100) ? d : 0;
}

static void build_skills(void) {
    uint64_t f = grd64(g_base + OFF_SKILLFILE);
    uint64_t b = f ? grd64(f + 0x40) : 0, e = f ? grd64(f + 0x48) : 0;
    if (!b || e <= b) return;
    uint64_t lim = (e - b) / 8 <= MAX_SKILLS ? (e - b) / 8 : MAX_SKILLS;
    int n = 0;
    for (uint64_t i = 1; i < lim; i++) {
        uint64_t d = grd64(b + 8 * i);
        if (!d || !mapped(d, 0x100)) continue;
        data_name(d, 3, g_skills[i].name, sizeof g_skills[i].name);
        g_skills[i].kind = grd8(d + 0x68);
        cstr(grd64(d + D_ID), g_skills[i].sid, sizeof g_skills[i].sid);
        n = (int)i + 1;
    }
    if (n < 2) return;
    AcquireSRWLockExclusive(&g_lock);
    g_nskills = n;
    ReleaseSRWLockExclusive(&g_lock);
    logf_(2, "skills: %d", n);
}

/* the skill indexes of a std::vector<u32> of skill entries */
static int skill_list(uint64_t at, uint16_t* out, int cap) {
    U32Vec v = vec32(at);
    int n = 0;
    for (uint32_t i = 0; i < v.n && n < cap; i++) {
        uint16_t idx = (uint16_t)(vat(v, i) & 0xfff);
        if (idx) out[n++] = idx;
    }
    return n;
}
static int in_list(const uint16_t* l, int n, uint16_t idx) {
    for (int i = 0; i < n; i++) if (l[i] == idx) return 1;
    return 0;
}

/* units in the enemy lists (a battle map is loaded): the class change and the equip buttons are off then */
static int foes_loaded(void) {
    uint64_t pool = grd64(g_base + OFF_POOL);
    uint64_t mgr = pool ? grd64(pool + 0x38) : 0;
    if (!mgr) return 0;
    for (size_t f = 0; f < sizeof kFoes; f++) {
        uint64_t list = mgr + FORCE_LISTS + kFoes[f] * 0x18ull;
        if (mapped(list, 8) && grd64(list)) return 1;
    }
    return 0;
}

/* ---- mounts (2.3): the ride table (built once on the main thread, read-only afterwards) ---------------------------------------- */
typedef struct { char name[40]; uint8_t kind, unique, grows; } RideInfo;
static RideInfo g_rides[MAX_RIDES];
static int g_nrides;                 /* 0 until built; set under g_lock */
static int g_ride_ok;                /* the mount code matched this build (nxmod_init) */
static const NameRow kRideNames[] = {   /* RideData names (MRID_): the English text is not in the update's messages */
    {"MRID_AlePegasus", "Bucephalus"}, {"MRID_AlePegasusAnother", "Bucephalus's foal"}, {"MRID_Baw", "Wild Bau"},
    {"MRID_BlackBaw", "Black Bau"}, {"MRID_BlackHorse", "Black Horse"}, {"MRID_BlackMaginius", "Black Magonius"},
    {"MRID_BloodHorse", "Ferghanan Horse"}, {"MRID_DagdaElephant", "War Elephant"}, {"MRID_DarkPegasus", "Dark Pegasus"},
    {"MRID_DefaultBaw", "Bau (class default)"}, {"MRID_DefaultDagdaElephant", "Elephant (class default)"},
    {"MRID_DefaultHorse", "Horse (class default)"}, {"MRID_DefaultOrnius", "Ornius (class default)"},
    {"MRID_DefaultPegasus", "Pegasus (class default)"}, {"MRID_Falcon", "Falicorn"}, {"MRID_Horse", "Wild Horse"},
    {"MRID_IioHorse", "Rocinan"}, {"MRID_IioHorseAnother", "Rocinan's foal"}, {"MRID_Maginius", "Magonius"},
    {"MRID_Meganius", "Meganius"}, {"MRID_Ornius", "Wild Ornius"}, {"MRID_Pegasus", "Wild Pegasus"},
    {"MRID_RedBaw", "Red Bau"}, {"MRID_RedFalcon", "Red Falicorn"}, {"MRID_RedMeganius", "Red Meganius"},
    {"MRID_Unicorn", "Monoceros"}, {"MRID_WhiteOrnius", "White Ornius"},
};
static const char* const kRideKinds[] = {"", "horse", "Ornius", "pegasus", "Bau", "elephant"};

static uint64_t ride_data(uint32_t idx) {
    uint64_t f = grd64(g_base + OFF_RIDEFILE);
    uint64_t b = f ? grd64(f + 0x40) : 0, e = f ? grd64(f + 0x48) : 0;
    if (!b || !idx || idx >= MAX_RIDES || (e > b && idx >= (e - b) / 8)) return 0;
    uint64_t d = grd64(b + 8ull * idx);
    return d && mapped(d, 0x70) && grd16(d + 0x10) == idx ? d : 0;
}

static void build_rides(void) {
    uint64_t f = grd64(g_base + OFF_RIDEFILE);
    uint64_t b = f ? grd64(f + 0x40) : 0, e = f ? grd64(f + 0x48) : 0;
    if (!b || e <= b) return;
    int lim = (e - b) / 8 < MAX_RIDES ? (int)((e - b) / 8) : MAX_RIDES, n = 0;
    for (int i = 1; i < lim; i++) {
        uint64_t d = ride_data((uint32_t)i);
        if (!d) continue;
        RideInfo* r = &g_rides[i];
        char id[64] = "";
        uint64_t sp = grd64(d + 0x28);
        for (size_t k = 0; sp && k + 1 < sizeof id && mapped(sp + k, 1); k++) { id[k] = *(volatile char*)(sp + k); if (!id[k]) break; }
        id[sizeof id - 1] = 0;
        const char* en = lookup(kRideNames, sizeof kRideNames / sizeof *kRideNames, id);
        snprintf(r->name, sizeof r->name, "%s", en ? en : !strncmp(id, "MRID_", 5) ? id + 5 : "?");
        r->kind = grd8(d + 0x20);
        r->unique = grd8(d + 0x6c);
        r->grows = grd8(d + 0x6d);
        n = i + 1;
    }
    if (n < 2) return;
    AcquireSRWLockExclusive(&g_lock);
    g_nrides = n;
    ReleaseSRWLockExclusive(&g_lock);
    logf_(2, "mounts: %d kinds of ride", n);
}

/* the kind of animal the unit's class rides (as the class change keeps a ride, 0x96bf28: +0x60 == 2, the default ride's kind) */
static uint8_t ride_kind(uint64_t u) {
    uint64_t j = grd64(u + U_JOB);
    if (!j || grd64(u + U_TEMPJOB) || grd8(j + J_DEPLOY) != 2) return 0;
    uint64_t v = grd64(j + J_VEHICLE);
    return v && mapped(v, 0x30) ? grd8(v + 0x20) : 0;
}

/* ---- stats (2.4) ---------------------------------------------------------------------------------------------------------- */
static int g_stat_ok;                /* the stat code matched this build (nxmod_init) */
static const char* const kStatNames[N_STATS] = {"HP", "Str", "Mag", "Dex", "Spd", "Lck", "Def", "Res", "Cha"};
static uint8_t g_statidx;            /* the stat argument the game's functions read */
static int16_t stat_get(Ctx* c, uint64_t u, int k, int flag) {
    g_statidx = (uint8_t)k;
    uint64_t a[3] = {u, (uint64_t)(uintptr_t)&g_statidx, (uint64_t)flag};
    return (int16_t)g_api->call_guest(c, g_base + FN_STAT, a, 3);
}
static int16_t stat_cap(Ctx* c, uint64_t u, int k) {
    g_statidx = (uint8_t)k;
    uint64_t a[2] = {u, (uint64_t)(uintptr_t)&g_statidx};
    return (int16_t)g_api->call_guest(c, g_base + FN_STAT_CAP, a, 2);
}

/* ---- supports (2.5) ------------------------------------------------------------------------------------------------------- */
static int g_sup_ok;                 /* the support code matched this build (nxmod_init) */
typedef struct { uint64_t pairs; uint32_t count, nth; uint32_t th[MAX_SUP_LV]; } SupCtx;

/* the game's support pairs and level thresholds, 0 when they are not loaded */
static int sup_ctx(SupCtx* x) {
    uint64_t game = grd64(g_base + OFF_GAME);
    uint64_t impl = game ? grd64(game + G_RELIANCE) : 0;
    if (!impl || !mapped(impl, 0x18)) return 0;
    uint64_t b = grd64(impl + 8), e = grd64(impl + 0x10);
    if (!b || e <= b || (e - b) % SUP_PAIR || (e - b) / SUP_PAIR > SUP_PAIRS_MAX || !mapped(b, e - b)) return 0;
    U32Vec th = vec32(g_base + OFF_SUPTAB);
    if (th.n < 2 || th.n > MAX_SUP_LV) return 0;
    x->pairs = b;
    x->count = (uint32_t)((e - b) / SUP_PAIR);
    x->nth = th.n;
    for (uint32_t i = 0; i < th.n; i++) {
        x->th[i] = vat(th, i);
        if (i && x->th[i] <= x->th[i - 1]) return 0;   /* the game's binary search needs them rising */
    }
    return 1;
}

/* the level a number of points makes (0x8ea200: how many thresholds it reaches) */
static int sup_level(const SupCtx* x, uint32_t pts) {
    int l = 0;
    for (uint32_t i = 0; i < x->nth; i++) if (x->th[i] <= pts) l = (int)i + 1;
    return l;
}

/* a unit's reliance record (the pairs name it), 0 when there is none */
static uint64_t sup_record(uint64_t u) {
    uint64_t p = grd64(u + U_PERSON), ch = p ? grd64(p + 0x18) : 0, r = ch ? grd64(ch + 0x6f8) : 0, rec = r ? grd64(r + 0x110) : 0;
    return rec && mapped(rec, 0x18) ? rec : 0;
}

/* the game's own check (as 0x8ec500 makes it for each of the two): may this character's supports rise past their level */
static uint64_t g_sup_char;          /* the argument 0x1234e30 reads */
static int sup_can_rise(Ctx* c, uint64_t rec) {
    if (!c || !rec) return 0;
    uint64_t a = rec;
    g_sup_char = g_api->call_guest(c, g_base + FN_SUP_CHAR, &a, 1);
    if (!g_sup_char) return 0;
    a = (uint64_t)(uintptr_t)&g_sup_char;
    return (int)(g_api->call_guest(c, g_base + FN_SUP_CHECK, &a, 1) & 1);
}

static int sup_add(Ctx* c, uint64_t pair, int amount) {
    uint64_t a[3] = {pair, (uint32_t)amount, 0};
    return (int32_t)g_api->call_guest(c, g_base + FN_SUP_ADD, a, 3);
}

/* brings a pair to target points (at most) through the game's add: 1 point first shows what the game gives for 1 (more with a
 * support multiplier mod such as FEFW Support x5), then the rest in one call, then any overshoot inside the level reached is taken
 * back (a loss never goes below the level's threshold). The game's limits apply throughout. Returns the points gained. */
static int sup_reach(Ctx* c, const SupCtx* x, uint64_t pair, int target) {
    int last = (int)x->th[x->nth - 1];
    if (target > last) target = last;
    int cur = grd16(pair + 0xc);
    if (target <= cur) return 0;
    int g = sup_add(c, pair, 1);
    if (g <= 0) return 0;
    int left = target - (int)grd16(pair + 0xc);
    if (left > 0) sup_add(c, pair, (left + g - 1) / g);
    int now = grd16(pair + 0xc);
    if (now > target && sup_level(x, (uint32_t)target) == grd8(pair + 0xb)) sup_add(c, pair, target - now);
    return (int)grd16(pair + 0xc) - cur;
}

/* fills the units' supports with each other (pairs with an affinity, both characters listed) */
static void build_supports(Ctx* c, Snapshot* s) {
    s->sup_ok = 0;
    for (int i = 0; i < s->n; i++) { s->u[i].nsup = 0; s->u[i].sup_more = 0; s->u[i].sup_rec = 0; }
    SupCtx x;
    if (!g_sup_ok || !c || !sup_ctx(&x)) return;
    s->sup_nth = (int)x.nth;
    memcpy(s->sup_th, x.th, sizeof x.th);
    static uint64_t key[MAX_UNITS];
    static uint8_t who[MAX_UNITS], rise[MAX_UNITS];
    int k = 0;
    for (int i = 0; i < s->n; i++) {
        uint64_t r = sup_record(s->u[i].unit);
        s->u[i].sup_rec = r;
        if (!r) continue;
        int dup = 0;
        for (int j = 0; j < k; j++) if (key[j] == r) dup = 1;
        if (dup) continue;
        int j = k++;                     /* sorted by record, for the search below */
        while (j > 0 && key[j - 1] > r) { key[j] = key[j - 1]; who[j] = who[j - 1]; j--; }
        key[j] = r;
        who[j] = (uint8_t)i;
    }
    for (int i = 0; i < s->n; i++) rise[i] = (uint8_t)sup_can_rise(c, s->u[i].sup_rec);
    for (uint32_t q = 0; q < x.count; q++) {
        const uint8_t* p = (const uint8_t*)(uintptr_t)(x.pairs + (uint64_t)q * SUP_PAIR);
        if (!p[0xa]) continue;
        uint64_t ra, rb;
        memcpy(&ra, p + 0x18, 8);
        memcpy(&rb, p + 0x20, 8);
        int ia = -1, ib = -1;
        for (int lo = 0, hi = k - 1; lo <= hi && ia < 0;) {
            int m = (lo + hi) / 2;
            if (key[m] == ra) ia = who[m]; else if (key[m] < ra) lo = m + 1; else hi = m - 1;
        }
        if (ia < 0) continue;
        for (int lo = 0, hi = k - 1; lo <= hi && ib < 0;) {
            int m = (lo + hi) / 2;
            if (key[m] == rb) ib = who[m]; else if (key[m] < rb) lo = m + 1; else hi = m - 1;
        }
        if (ib < 0 || ia == ib) continue;
        uint16_t pts;
        memcpy(&pts, p + 0xc, 2);
        SupView sv = {q, pts, 0, p[0xb], (uint8_t)!(rise[ia] && rise[ib])};
        UnitView* va = &s->u[ia];
        UnitView* vb = &s->u[ib];
        if (va->nsup < MAX_SUP) { sv.partner = (uint8_t)ib; va->sup[va->nsup++] = sv; } else if (va->sup_more < 255) va->sup_more++;
        if (vb->nsup < MAX_SUP) { sv.partner = (uint8_t)ia; vb->sup[vb->nsup++] = sv; } else if (vb->sup_more < 255) vb->sup_more++;
    }
    s->sup_ok = 1;
}

/* the classes the game's class change menu would let a unit choose (filled by C_CLASS_LIST on the main thread, under g_lock) */
typedef struct { uint64_t job; char name[40], jid[ART_NAME]; uint8_t tier; } ClassOpt;
/* 2.2: a class the unit could qualify for (what passing its trial gives). item = the trial item's index when the class keeps its
 * item (Divine classes, Dancer: one item each, so one holder), 0 when no item is taken; have = how many the unit and convoy hold;
 * holder = who already holds the class (and so its item); locked = its tier is above what the trial menu allows yet */
typedef struct { uint64_t job; char name[40], item_name[40], holder[40], jid[ART_NAME]; uint16_t item; int16_t have; uint8_t tier, locked; } QualOpt;
typedef struct { uint64_t unit; int ready, n, others, nq, tier_cap, guest; ClassOpt o[MAX_CLASSES]; QualOpt q[MAX_CLASSES]; } ClassList;
static ClassList g_cls;              /* under g_lock */
static ClassList g_cls_draw;         /* panel thread only */
static ClassList g_cls_build;        /* main thread only */
static struct { uint8_t pad[0x58]; uint64_t unit, job; uint8_t tail[0x20]; } g_fake_item;   /* the menu item 0x16e7e40 reads */

/* ---- 2.6: the names of the pictures (main thread; the web thread turns them into the game's textures, art.inc) ------------------- */
static int g_face_ok;                /* the face lookup matched this build */
static int g_icon_ok;                /* the item icon function matched (its fields and the remains mark) */
static int g_jicon_ok;               /* the class icon code reads the class ID and gender as below */

/* the unit's gender as the game's class icon code reads it (0x19dfe40): none in a temporary class; the avatar's (3) is unit +0x858 */
static uint8_t unit_gender(uint64_t u) {
    if (grd64(u + U_TEMPJOB)) return 0;
    uint64_t p = grd64(u + U_PERSON);
    uint8_t g = p ? grd8(p + P_GENDER) : 0;
    if (g == 3) { g = grd8(u + U_SEX); if (g <= 1) g = 1; }
    return g <= 2 ? g : 0;
}

/* faces: as a unit menu's face does (0x1875020): the full lookup 0x7ee8e0 with the unit's own conditions (character, class, story),
 * so the face follows the story (part 3, disguises...); a face it hides is none; when it finds no face, the fallback 0x7ee520. It runs
 * the asset table's conditions, so it is asked a few units per frame and remembered for 10 s (or until person / class change). */
static uint8_t g_face_lookup[0x200] __attribute__((aligned(16)));   /* the lookup object (0x1d0 bytes), in memory the game can use */
static uint64_t face_record(Ctx* c, uint64_t u) {
    memset(g_face_lookup, 0, sizeof g_face_lookup);
    float one = 1.0f;
    memcpy(g_face_lookup + 0x180, &one, 4);          /* as the game sets it up (its hash map's load factor) */
    uint64_t lk = (uint64_t)(uintptr_t)g_face_lookup, rec = 0;
    uint64_t a3[3] = {lk, u, grd64(g_base + OFF_FACE_KEY)};
    int ok = (int)(g_api->call_guest(c, g_base + FN_FACE_FULL, a3, 3) & 1);
    uint64_t name;
    memcpy(&name, g_face_lookup + 0x148, 8);
    uint64_t a1[1] = {lk};
    if (ok && name && mapped(name, 1) && *(volatile char*)name) {
        if (!(g_api->call_guest(c, g_base + FN_FACE_HIDE, a1, 1) & 1)) memcpy(&rec, g_face_lookup + 0x150, 8);
    } else {
        uint64_t au[1] = {u};
        rec = g_api->call_guest(c, g_base + FN_FACE, au, 1);
    }
    g_api->call_guest(c, g_base + FN_LOOKUP_DTOR, a1, 1);
    return rec;
}
#define FACE_MEMO 64
typedef struct { uint64_t unit, person, job, at; char fid[ART_NAME]; } FaceMemo;
static FaceMemo g_face_memo[FACE_MEMO];
static void unit_face(Ctx* c, uint64_t u, char* out, int* budget) {
    out[0] = 0;
    uint64_t person = grd64(u + U_PERSON), job = grd64(u + U_TEMPJOB) ? grd64(u + U_TEMPJOB) : grd64(u + U_JOB), t = now_ms();
    FaceMemo* m = NULL, *old = &g_face_memo[0];
    for (int i = 0; i < FACE_MEMO; i++) {
        if (g_face_memo[i].unit == u) { m = &g_face_memo[i]; break; }
        if (g_face_memo[i].at < old->at) old = &g_face_memo[i];
    }
    int fresh = m && m->person == person && m->job == job && t - m->at < 10000;
    if (!fresh && g_face_ok && c && person && *budget > 0) {
        (*budget)--;
        if (!m) { m = old; memset(m, 0, sizeof *m); m->unit = u; }
        uint64_t rec = face_record(c, u);
        m->fid[0] = 0;
        if (rec && mapped(rec + 8, 8)) cstr(grd64(rec + 8), m->fid, sizeof m->fid);
        m->person = person;
        m->job = job;
        m->at = t;
    }
    if (m) snprintf(out, ART_NAME, "%s", m->fid);
}

/* an item's icon name, as the game's own function makes it (0x6f2ab0; every case checked against it in emu_art.py) */
static uint32_t g_icon_key_val;      /* the key, in memory the game's mark lookup can read */
static void item_icon(Ctx* c, uint64_t d, char* out, size_t n) {
    out[0] = 0;
    uint64_t own = grd64(d + I_ICON);
    if (own) { cstr(own, out, n); return; }
    uint64_t marks = grd64(d + I_MARKS);
    int remains = 0;
    if (c && marks && mapped(marks + 8, 16)) {
        uint64_t a[2] = {marks + 8, (uint64_t)(uintptr_t)&g_icon_key_val};
        remains = (int)(g_api->call_guest(c, g_base + FN_REMAINS, a, 2) & 1);
    }
    static const char* const kKind[8][2] = {   /* kind 0..7: the plain icon, the "remains" one */
        {"\xe5\x89\xa3", "\xe5\x89\xa3_\xe9\x81\xba\xe9\xaa\xb8"}, {"\xe6\xa7\x8d", "\xe6\xa7\x8d_\xe9\x81\xba\xe9\xaa\xb8"},
        {"\xe6\x96\xa7", "\xe6\x96\xa7_\xe9\x81\xba\xe9\xaa\xb8"}, {"\xe5\xbc\x93", "\xe5\xbc\x93_\xe9\x81\xba\xe9\xaa\xb8"},
        {"\xe6\xa0\xbc\xe9\x97\x98", "\xe6\xa0\xbc\xe9\x97\x98_\xe9\x81\xba\xe9\xaa\xb8"}, {"\xe9\xbb\x92\xe9\xad\x94", "\xe9\xbb\x92\xe9\xad\x94_\xe9\x81\xba\xe9\xaa\xb8"},
        {"\xe7\x99\xbd\xe9\xad\x94", "\xe7\x99\xbd\xe9\xad\x94_\xe9\x81\xba\xe9\xaa\xb8"}, {"\xe7\x89\xb9\xe6\xae\x8a", "\xe7\x89\xb9\xe6\xae\x8a_\xe9\x81\xba\xe9\xaa\xb8"}};
        /* 剣 槍 斧 弓 格闘 黒魔 白魔 特殊 */
    static const char* const kEquip[6] = {"\xe7\x9b\xbe", "\xe6\x9d\x96", "\xe4\xbb\xae\xe9\x9d\xa2", "\xe8\xa3\x85\xe9\xa3\xbe", "\xe8\xa1\xa3\xe8\xa3\x85", "\xe8\xa2\xab\xe7\x89\xa9"};
        /* use 0x1a..0x1f: 盾 杖 仮面 装飾 衣装 被物 */
    static const char* const kUse[23] = {NULL, "\xe6\x94\xbb\xe6\x92\x83", "\xe5\x9b\x9e\xe5\xbe\xa9", "\xe9\x81\x93\xe5\x85\xb7",
        "\xe7\x95\xb0\xe5\x9b\x9e", "\xe9\x81\x93\xe5\x85\xb7", "\xe8\xa3\x9c\xe5\x8a\xa9", "\xe5\xa6\xa8\xe5\xae\xb3", "\xe8\xbb\xa2\xe9\x80\x81",
        "\xe6\x95\x91\xe5\x8a\xa9", "\xe5\x8f\xac\xe5\x96\x9a", "\xe6\x89\x89\xe9\x8d\xb5", "\xe5\xae\x9d\xe9\x8d\xb5", "\xe9\x89\xb1\xe7\x9f\xb3",
        "\xe8\xbb\xa2\xe8\x81\xb7", "\xe6\x88\x90\xe9\x95\xb7", "\xe7\xbf\x92\xe5\xbe\x97", "\xe4\xb9\xb1\xe7\xae\xb1", "\xe6\x8f\x9b\xe9\x87\x91",
        "\xe8\xb4\x88\xe7\xad\x94", NULL, "\xe9\x81\x93\xe5\x85\xb7", "\xe5\x9c\xa8\xe5\xba\xab"};
        /* use 1..22: 攻撃 回復 道具 異回 道具 補助 妨害 転送 救助 召喚 扉鍵 宝鍵 鉱石 転職 成長 習得 乱箱 換金 贈答 (food) 道具 在庫 */
    static const char* const kFood[4] = {"\xe8\x82\x89", "\xe9\xad\x9a", "\xe9\x87\x8e\xe8\x8f\x9c", "\xe9\xa3\x9f\xe6\x9d\x90"};   /* 肉 魚 野菜 食材 */
    uint8_t kind = grd8(d + 0x48), use = grd8(d + 0x49), food = grd8(d + I_FOOD), rar = grd8(d + I_RARITY);
    const char* name = NULL;
    if (kind <= 7) name = kKind[kind][remains];
    else if (kind == 13) {
        if (use >= 0x1a && use <= 0x1f) {
            static char tmp[48];
            snprintf(tmp, sizeof tmp, "%s%s", kEquip[use - 0x1a], remains ? "_\xe9\x81\xba\xe9\xaa\xb8" : "");
            name = tmp;
        }
    } else if (kind == 14) {
        if (use == 20) name = kFood[food < 3 ? food : 3];
        else name = use >= 1 && use <= 22 ? kUse[use] : "\xe9\x81\x93\xe5\x85\xb7";
    }
    snprintf(out, n, "%s%s%s", name ? "IconItem_" : "", name ? name : "",
             rar == 2 ? "_\xe3\x83\xac\xe3\x82\xa2" "1" : rar == 3 ? "_\xe3\x83\xac\xe3\x82\xa2" "2" : "");
}

/* every item's icon name, again whenever the key of the remains mark changes */
static void item_icons(Ctx* c) {
    static uint32_t done_key = 0xffffffffu;
    static int done_n = 0;
    if (!g_icon_ok || !c) return;
    int n = g_nitems;
    uint64_t ko = grd64(g_base + OFF_ICON_KEY);
    uint32_t key = ko && mapped(ko + 0x1c0, 4) ? grd32(ko + 0x1c0) : 0;
    if (n < 2 || (key == done_key && n == done_n)) return;
    g_icon_key_val = key;
    uint64_t f = grd64(g_base + OFF_ITEMFILE), b = f ? grd64(f + 0x40) : 0;
    if (!b) return;
    static char tmp[MAX_ITEMS][ART_NAME];
    for (int i = 0; i < n; i++) {
        uint64_t d = grd64(b + 8ull * (uint64_t)i);
        tmp[i][0] = 0;
        if (d && mapped(d, I_ICON + 8)) item_icon(c, d, tmp[i], ART_NAME);
    }
    AcquireSRWLockExclusive(&g_lock);
    memcpy(g_item_icon, tmp, sizeof(tmp[0]) * (size_t)n);
    g_icons_seq++;
    ReleaseSRWLockExclusive(&g_lock);
    done_key = key;
    done_n = n;
}

static void build_snapshot(Ctx* c) {
    Snapshot* s = &g_build;
    uint64_t units[MAX_UNITS];
    uint8_t forces[MAX_UNITS];
    s->n = 0;
    uint64_t game = grd64(g_base + OFF_GAME);
    s->gold_ok = game && mapped(game + 0x48, 4);
    s->gold = s->gold_ok ? (int32_t)grd32(game + 0x48) : 0;
    int n = walk_units(units, forces, MAX_UNITS);
    s->loaded = n >= 0;
    uint64_t seen = g_web_seen;
    int web = seen && now_ms() - seen < 3000, face_budget = 4;   /* faces only for the web page, a few lookups per frame */
    U32Vec lv = vec32(g_base + OFF_LVTAB), rk = vec32(g_base + OFF_RKTAB);
    uint32_t rk_n = rk.n < 12 ? rk.n : 12;
    s->track_max = rk_n ? vat(rk, rk_n - 1) : 0;
    int max_level = lv.n < 99 ? (int)lv.n : 99;
    for (int i = 0; i < n; i++) {
        uint64_t u = units[i];
        UnitView* v = &s->u[s->n++];
        memset(v, 0, sizeof *v);
        v->unit = u;
        v->force = forces[i];
        data_name(grd64(u + U_PERSON), 1, v->name, sizeof v->name);
        uint64_t job = grd64(u + U_TEMPJOB) ? grd64(u + U_TEMPJOB) : grd64(u + U_JOB);
        if (job) data_name(job, 0, v->job, sizeof v->job);
        if (g_jicon_ok && job) { cstr(grd64(job + D_ID), v->jid, sizeof v->jid); v->gender = unit_gender(u); }
        if (web) unit_face(c, u, v->face, &face_budget);
        v->level = grd8(u + U_LEVEL);
        v->max_level = max_level;
        v->exp = grd32(u + U_EXP);
        v->exp_next = (v->level < max_level) ? vat(lv, (uint32_t)v->level) : 0;
        uint32_t idx = 0;
        uint64_t cj = classexp_job(u, &idx);
        if (grd64(u + U_TEMPJOB)) v->cexp_state = 2;
        else if (cj) {
            v->cexp_state = 1;
            v->cexp = grd16(grd64(u + U_CLASSEXP) + 2ull * idx) & 0x3ff;
            v->cexp_max = grd16(cj + J_CLASSEXP);
            data_name(cj, 0, v->cjob, sizeof v->cjob);
        }
        for (int k = 0; k < N_TRACKS; k++) {
            v->texp[k] = grd16(u + U_TRACK_EXP + 2 * k);
            v->trank[k] = grd8(u + U_TRACK_RANK + k);
            v->tnext[k] = next_threshold(rk, rk_n, v->texp[k]);
        }
        for (int k = 0; k < N_SLOTS; k++) v->slots[k] = grd64(u + U_ITEMS + 8 * k);
        v->temp_class = grd64(u + U_TEMPJOB) != 0;
        v->uid = grd8(u + U_ID);
        v->ride = grd8(u + U_RIDE);
        v->ride_kind = g_ride_ok ? ride_kind(u) : 0;
        if (g_stat_ok && c && (grd64(u + U_JOB) || grd64(u + U_TEMPJOB)))
            for (int k = 0; k < N_STATS; k++) { v->stat[k] = stat_get(c, u, k, 0); v->cap[k] = stat_cap(c, u, k); }
        if (g_skill_ok && g_nskills) {
            v->nlearned = (uint8_t)skill_list(u + U_LEARNED, v->learned, MAX_LEARNED);
            v->narts = (uint8_t)skill_list(u + U_ARTS, v->arts, MAX_EQUIP);
            v->nabils = (uint8_t)skill_list(u + U_ABILS, v->abils, MAX_EQUIP);
            static uint64_t mask = 0x20;  /* the extra combat art slot effect, as 0x6ce0a0 asks */
            uint64_t a[2] = {u + U_ACTIVE, (uint64_t)(uintptr_t)&mask};
            uint64_t extra = c ? g_api->call_guest(c, g_base + FN_SKILL_CNT, a, 2) : 0;
            v->art_slots = (uint8_t)(ART_SLOTS + (extra < 9 ? (int)extra : 9));
        }
    }
    s->battle = foes_loaded();
    build_supports(c, s);
    s->pool_ok = 0;
    if (g_ride_ok && g_nrides) {
        uint64_t pool = grd64(grd64(g_base + OFF_RIDEPOOL) + 8), recs = pool ? grd64(pool + 0x78) : 0;
        if (recs && mapped(recs, 64ull * RIDE_MAX)) {
            s->pool_ok = 1;
            s->pool_n = (int)grd32(pool + 0x90);
            for (int i = 0; i < RIDE_MAX; i++) { s->pool_ride[i] = grd8(recs + 64ull * i); s->pool_owner[i] = grd8(recs + 64ull * i + 3); }
        }
    }
    {
        static GDate last_deadline, floor_t;
        static int floor_have;
        uint64_t clk = g_time_ok ? grd64(g_base + OFF_CLOCK) : 0;
        s->clock_ok = clk && mapped(clk + 8, 0x18);
        s->has_deadline = 0;
        if (s->clock_ok) {
            memcpy(&s->now, (const void*)(uintptr_t)(clk + 8), sizeof(GDate));
            memcpy(&s->deadline, (const void*)(uintptr_t)(clk + 0x14), sizeof(GDate));
            s->has_deadline = g_secs(s->deadline) >= 0 && g_secs(s->now) >= 0;
            if (s->has_deadline) {
                if (!floor_have || memcmp(&last_deadline, &s->deadline, sizeof(GDate))) {
                    floor_t = s->now;            /* a new free time: start counting from here */
                    floor_have = 1;
                    last_deadline = s->deadline;
                } else if (g_secs(s->now) < g_secs(floor_t)) floor_t = s->now;
            }
        }
        s->floor = floor_t;
        s->floor_ok = floor_have && s->has_deadline;
    }
    s->convoy_ok = 0;
    s->convoy_n = 0;
    int cap = 0;
    uint64_t ent = 0, impl = g_inv_ok && g_nitems ? convoy_impl(&cap, &ent) : 0;
    if (impl) {
        s->convoy_ok = 1;
        s->convoy_cap = cap;
        s->convoy_used = (int)grd32(impl + 0x54);
        int all = convoy_total(impl, cap, ent);
        for (int i = 0; i < all && s->convoy_n < MAX_CONVOY; i++) {
            uint64_t it = grd64(ent + 12ull * i + 4);
            uint16_t idx = (uint16_t)it, cnt = grd16(ent + 12ull * i + 2);
            if (!idx || (int)idx >= g_nitems || !cnt) continue;       /* empty, or a stacking item's standing entry at 0 */
            s->convoy[s->convoy_n++] = (ConvoyView){i, cnt, it};
        }
    }
    AcquireSRWLockExclusive(&g_lock);
    memcpy(&g_view, s, sizeof *s);
    ReleaseSRWLockExclusive(&g_lock);
}

/* ---- commands (queued by the panel, run on the main thread) ---------------------------------------------------------------- */
enum { C_GOLD_SET, C_GOLD_ADD, C_LEVELS, C_EXP, C_CLASSEXP, C_TRACK, C_TRACK_NEXT,
       C_GIVE, C_UREMOVE, C_UTOCONVOY, C_UREPAIR, C_CADD, C_CREMOVE, C_TIME_BACK, C_CADD_ALL,
       C_SKILL_ON, C_SKILL_OFF, C_CLASS_LIST, C_CLASS_SET, C_CLASS_QUALIFY,
       C_RIDE_SET, C_RIDE_NEW, C_STAT_SET, C_SUP_ADD };
/* 2.1: C_SKILL_ON / C_SKILL_OFF kind = skill index; C_CLASS_LIST unit; C_CLASS_SET unit, extra = the JobData* chosen from the list;
 * 2.2: C_CLASS_QUALIFY unit, extra = the JobData* from the qualify list;
 * 2.4: C_STAT_SET unit, kind = stat (-1 all), amount = the value (-1 = its cap);
 * 2.5: C_SUP_ADD unit (0 = every listed unit), kind = pair index (-1 = all the unit's supports with listed units), extra = the
 *      partner's reliance record expected in that pair, amount = points to add (> 0), SUP_NEXT (to the next level) or SUP_MAX;
 * 2.3: C_RIDE_SET unit, kind = pool record, extra = the RideData index expected there; C_RIDE_NEW unit, kind = RideData index */
/* unit 0 = every unit. Inventory: kind = item index (C_GIVE, C_CADD), slot (C_U*, -1 = all for repair) or convoy entry (C_CREMOVE);
 * extra = the 8-byte item expected there, so a command for a slot or entry that changed meanwhile does nothing */
typedef struct { int op; uint64_t unit; int kind; int amount; uint64_t extra; } Cmd;
#define SUP_NEXT      (-1)
#define SUP_MAX       (-2)
#define QN 64
static Cmd g_q[QN];
static int g_qn;                     /* under g_lock */
static char g_status[256];           /* under g_lock: the last result, shown in the panel */
static unsigned g_status_seq;        /* under g_lock: counts the results (the web page shows each new one) */
static volatile int g_web_port;      /* the web editor's port, 0 when it is off (web_server.inc) */
static void web_open_browser(void);

static void push(int op, uint64_t unit, int kind, int amount) {
    AcquireSRWLockExclusive(&g_lock);
    if (g_qn < QN) g_q[g_qn++] = (Cmd){op, unit, kind, amount, 0};
    ReleaseSRWLockExclusive(&g_lock);
}

static void push_item(int op, uint64_t unit, int kind, int amount, uint64_t expect) {
    AcquireSRWLockExclusive(&g_lock);
    if (g_qn < QN) g_q[g_qn++] = (Cmd){op, unit, kind, amount, expect};
    ReleaseSRWLockExclusive(&g_lock);
}

static void status(const char* fmt, ...) {
    char buf[sizeof g_status];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    AcquireSRWLockExclusive(&g_lock);
    memcpy(g_status, buf, sizeof buf);
    g_status_seq++;
    ReleaseSRWLockExclusive(&g_lock);
    logf_(2, "%s", buf);
}

/* the EXP record 0x8cd5a0 reads (guest pointers are host pointers) */
typedef struct {
    uint64_t unit;
    int32_t exp, class_exp, other;
    int32_t track[N_TRACKS];
} ExpRecord;
_Static_assert(sizeof(ExpRecord) == 0x48, "EXP record size");
static ExpRecord g_rec;

/* applies the record to one unit, then rolls stats once per level gained the way the game's own silent level-up does (0x7ff9a0) */
static int apply(Ctx* c, uint64_t u, int exp, int class_exp, int kind, int track_amount) {
    int before = grd8(u + U_LEVEL);
    memset(&g_rec, 0, sizeof g_rec);
    g_rec.unit = u;
    g_rec.exp = exp;
    g_rec.class_exp = class_exp;
    if (kind >= 0 && kind < N_TRACKS) g_rec.track[kind] = track_amount;
    uint64_t arg = (uint64_t)(uintptr_t)&g_rec;
    g_api->call_guest(c, g_base + FN_APPLY, &arg, 1);
    int after = grd8(u + U_LEVEL);
    for (int i = before; i < after; i++) {
        int lv = after > 100 ? 99 : after - 1;
        if (lv < 1) lv = 1;
        uint64_t args[2] = {u, (uint64_t)lv};
        g_api->call_guest(c, g_base + FN_LVROLL, args, 2);
    }
    return after - before;
}

/* ---- inventory commands (main thread) -------------------------------------------------------------------------------------- */
static uint64_t g_item;              /* arguments the game's functions read (guest pointers are host pointers) */
static int32_t g_slot;
static struct { uint64_t unused; uint64_t result; } g_cthis;
static uint8_t g_cresult;
static struct __attribute__((packed)) { uint16_t self; uint16_t count; uint64_t item; } g_centry;
static uint32_t g_rng = 0x2545f491;

static uint64_t g_fn(uint32_t off) { return g_base + off; }
static uint64_t call1(Ctx* c, uint32_t fn, uint64_t a) { return g_api->call_guest(c, g_fn(fn), &a, 1); }

/* a new item as the game makes one (0x12e7978): uses multiplier 1; weapon crates (use 17) get their random roll */
static uint64_t new_item(uint32_t idx) {
    uint32_t hi = 1;
    if (g_items[idx].use == 17) {
        g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
        hi = ((((g_rng & 0x7fffffff) % 1000) * 16 + 16) & 0x3ff0) | 1;
    }
    return (uint64_t)idx | (uint64_t)hi << 32;
}

/* A stacking item is only ever added to its standing entry, which the convoy made at setup (0x8a2f40, from the list at
 * [main+0x220a418], entries 999 on) and finds by the whole 8-byte item: the item to add must be that entry's item exactly (its
 * upper half is not the 1 a new unit item gets). 0 when the convoy has no entry for it. */
static uint64_t standing_item(uint32_t idx) {
    int cap = 0;
    uint64_t e = 0, impl = convoy_impl(&cap, &e);
    if (!impl) return 0;
    int total = convoy_total(impl, cap, e);
    for (int i = cap; i < total; i++) {                  /* standing entries come after the 999 single ones */
        uint64_t it = grd64(e + 12ull * i + 4);
        if ((uint16_t)it == idx) return it;
    }
    return 0;
}

/* free single (non-stacking) entries: an add beyond them takes the game's convoy-full path, which is not used here */
static int convoy_free(void) {
    int cap = 0, n = 0;
    uint64_t e = 0;
    if (!convoy_impl(&cap, &e)) return 0;
    for (int i = 0; i < cap; i++) {                     /* convoy_impl checked the whole array */
        uint16_t idx;
        memcpy(&idx, (const void*)(uintptr_t)(e + 12ull * i + 4), 2);
        n += !idx;
    }
    return n;
}

/* the game's add, nothing counted (bulk adds) */
static void convoy_add_raw(Ctx* c, uint64_t item, int count) {
    g_cthis.unused = 0;
    g_cthis.result = (uint64_t)(uintptr_t)&g_cresult;
    g_cresult = 0;
    g_centry.self = 0;
    g_centry.count = (uint16_t)count;
    g_centry.item = item;
    uint64_t args[2] = {(uint64_t)(uintptr_t)&g_cthis, (uint64_t)(uintptr_t)&g_centry};
    g_api->call_guest(c, g_fn(FN_CONVOY_ADD), args, 2);
}

static int convoy_add(Ctx* c, uint64_t item, int count) {
    if ((uint16_t)item < g_nitems && g_items[(uint16_t)item].stack) {
        uint64_t key = standing_item((uint16_t)item);
        if (!key) return -1;
        item = key;
    }
    g_cthis.unused = 0;
    g_cthis.result = (uint64_t)(uintptr_t)&g_cresult;
    g_cresult = 0;
    g_centry.self = 0;
    g_centry.count = (uint16_t)count;
    g_centry.item = item;
    uint64_t args[2] = {(uint64_t)(uintptr_t)&g_cthis, (uint64_t)(uintptr_t)&g_centry};
    int before = convoy_count((uint16_t)item);
    g_api->call_guest(c, g_fn(FN_CONVOY_ADD), args, 2);
    int after = convoy_count((uint16_t)item);
    return after - before;
}

/* the unit's item leaves it: cleared, slots packed, then the game's own refresh (as 0x6d49e8..0x6d4a40 does for a broken item) */
static void unit_drop(Ctx* c, uint64_t u, int slot) {
    gwr64(u + U_ITEMS + 8ull * slot, 0);
    uint64_t a0[3] = {u + U_ITEMS, 0, 6}, a1[3] = {u + U_ITEMS, 6, 24};
    g_api->call_guest(c, g_fn(FN_UNIT_PACK), a0, 3);
    g_api->call_guest(c, g_fn(FN_UNIT_PACK), a1, 3);
    volatile uint32_t* fl = (volatile uint32_t*)(u + U_FLAGS1A0);
    if (!(*fl & 0x10000000)) {
        *fl |= 0x10000000;
        call1(c, FN_REFRESH1, u);
        call1(c, FN_REFRESH2, u);
        call1(c, FN_REFRESH3, u);
        *fl &= ~0x10000000u;
    }
    call1(c, FN_REFRESH4, u);
}

static void run_inventory(Ctx* c, const Cmd* cmd, const uint64_t* units, const uint8_t* forces, int n) {
    if (!g_inv_ok || !g_nitems) { status("Inventory: not available in this build"); return; }
    uint64_t u = 0;
    uint8_t force = 9;
    for (int i = 0; i < n; i++) if (units[i] == cmd->unit) { u = units[i]; force = forces[i]; }
    if (cmd->op == C_CADD) {
        if (cmd->kind <= 0 || cmd->kind >= g_nitems) return;
        int got = 0;
        if (g_items[cmd->kind].stack) {
            got = convoy_add(c, new_item((uint32_t)cmd->kind), cmd->amount);
            if (got < 0) { status("Convoy: %s cannot be stored in the convoy", g_items[cmd->kind].name); return; }
        }
        else {
            int n = cmd->amount < convoy_free() ? cmd->amount : convoy_free();
            if (g_items[cmd->kind].use == 17)          /* weapon crates: each its own random roll */
                for (int k = 0; k < n; k++) got += convoy_add(c, new_item((uint32_t)cmd->kind), 1) > 0;
            else if (n > 0) got = convoy_add(c, new_item((uint32_t)cmd->kind), n);
        }
        if (got < cmd->amount) status("Convoy: added %d of %d %s (convoy full or at 999)", got, cmd->amount, g_items[cmd->kind].name);
        else status("Convoy: added %d %s", got, g_items[cmd->kind].name);
        return;
    }
    if (cmd->op == C_CADD_ALL) {
        int cat = cmd->kind, count = cmd->amount, kinds = 0, items = 0, skipped = 0;
        if (cat < 0 || cat >= N_CATS || count < 1) return;
        int free = convoy_free();
        for (int j = 0; j < g_ncat[cat]; j++) {
            int idx = g_cat[cat][j];
            if (g_items[idx].stack) {
                uint64_t key = standing_item((uint32_t)idx);
                if (!key) { skipped++; continue; }    /* no convoy entry for it */
                convoy_add_raw(c, key, count);
                kinds++;
                items += count;
            } else {
                int n = count < free ? count : free;
                if (n <= 0) { skipped++; continue; }
                if (g_items[idx].use == 17) for (int k = 0; k < n; k++) convoy_add_raw(c, new_item((uint32_t)idx), 1);
                else convoy_add_raw(c, new_item((uint32_t)idx), n);
                int left = convoy_free();
                items += free - left;
                kinds += free > left;
                free = left;
            }
        }
        if (skipped) status("Convoy: added %d %s (%d different); %d left out (convoy full, or not storable)", items, kCatNames[cat], kinds, skipped);
        else status("Convoy: added %d %s (%d different, %d of each; stacks stop at 999)", items, kCatNames[cat], kinds, count);
        return;
    }
    if (cmd->op == C_CREMOVE) {
        int cap = 0, done = 0;
        uint64_t ent = 0;
        uint64_t impl = convoy_impl(&cap, &ent);
        if (!impl || cmd->kind < 0 || cmd->kind >= convoy_total(impl, cap, ent)) return;
        int32_t old = (int32_t)grd32(g_base + OFF_CONVOY_SEL);
        for (int k = 0; k < cmd->amount; k++) {
            uint64_t e = ent + 12ull * (uint64_t)cmd->kind;
            if ((uint16_t)grd64(e + 4) != (uint16_t)cmd->extra || !grd16(e + 2)) break;
            *(volatile int32_t*)(g_base + OFF_CONVOY_SEL) = cmd->kind;
            g_api->call_guest(c, g_fn(FN_CONVOY_DEL), NULL, 0);
            done++;
        }
        *(volatile int32_t*)(g_base + OFF_CONVOY_SEL) = old;
        status("Convoy: took out %d %s", done, g_items[(uint16_t)cmd->extra].name);
        return;
    }
    if (!u) { status("Inventory: that unit is no longer listed"); return; }
    if (cmd->op == C_GIVE) {
        if (cmd->kind <= 0 || cmd->kind >= g_nitems) return;
        int got = 0;
        for (int k = 0; k < cmd->amount; k++) {
            uint64_t it = new_item((uint32_t)cmd->kind);
            uint8_t fl = (uint8_t)(it >> 24) & 0xfe;           /* as 0x8b6f10..0x8b6f4c */
            if ((1u << force) & 0xf1) fl &= 0xfc;
            g_item = (it & ~0xff000000ull) | (uint64_t)fl << 24;
            g_slot = -1;
            uint64_t args[4] = {u + U_ITEMS, (uint64_t)(uintptr_t)&g_slot, (uint64_t)(uintptr_t)&g_item, 0};
            if (!(g_api->call_guest(c, g_fn(FN_UNIT_ADD), args, 4) & 1) || g_slot < 0) break;
            uint64_t a2[3] = {u, (uint64_t)(uint32_t)g_slot, 1};
            g_api->call_guest(c, g_fn(FN_UNIT_GOT), a2, 3);
            got++;
        }
        if (!got) status("No room: the unit already carries 6 items (or 24 spells)");
        else status("Gave %d %s", got, g_items[cmd->kind].name);
        return;
    }
    int s0 = cmd->kind < 0 ? 0 : cmd->kind, s1 = cmd->kind < 0 ? N_SLOTS - 1 : cmd->kind;
    if (s0 >= N_SLOTS) return;
    if (cmd->op == C_UREPAIR) {
        int fixed = 0;
        for (int k = s0; k <= s1; k++) {
            volatile uint8_t* used = (volatile uint8_t*)(u + U_ITEMS + 8ull * k + 2);
            uint16_t idx = grd16(u + U_ITEMS + 8ull * k);
            if (!idx || (cmd->kind >= 0 && grd64(u + U_ITEMS + 8ull * k) != cmd->extra)) continue;
            if (*used) { *used = 0; fixed++; }
        }
        status("Repaired %d item(s)", fixed);
        return;
    }
    uint64_t it = grd64(u + U_ITEMS + 8ull * cmd->kind);
    if (!(uint16_t)it || it != cmd->extra) { status("Inventory: that slot changed, nothing done"); return; }
    if (cmd->op == C_UTOCONVOY) {
        if (convoy_add(c, it, 1) <= 0) { status("Convoy is full: %s stays with the unit", g_items[(uint16_t)it].name); return; }
        unit_drop(c, u, cmd->kind);
        status("Sent %s to the convoy", g_items[(uint16_t)it].name);
    } else {
        unit_drop(c, u, cmd->kind);
        status("Removed %s", g_items[(uint16_t)it].name);
    }
}

/* ---- abilities and classes (main thread, 2.1) ------------------------------------------------------------------------------ */
static uint32_t g_entry;             /* the skill entry the game's equip functions read */

/* the refresh the game's skill menu does after a change (0x15ef924..0x15ef934) */
static void skills_changed(Ctx* c, uint64_t u) {
    call1(c, FN_SKILLS, u);
    *(volatile uint16_t*)(u + U_FLAGS14) |= 1;
}

/* equips skill idx (from the learned list) with the game's own function for its kind; flag as the caller of the game uses it
 * (1 the skill menu, 0 the battle's learn step). 1 = equipped */
static int equip(Ctx* c, uint64_t u, uint16_t idx, int flag) {
    if (idx >= g_nskills) return 0;
    uint8_t kind = g_skills[idx].kind;
    if (kind != 1 && kind != 2) return 0;
    g_entry = idx;
    uint64_t a[3] = {u, (uint64_t)(uintptr_t)&g_entry, (uint64_t)flag};
    return (int)(g_api->call_guest(c, g_fn(kind == 1 ? FN_ABIL_ON : FN_ART_ON), a, 3) & 1);
}

/* what an EXP change newly taught (the learned list before vs after the game works it out again), equipped while slots are free,
 * as the battle's learn step (0x7ffde0 -> 0x800450) does: kind 1 / 2 only, the skill's own conditions holding */
static void learn_new(Ctx* c, uint64_t u, const uint16_t* before, int nb, int* learned, int* equipped) {
    if (!g_skill_ok || !g_nskills) return;
    call1(c, FN_SKILLS, u);
    uint16_t now[MAX_LEARNED], eq[MAX_EQUIP * 2];
    int n = skill_list(u + U_LEARNED, now, MAX_LEARNED);
    int ne = skill_list(u + U_ARTS, eq, MAX_EQUIP);
    ne += skill_list(u + U_ABILS, eq + ne, MAX_EQUIP);
    for (int i = 0; i < n; i++) {
        uint16_t idx = now[i];
        if (in_list(before, nb, idx) || idx >= g_nskills) continue;
        uint8_t kind = g_skills[idx].kind;
        if (kind != 1 && kind != 2) continue;
        (*learned)++;
        if (in_list(eq, ne, idx)) continue;
        uint64_t sd = skill_data(idx);
        uint64_t a[2] = {sd, u + U_SKILLCOND};
        if (!sd || !(g_api->call_guest(c, g_fn(FN_SKILL_COND), a, 2) & 1)) continue;
        if (equip(c, u, idx, 0)) (*equipped)++;
    }
    if (*equipped) *(volatile uint16_t*)(u + U_FLAGS14) |= 1;
}

/* the game's class change menu check (0x16e7e40 reads the item's unit and class) */
static int class_ok(Ctx* c, uint64_t u, uint64_t job) {
    g_fake_item.unit = u;
    g_fake_item.job = job;
    uint64_t a = (uint64_t)(uintptr_t)&g_fake_item;
    return (int)(g_api->call_guest(c, g_fn(FN_CLASS_OK), &a, 1) & 1);
}

static int job_listed(uint64_t job) {
    uint64_t b = grd64(g_base + OFF_JOBLIST), e = grd64(g_base + OFF_JOBLIST + 8);
    if (!b || e <= b || (e - b) / 8 > 4096) return 0;
    for (uint64_t p = b; p < e; p += 8) if (grd64(p) == job) return 1;
    return 0;
}

/* ---- qualify (2.2) ----------------------------------------------------------------------------------------------------------
 * What passing a class trial does, without the trial: the game's own step 0x96be30(0, unit, job) (as ProcClassTrialSeq 0x8bffb8:
 * the class and the current class marked qualified, the "returned" mark cleared, stats raised to the class minimums), after the
 * item a class keeps is used up the way the trial uses it (0x8bff3c: from the unit's items with 0x6df990, else one from the convoy).
 * The Divine classes and Dancer each have one unique item and the return flag (+0x1f9): the game gives that item back when the
 * qualification is returned at the temple (0x8c1b60) or the unit leaves the army (0x96c784), and that single item is what keeps
 * each of those classes to one unit. So for them the item is required and used up, and a class another unit holds is refused.
 * The licenses of the other classes are not taken (they are bought; nothing gives them back). */
static uint64_t job_base(uint64_t j) { return j ? grd64(grd64(j + 0x18) + 0x450) : 0; }

/* the unit's class EXP slot for class j (indexed by its base class, as 0x96afa0 reads it); -1 when there is none */
static int cslot(uint64_t u, uint64_t j) {
    uint64_t k = job_base(j);
    if (!k) return -1;
    uint64_t b = grd64(u + U_CLASSEXP), e = grd64(u + U_CLASSEXP + 8);
    uint32_t i = grd16(k + J_INDEX);
    if (!b || e < b || i >= (e - b) / 2) return -1;
    return grd16(b + 2ull * i);
}

/* the class change menu's "not possible" test (bit 0 of 0x96afa0, 0x96afd8..0x96b034 and the barred list at 0x96b358; checked
 * against the game's code on 2,000 random cases in emu_qualify.py): a class the game never lets this character have */
static int qualify_base_ok(uint64_t u, uint64_t j) {
    int f = (int8_t)grd8(j + J_FAIL);
    if (!f || job_base(j) != j) return 0;
    if (f >= 0 && !grd64(j + J_ITEM)) return 0;
    uint64_t p = grd64(u + U_PERSON);
    if (!p) return 0;
    int sex = grd8(p + P_SEX);
    if (sex == 3) { int us = grd8(u + U_SEX); sex = us > 1 ? us : 1; }
    int js = grd8(j + J_SEX);
    if (js && js != sex) return 0;
    if (!(grd8(p + P_FLAGS31) & 2)) return 0;
    uint64_t lst = grd64(j + J_BARRED);
    int n = grd16(j + J_BARRED_N);
    for (int i = 0; lst && i < n && i < 4096; i++) if (grd64(lst + 16ull * i + 8) == p) return 0;
    return 1;
}

/* the class keeps its item: one unique item, given back when the qualification goes (0x96c814: +0x1f9 and +0x1e0) */
static int keeps_item(uint64_t j) { return grd8(j + J_RETURN) && grd64(j + J_ITEM); }

/* u holds class j and so its item, as 0x96c784 decides what to give back (in it or qualified, not yet returned). The real class
 * counts during a temporary class too (the game skips it then; counting it can only refuse more) */
static int holds(uint64_t u, uint64_t j) {
    int s = cslot(u, j);
    if (s < 0 || (s & CS_RETURNED)) return 0;
    if (job_base(grd64(u + U_JOB)) == j || (int8_t)grd8(j + J_FAIL) < 0) return 1;
    return (s & CS_QUALIFIED) != 0;
}

/* the highest tier the trial menu lets this unit try: max(story, the unit's own highest class) (0x96b230..0x96b258, 0x801f80) */
static int tier_cap(Ctx* c, uint64_t u) {
    int t = (int)(g_api->call_guest(c, g_fn(FN_TIER_OPEN), NULL, 0) & 0xff), own = 0;
    if (!grd64(u + U_TEMPJOB)) { uint64_t k = job_base(grd64(u + U_JOB)); if (k) own = grd8(k + J_TIER); }
    uint64_t b = grd64(g_base + OFF_JOBLIST), e = grd64(g_base + OFF_JOBLIST + 8);
    for (uint64_t p = b; b && e > b && (e - b) / 8 <= 4096 && p < e; p += 8) {
        uint64_t j = grd64(p);
        if (!j || job_base(j) != j) continue;
        int s = cslot(u, j);
        if (s >= 0 && (s & CS_QUALIFIED) && grd8(j + J_TIER) > own) own = grd8(j + J_TIER);
    }
    return t > own ? t : own;
}

static int is_guest(Ctx* c, uint64_t u) {
    g_entry = grd32(g_base + OFF_SID_GUEST) & 0xfff;
    uint64_t a[2] = {u + U_ACTIVE, (uint64_t)(uintptr_t)&g_entry};
    return (int)(g_api->call_guest(c, g_fn(FN_HAS_SKILL), a, 2) & 1);
}

static int unit_count(uint64_t u, uint16_t idx) {
    int n = 0;
    for (int k = 0; k < N_SLOTS; k++) n += grd16(u + U_ITEMS + 8ull * k) == idx;
    return n;
}

/* another army unit holding class j: its name in out, 1 */
static int holder(uint64_t u, uint64_t j, char* out, size_t n) {
    uint64_t units[MAX_UNITS];
    uint8_t forces[MAX_UNITS];
    int m = walk_units(units, forces, MAX_UNITS);
    for (int i = 0; i < m; i++) {
        if (units[i] == u || !holds(units[i], j)) continue;
        data_name(grd64(units[i] + U_PERSON), 1, out, n);
        return 1;
    }
    return 0;
}

/* a class the unit could qualify for: one the game allows the character, not its current class, not qualified already */
static int qual_candidate(uint64_t u, uint64_t j) {
    if (!qualify_base_ok(u, j) || job_base(grd64(u + U_JOB)) == j) return 0;
    int s = cslot(u, j);
    return s >= 0 && (s & (CS_QUALIFIED | CS_RETURNED)) != CS_QUALIFIED;
}

static void class_list(Ctx* c, uint64_t u) {
    ClassList* l = &g_cls_build;
    memset(l, 0, sizeof *l);
    l->unit = u;
    uint64_t b = grd64(g_base + OFF_JOBLIST), e = grd64(g_base + OFF_JOBLIST + 8);
    if (b && e > b && (e - b) / 8 <= 4096 && !grd64(u + U_TEMPJOB)) {
        if (g_qual_ok) { l->tier_cap = tier_cap(c, u); l->guest = is_guest(c, u); }
        for (uint64_t p = b; p < e; p += 8) {
            uint64_t j = grd64(p);
            if (!j || !mapped(j, 0x230)) continue;
            if (class_ok(c, u, j)) {
                if (l->n >= MAX_CLASSES) continue;
                ClassOpt* o = &l->o[l->n++];
                o->job = j;
                data_name(j, 0, o->name, sizeof o->name);
                cstr(grd64(j + D_ID), o->jid, sizeof o->jid);
                o->tier = grd8(j + J_TIER);
                continue;
            }
            if (!g_qual_ok || !qual_candidate(u, j) || l->nq >= MAX_CLASSES) { l->others++; continue; }
            QualOpt* q = &l->q[l->nq++];
            q->job = j;
            data_name(j, 0, q->name, sizeof q->name);
            cstr(grd64(j + D_ID), q->jid, sizeof q->jid);
            q->tier = grd8(j + J_TIER);
            q->locked = q->tier > l->tier_cap;
            if (keeps_item(j)) {
                uint64_t it = grd64(j + J_ITEM);
                q->item = grd16(it + 0x10);
                data_name(it, 2, q->item_name, sizeof q->item_name);
                int cv = convoy_count(q->item);
                q->have = (int16_t)(unit_count(u, q->item) + (cv > 0 ? cv : 0));
                holder(u, j, q->holder, sizeof q->holder);
            }
        }
    }
    l->ready = 1;
    AcquireSRWLockExclusive(&g_lock);
    memcpy(&g_cls, l, sizeof *l);
    ReleaseSRWLockExclusive(&g_lock);
}

/* uses up one item idx the way the trial does (0x8bff3c..0x8bff5c, else the convoy at 0x8c0038): 1 from the unit, 2 from the
 * convoy, 0 none found */
static int use_trial_item(Ctx* c, uint64_t u, uint16_t idx) {
    int had = unit_count(u, idx);
    for (int k = 0; k < N_SLOTS; k++) {
        if (grd16(u + U_ITEMS + 8ull * k) != idx) continue;
        uint64_t a[2] = {u, (uint64_t)k};
        g_api->call_guest(c, g_fn(FN_ITEM_USE), a, 2);
        return unit_count(u, idx) < had ? 1 : 0;
    }
    int cap = 0;
    uint64_t ent = 0, impl = convoy_impl(&cap, &ent);
    if (!impl) return 0;
    int all = convoy_total(impl, cap, ent), before = convoy_count(idx);
    for (int i = 0; i < all; i++) {
        uint64_t en = ent + 12ull * i;
        if (grd16(en + 4) != idx || !grd16(en + 2)) continue;
        int32_t old = (int32_t)grd32(g_base + OFF_CONVOY_SEL);
        *(volatile int32_t*)(g_base + OFF_CONVOY_SEL) = i;
        g_api->call_guest(c, g_fn(FN_CONVOY_DEL), NULL, 0);
        *(volatile int32_t*)(g_base + OFF_CONVOY_SEL) = old;
        return convoy_count(idx) < before ? 2 : 0;
    }
    return 0;
}

static void qualify(Ctx* c, uint64_t u, uint64_t job, const char* who) {
    char name[48], iname[48], other[48];
    if (!g_qual_ok) { status("Qualify: not available in this build"); return; }
    if (grd64(u + U_TEMPJOB)) { status("%s is in a temporary class: no qualifying now", who); return; }
    if (!job || !job_listed(job)) { status("Qualify: that class is not in the game's list"); return; }
    data_name(job, 0, name, sizeof name);
    if (class_ok(c, u, job)) { status("%s can already change to %s", who, name); class_list(c, u); return; }
    if (job_base(grd64(u + U_JOB)) == job) { status("%s is a %s already", who, name); return; }
    if (!qualify_base_ok(u, job)) { status("Qualify: the game never lets %s be a %s (class, sex or character rule)", who, name); return; }
    int s = cslot(u, job);
    if (s < 0) { status("Qualify: %s has no class record for %s", who, name); return; }
    if ((s & (CS_QUALIFIED | CS_RETURNED)) == CS_QUALIFIED) { status("%s is qualified for %s already", who, name); return; }
    int took = 0;
    uint16_t item = 0;
    if (keeps_item(job)) {
        uint64_t it = grd64(job + J_ITEM);
        item = grd16(it + 0x10);
        data_name(it, 2, iname, sizeof iname);
        if (is_guest(c, u)) {
            status("%s is a guest: the game would not give the %s back when they leave, so no %s here", who, iname, name);
            return;
        }
        if (holder(u, job, other, sizeof other)) {
            status("%s already holds %s (one %s, one unit). Return it at the temple first", other, name, iname);
            return;
        }
        if (!g_inv_ok) { status("Qualify for %s needs the inventory code, which is off in this build", name); return; }
        took = use_trial_item(c, u, item);
        if (!took) { status("Qualify for %s needs the %s: %s and the convoy have none", name, iname, who); class_list(c, u); return; }
    }
    int16_t before[9], after[9];
    memcpy(before, (const void*)(uintptr_t)(u + U_STATBONUS), sizeof before);
    uint64_t a[3] = {0, u, job};
    g_api->call_guest(c, g_fn(FN_CLASS_SET), a, 3);
    s = cslot(u, job);
    if (s < 0 || (s & (CS_QUALIFIED | CS_RETURNED)) != CS_QUALIFIED) {
        int back = took ? convoy_add(c, new_item(item), 1) > 0 : 0;
        status("Qualify for %s: the game did not mark it%s", name, !took ? "" : back ? " (the item went back to the convoy)" : " (the item could not be put back: convoy full)");
        class_list(c, u);
        return;
    }
    memcpy(after, (const void*)(uintptr_t)(u + U_STATBONUS), sizeof after);
    int raised = 0;
    for (int k = 0; k < 9; k++) raised += after[k] != before[k];
    char extra[96] = "";
    if (raised) snprintf(extra, sizeof extra, ", %d stat%s raised to the class minimums", raised, raised == 1 ? "" : "s");
    int ok = class_ok(c, u, job);
    status("%s qualified for %s%s%s%s%s", who, name, took ? (took == 1 ? " (used their " : " (used the convoy's ") : "", took ? iname : "",
           took ? ")" : "", extra);
    if (!ok) logf_(1, "qualified for %s but the class change menu does not offer it", name);
    class_list(c, u);
}

/* ---- stats (main thread, 2.4) ------------------------------------------------------------------------------------------- */
/* sets stat k to want (held at 0..cap) by changing the level-up field the stat formula adds; 1 = reached */
static int stat_set1(Ctx* c, uint64_t u, int k, int want) {
    int cap = stat_cap(c, u, k);
    if (want < 0) want = cap;
    if (want > cap) want = cap;
    if (want < 0) want = 0;
    uint64_t mp = grd64(g_base + OFF_STATMAP + 8ull * (grd8(u + U_STATMODE) & 3));
    int f = mp ? grd8(mp + k) : k;
    if (f >= N_STATS) return 0;
    volatile int16_t* g = (volatile int16_t*)(uintptr_t)(u + U_STATBONUS + 2 * f);
    int old_hp = k == 0 ? stat_get(c, u, 0, 1) : 0;
    if (stat_get(c, u, k, 0) != want) {
        /* the stat only grows with the field and is held at 0 and at the cap, so the smallest field that reaches want is found
         * by halving -255..255 (the range the game's level-up keeps, 0x6ea170); this also works for a stat held at a lower cap */
        int lo = -255, hi = 255, keep = *g;
        while (lo < hi) {
            int mid = lo + (hi - lo) / 2;
            *g = (int16_t)mid;
            if (stat_get(c, u, k, 0) >= want) hi = mid; else lo = mid + 1;
        }
        *g = (int16_t)lo;
        if (stat_get(c, u, k, 0) != want) *g = (int16_t)keep;
    }
    if (k == 0) {                                /* max HP changed: current HP follows, as after a level up (0x6e2770) */
        int now = stat_get(c, u, 0, 1), d = now - old_hp;
        volatile int16_t* hp = (volatile int16_t*)(uintptr_t)(u + U_HP);
        volatile int16_t* hp2 = (volatile int16_t*)(uintptr_t)(u + U_HP2);
        int t = *hp + (d > 0 ? d : 0);
        if (d > 0 && *hp2 && *hp2 != t) *hp2 = 0;
        if (t > now) t = now;
        if (t < 0) t = 0;
        *hp = (int16_t)t;
    }
    return stat_get(c, u, k, 0) == want;
}

static void run_stat(Ctx* c, const Cmd* cmd, const uint64_t* units, int n) {
    if (!g_stat_ok) { status("Stats: not available in this build"); return; }
    uint64_t u = 0;
    for (int i = 0; i < n; i++) if (units[i] == cmd->unit) u = units[i];
    if (!u) { status("That unit is no longer listed"); return; }
    char who[48];
    data_name(grd64(u + U_PERSON), 1, who, sizeof who);
    if (foes_loaded()) { status("Not during a battle: change stats between battles"); return; }
    if (!grd64(u + U_JOB) && !grd64(u + U_TEMPJOB)) { status("%s has no class: stats cannot be worked out", who); return; }
    if (cmd->kind < -1 || cmd->kind >= N_STATS) return;
    int k0 = cmd->kind < 0 ? 0 : cmd->kind, k1 = cmd->kind < 0 ? N_STATS - 1 : cmd->kind, ok = 0;
    for (int k = k0; k <= k1; k++) ok += stat_set1(c, u, k, cmd->amount);
    if (cmd->kind < 0) status("%s: every stat at its cap%s", who, ok == N_STATS ? "" : " (some could not get there)");
    else {
        int now = stat_get(c, u, cmd->kind, 0), cap = stat_cap(c, u, cmd->kind);
        status(ok ? "%s: %s is now %d (cap %d)" : "%s: %s is %d, not what was asked (cap %d)", who, kStatNames[cmd->kind], now, cap);
    }
}

/* ---- supports (main thread, 2.5) ----------------------------------------------------------------------------------------- */
static void commas(char* out, size_t n, long long v);
static int sup_target(const SupCtx* x, int cur, int level, int amount) {
    int last = (int)x->th[x->nth - 1];
    if (amount == SUP_MAX) return last;
    if (amount == SUP_NEXT) return level >= 1 && level < (int)x->nth ? (int)x->th[level] : cur;
    long long t = (long long)cur + (amount > 0 ? amount : 0);
    return t > last ? last : (int)t;
}

static void run_support(Ctx* c, const Cmd* cmd, const uint64_t* units, int n) {
    if (!g_sup_ok) { status("Supports: not available in this build"); return; }
    if (cmd->amount == 0 || cmd->amount < SUP_MAX) return;
    uint64_t u = 0;
    int ui = -1;
    for (int i = 0; i < n; i++) if (cmd->unit && units[i] == cmd->unit) { u = units[i]; ui = i; }
    if (cmd->unit && !u) { status("That unit is no longer listed"); return; }
    if (foes_loaded()) { status("Not during a battle: change supports between battles"); return; }
    SupCtx x;
    if (!sup_ctx(&x)) { status("Supports: the game's support data is not loaded"); return; }
    static uint64_t rec[MAX_UNITS];
    for (int i = 0; i < n; i++) rec[i] = sup_record(units[i]);
    char who[48] = "", other[48] = "";
    if (u) {
        data_name(grd64(u + U_PERSON), 1, who, sizeof who);
        if (!rec[ui]) { status("%s has no supports", who); return; }
    }
    if (u && cmd->kind >= 0) {                   /* one support */
        if ((uint32_t)cmd->kind >= x.count) { status("Supports: that support changed, nothing done"); return; }
        uint64_t p = x.pairs + (uint64_t)cmd->kind * SUP_PAIR;
        uint64_t ra = grd64(p + 0x18), rb = grd64(p + 0x20), mate = ra == rec[ui] ? rb : rb == rec[ui] ? ra : 0;
        int pi = -1;
        for (int i = 0; i < n && mate; i++) if (rec[i] == mate && i != ui) pi = i;
        if (!grd8(p + 0xa) || !mate || mate != cmd->extra || pi < 0) { status("Supports: that support changed, nothing done"); return; }
        data_name(grd64(units[pi] + U_PERSON), 1, other, sizeof other);
        int p0 = grd16(p + 0xc), l0 = grd8(p + 0xb), top = (int)x.th[x.nth - 1];
        if (p0 >= top) { status("%s & %s: already at the top support level (Lv %d)", who, other, l0); return; }
        int got = sup_reach(c, &x, p, sup_target(&x, p0, l0, cmd->amount));
        int p1 = grd16(p + 0xc), l1 = grd8(p + 0xb);
        char a[32];
        commas(a, sizeof a, p1);
        if (got <= 0) status("%s & %s: the game holds this support at Lv %d for now (%s points); battles could not raise it either", who, other, l1, a);
        else if (l1 > l0) status("%s & %s: support Lv %d -> %d (%s points)", who, other, l0, l1, a);
        else status("%s & %s: +%d support points (Lv %d, %s points)", who, other, got, l1, a);
        return;
    }
    /* every support of the unit (or of everyone) with a listed partner */
    int raised = 0, levels = 0, held = 0, top_n = 0, pairs = 0;
    for (uint32_t q = 0; q < x.count; q++) {
        uint64_t p = x.pairs + (uint64_t)q * SUP_PAIR;
        if (!grd8(p + 0xa)) continue;
        uint64_t ra = grd64(p + 0x18), rb = grd64(p + 0x20);
        if (!ra || !rb || ra == rb) continue;
        if (u && ra != rec[ui] && rb != rec[ui]) continue;
        int ia = -1, ib = -1;
        for (int i = 0; i < n; i++) { if (rec[i] == ra && ia < 0) ia = i; if (rec[i] == rb && ib < 0) ib = i; }
        if (ia < 0 || ib < 0) continue;
        pairs++;
        int p0 = grd16(p + 0xc), l0 = grd8(p + 0xb);
        if (p0 >= (int)x.th[x.nth - 1]) { top_n++; continue; }
        int got = sup_reach(c, &x, p, sup_target(&x, p0, l0, cmd->amount));
        if (got > 0) { raised++; levels += grd8(p + 0xb) - l0; } else held++;
    }
    char head[64];
    snprintf(head, sizeof head, "%s", u ? who : "Everyone");
    if (!pairs) { status("%s: no supports with listed units", head); return; }
    status("%s: %d support(s) raised (%d level(s) in all)%s%.0d%s%s%.0d%s", head, raised, levels,
           held ? "; " : "", held, held ? " held by the game at their level for now" : "",
           top_n ? "; " : "", top_n, top_n ? " already at the top level" : "");
}

/* ---- mounts (main thread, 2.3) -------------------------------------------------------------------------------------------- */
static uint8_t g_newride[64] __attribute__((aligned(16)));   /* the UnitRide 0x93caa0 builds (no heap: empty map and name) */

static uint64_t ride_pool(void) { return grd64(grd64(g_base + OFF_RIDEPOOL) + 8); }

/* the pool record the unit rides (its owner byte), -1 none */
static int owned_record(uint64_t recs, uint8_t uid) {
    for (int i = 0; uid && i < RIDE_MAX; i++) if (grd8(recs + 64ull * i) && grd8(recs + 64ull * i + 3) == uid) return i;
    return -1;
}

static void run_ride(Ctx* c, const Cmd* cmd, const uint64_t* units, const uint8_t* forces, int n) {
    if (!g_ride_ok || !g_nrides) { status("Mounts: not available in this build"); return; }
    uint64_t u = 0;
    uint8_t force = 9;
    for (int i = 0; i < n; i++) if (units[i] == cmd->unit) { u = units[i]; force = forces[i]; }
    if (!u) { status("That unit is no longer listed"); return; }
    char who[48];
    data_name(grd64(u + U_PERSON), 1, who, sizeof who);
    if (foes_loaded()) { status("Not during a battle: change mounts between battles"); return; }
    if (force != 0 && force != 4 && force != 7) { status("%s is not in the army: the game keeps no mount for them", who); return; }
    if (is_guest(c, u)) { status("%s is a guest: the game takes a guest's mount away", who); return; }
    uint8_t kind = ride_kind(u);
    if (!kind) { status("%s's class does not ride an animal%s", who, grd64(u + U_TEMPJOB) ? " (temporary class)" : ""); return; }
    uint64_t pool = ride_pool(), recs = pool ? grd64(pool + 0x78) : 0;
    uint8_t uid = grd8(u + U_ID);
    if (!recs || !mapped(recs, 64ull * RIDE_MAX) || !uid) { status("Mounts: the game's ride pool is not loaded"); return; }
    if (cmd->op == C_RIDE_SET) {
        int idx = cmd->kind;
        if (idx < 0 || idx >= RIDE_MAX) return;
        uint64_t r = recs + 64ull * idx;
        uint8_t rd = grd8(r);
        if (!rd || rd != (uint8_t)cmd->extra || rd >= g_nrides) { status("Mounts: that mount changed, nothing done"); return; }
        if (grd8(r + 3) == uid) { status("%s already rides that %s", who, g_rides[rd].name); return; }
        if (grd8(r + 3)) { status("Mounts: another unit rides that %s now", g_rides[rd].name); return; }
        if (g_rides[rd].kind != kind) { status("%s's class rides a %s, not a %s", who, kRideKinds[kind < 6 ? kind : 0], g_rides[rd].name); return; }
        uint64_t a[3] = {pool, u, (uint64_t)idx};
        g_api->call_guest(c, g_fn(FN_RIDE_EQUIP), a, 3);
        if (grd8(r + 3) == uid && grd8(u + U_RIDE) == rd) status("%s now rides the %s", who, g_rides[rd].name);
        else status("Mounts: the game did not change %s's mount", who);
        return;
    }
    /* C_RIDE_NEW: a new animal, as capture makes one, added to the pool by the game (0x9480e0) */
    int rd = cmd->kind;
    uint64_t d = ride_data((uint32_t)rd);
    if (!d || rd >= g_nrides) return;
    const RideInfo* ri = &g_rides[rd];
    if (ri->kind != kind) { status("%s's class rides a %s, not a %s", who, kRideKinds[kind < 6 ? kind : 0], ri->name); return; }
    if (ri->unique || !ri->grows) { status("Mounts: the %s cannot be made here (a unique mount or a class default)", ri->name); return; }
    int count = (int)grd32(pool + 0x90);
    if (count >= RIDE_MAX) { status("Mounts: the army already has %d mounts (the game's limit)", RIDE_MAX); return; }
    int old = owned_record(recs, uid);
    uint64_t a2[2] = {pool, u};
    g_api->call_guest(c, g_fn(FN_RIDE_OFF), a2, 2);
    uint64_t a3[2] = {(uint64_t)(uintptr_t)g_newride, d};
    g_api->call_guest(c, g_fn(FN_RIDE_NEW), a3, 2);
    uint64_t a4[2] = {u, (uint64_t)(uintptr_t)g_newride};
    g_api->call_guest(c, g_fn(FN_RIDE_SET), a4, 2);
    g_api->call_guest(c, g_fn(FN_RIDE_SYNC), a2, 2);
    int now = owned_record(recs, uid);
    if (now >= 0 && now != old && grd8(recs + 64ull * now) == rd && grd8(u + U_RIDE) == rd) {
        status("%s now rides a new %s (the army has %d mounts)", who, ri->name, (int)grd32(pool + 0x90));
        return;
    }
    if (old >= 0) { uint64_t a5[3] = {pool, u, (uint64_t)old}; g_api->call_guest(c, g_fn(FN_RIDE_EQUIP), a5, 3); }
    status("Mounts: the game did not add the %s; %s keeps the old mount", ri->name, who);
}

static void run_skills(Ctx* c, const Cmd* cmd, const uint64_t* units, int n) {
    if (!g_skill_ok || !g_nskills) { status("Abilities and classes: not available in this build"); return; }
    uint64_t u = 0;
    for (int i = 0; i < n; i++) if (units[i] == cmd->unit) u = units[i];
    if (!u) { status("That unit is no longer listed"); return; }
    char who[48];
    data_name(grd64(u + U_PERSON), 1, who, sizeof who);
    if (cmd->op == C_CLASS_LIST) { class_list(c, u); return; }
    if (foes_loaded()) { status("Not during a battle: change abilities and classes between battles"); return; }
    if (cmd->op == C_CLASS_QUALIFY) { qualify(c, u, cmd->extra, who); return; }
    if (cmd->op == C_CLASS_SET) {
        uint64_t job = cmd->extra;
        char name[48];
        if (grd64(u + U_TEMPJOB)) { status("%s is in a temporary class: no class change now", who); return; }
        if (!job || !job_listed(job)) { status("Class change: that class is not in the game's list"); return; }
        data_name(job, 0, name, sizeof name);
        if (!class_ok(c, u, job)) { status("Class change: the game does not let %s become a %s now", who, name); class_list(c, u); return; }
        uint64_t a[3] = {1, u, job};
        g_api->call_guest(c, g_fn(FN_CLASS_SET), a, 3);
        if (grd64(u + U_JOB) == job) status("%s is now a %s", who, name);
        else status("Class change to %s: the game did not change it", name);
        class_list(c, u);
        return;
    }
    uint16_t idx = (uint16_t)cmd->kind;
    if (!idx || idx >= g_nskills) return;
    const char* sk = g_skills[idx].name;
    uint8_t kind = g_skills[idx].kind;
    if (cmd->op == C_SKILL_OFF) {
        uint16_t eq[MAX_EQUIP];
        int ne = skill_list(u + (kind == 1 ? U_ABILS : U_ARTS), eq, MAX_EQUIP);
        if ((kind != 1 && kind != 2) || !in_list(eq, ne, idx)) { status("%s: %s is not equipped", who, sk); return; }
        g_entry = idx;
        uint64_t a[2] = {u, (uint64_t)(uintptr_t)&g_entry};
        g_api->call_guest(c, g_fn(kind == 1 ? FN_ABIL_OFF : FN_ART_OFF), a, 2);
        skills_changed(c, u);
        ne = skill_list(u + (kind == 1 ? U_ABILS : U_ARTS), eq, MAX_EQUIP);
        status(in_list(eq, ne, idx) ? "%s: %s could not be taken off" : "%s: took off %s", who, sk);
        return;
    }
    uint16_t learned[MAX_LEARNED];
    int nl = skill_list(u + U_LEARNED, learned, MAX_LEARNED);
    if (!in_list(learned, nl, idx)) { status("%s has not learned %s", who, sk); return; }
    if (kind != 1 && kind != 2) { status("%s: %s is always on, it is not equipped", who, sk); return; }
    uint64_t sd = skill_data(idx);
    uint64_t ca[2] = {sd, u + U_SKILLCOND};
    if (!sd || !(g_api->call_guest(c, g_fn(FN_SKILL_COND), ca, 2) & 1)) { status("%s: %s cannot be equipped now (its conditions)", who, sk); return; }
    if (!equip(c, u, idx, 1)) {
        status("%s: no free %s slot, or %s is already equipped", who, kind == 1 ? "ability" : "combat art", sk);
        return;
    }
    skills_changed(c, u);
    status("%s: equipped %s", who, sk);
}

/* ---- free time (main thread) --------------------------------------------------------------------------------------------- */
static GDate g_newtime;              /* the argument 0x870760 reads */

/* rewinds the clock by cmd->amount minutes, not below the earliest time seen in this free time unless cmd->kind is 1 */
static void run_time(Ctx* c, const Cmd* cmd) {
    uint64_t clk = g_time_ok ? grd64(g_base + OFF_CLOCK) : 0;
    if (!clk || !mapped(clk + 8, 0x18)) { status("Free time: no clock right now"); return; }
    GDate now, dl;
    memcpy(&now, (const void*)(uintptr_t)(clk + 8), sizeof now);
    memcpy(&dl, (const void*)(uintptr_t)(clk + 0x14), sizeof dl);
    int64_t t = g_secs(now);
    if (t < 0 || g_secs(dl) < 0) { status("Free time: not in free time right now (no deadline)"); return; }
    int64_t want = t - (int64_t)cmd->amount * 60;
    AcquireSRWLockShared(&g_lock);
    GDate floor = g_view.floor;
    int floor_ok = g_view.floor_ok;
    ReleaseSRWLockShared(&g_lock);
    if (cmd->kind != 1 && floor_ok && g_secs(floor) >= 0 && want < g_secs(floor)) want = g_secs(floor);
    if (want >= t) { status("Free time: already at the start of this free time (tick \"past the start\" to go further)"); return; }
    g_newtime = g_from_secs(want);
    uint64_t args[2] = {clk, (uint64_t)(uintptr_t)&g_newtime};
    g_api->call_guest(c, g_fn(FN_SET_TIME), args, 2);
    GDate after;
    memcpy(&after, (const void*)(uintptr_t)(clk + 8), sizeof after);
    int64_t back = (t - g_secs(after)) / 60;
    status("Free time: clock turned back %lld h %02lld min, now %d-%02d-%02d %02d:%02d", (long long)(back / 60), (long long)(back % 60),
           after.y, after.mo, after.d, after.h, after.mi);
}

static void run(Ctx* c, const Cmd* cmd) {
    if (cmd->op == C_GOLD_SET || cmd->op == C_GOLD_ADD) {
        uint64_t game = grd64(g_base + OFF_GAME);
        if (!game || !mapped(game + 0x48, 4)) { status("Gold: no game loaded"); return; }
        volatile int32_t* gold = (volatile int32_t*)(game + 0x48);
        int64_t v = cmd->op == C_GOLD_SET ? cmd->amount : (int64_t)*gold + cmd->amount;
        if (v < 0) v = 0;
        if (v > GOLD_MAX) v = GOLD_MAX;
        *gold = (int32_t)v;
        status("Gold is now %d", (int)v);
        return;
    }
    uint64_t units[MAX_UNITS];
    uint8_t forces[MAX_UNITS];
    int n = walk_units(units, forces, MAX_UNITS);
    if (cmd->op == C_TIME_BACK) { run_time(c, cmd); return; }
    if (cmd->op == C_STAT_SET) { run_stat(c, cmd, units, n < 0 ? 0 : n); return; }
    if (cmd->op == C_SUP_ADD) { run_support(c, cmd, units, n < 0 ? 0 : n); return; }
    if (cmd->op >= C_RIDE_SET) { run_ride(c, cmd, units, forces, n < 0 ? 0 : n); return; }
    if (cmd->op >= C_SKILL_ON) { run_skills(c, cmd, units, n < 0 ? 0 : n); return; }
    if (cmd->op >= C_GIVE) { run_inventory(c, cmd, units, forces, n < 0 ? 0 : n); return; }
    if (n <= 0) { status("No units loaded"); return; }
    U32Vec lv = vec32(g_base + OFF_LVTAB), rk = vec32(g_base + OFF_RKTAB);
    uint32_t rk_n = rk.n < 12 ? rk.n : 12;
    int max_level = lv.n < 99 ? (int)lv.n : 99;
    int done = 0, levels = 0, learned = 0, equipped = 0;
    for (int i = 0; i < n; i++) {
        uint64_t u = units[i];
        if (cmd->unit && cmd->unit != u) continue;
        uint16_t before[MAX_LEARNED];
        int nb = g_skill_ok && g_nskills ? skill_list(u + U_LEARNED, before, MAX_LEARNED) : 0;
        int done0 = done;
        switch (cmd->op) {
        case C_LEVELS: {
            int cur = grd8(u + U_LEVEL), to = cur + cmd->amount;
            if (to > max_level) to = max_level;
            if (to <= cur || !lv.n) break;
            int64_t need = (int64_t)vat(lv, (uint32_t)(to - 1)) - grd32(u + U_EXP);
            if (need <= 0) break;
            levels += apply(c, u, (int)need, 0, -1, 0);
            done++;
            break;
        }
        case C_EXP:
            levels += apply(c, u, cmd->amount, 0, -1, 0);
            done++;
            break;
        case C_CLASSEXP:
            if (grd64(u + U_TEMPJOB) || !classexp_job(u, NULL)) break;
            apply(c, u, 0, cmd->amount, -1, 0);
            done++;
            break;
        case C_TRACK:
        case C_TRACK_NEXT: {
            int k0 = cmd->kind < 0 ? 0 : cmd->kind, k1 = cmd->kind < 0 ? N_TRACKS - 1 : cmd->kind;
            for (int k = k0; k <= k1; k++) {
                int amt = cmd->amount;
                if (cmd->op == C_TRACK_NEXT) {
                    uint32_t x = grd16(u + U_TRACK_EXP + 2 * k), next = next_threshold(rk, rk_n, x);
                    if (!next) continue;
                    amt = (int)(next - x);
                }
                apply(c, u, 0, 0, k, amt);
            }
            done++;
            break;
        }
        }
        if (done > done0) learn_new(c, u, before, nb, &learned, &equipped);
    }
    static const char* const what[] = {"", "", "Levels", "EXP", "Class EXP", "Rank EXP", "Next rank"};
    char more[112] = "";
    if (learned)
        snprintf(more, sizeof more, "; %d new abilit%s learned, %s", learned, learned == 1 ? "y" : "ies",
                 equipped == learned ? "equipped" : equipped ? "some equipped (no free slot for the rest)" : "not equipped (no free slot)");
    if (cmd->unit && !done) status("%s: nothing to change for that unit", what[cmd->op]);
    else if (levels) status("%s: %d unit(s) changed, %d level-up(s)%s", what[cmd->op], done, levels, more);
    else status("%s: %d unit(s) changed%s", what[cmd->op], done, more);
}

static void on_frame(Ctx* c, void* user) {
    (void)user;
    Cmd local[QN];
    int n;
    AcquireSRWLockExclusive(&g_lock);
    n = g_qn;
    memcpy(local, g_q, sizeof(Cmd) * (size_t)n);
    g_qn = 0;
    ReleaseSRWLockExclusive(&g_lock);
    for (int i = 0; i < n; i++) run(c, &local[i]);
    if (g_inv_ok && !g_nitems) {         /* the item table exists once a game is loaded */
        static int tries = 0;
        if ((tries++ & 63) == 0) build_items();
    }
    int visible = (g_api->size >= offsetof(NxModApi, panel_visible) + sizeof(void*) && g_api->panel_visible) ? g_api->panel_visible() : 1;
    static int warm = 0;
    uint64_t seen = g_web_seen;
    int web = seen && now_ms() - seen < 3000;   /* the web page is open */
    if (g_ride_ok && !g_nrides) {        /* so does the ride table */
        static int tries = 0;
        if ((tries++ & 63) == 0) build_rides();
    }
    if (g_skill_ok && !g_nskills) {      /* the skill table exists once a game is loaded */
        static int tries = 0;
        if ((tries++ & 63) == 0) build_skills();
    }
    if (web && g_nitems) item_icons(c);
    if (visible || web || n || !warm) { build_snapshot(c); warm = 1; }
}

/* ---- the panel (present thread) -------------------------------------------------------------------------------------------- */
static void commas(char* out, size_t n, long long v) {
    char tmp[32];
    snprintf(tmp, sizeof tmp, "%lld", v < 0 ? -v : v);
    size_t len = strlen(tmp), o = 0;
    if (v < 0 && o + 1 < n) out[o++] = '-';
    for (size_t i = 0; i < len && o + 1 < n; i++) {
        out[o++] = tmp[i];
        size_t left = len - i - 1;
        if (left && left % 3 == 0 && o + 1 < n) out[o++] = ',';
    }
    out[o] = 0;
}

static int s_gold_set = 100000, s_levels = 1, s_exp = 100, s_cexp = 100, s_track = 100;
static int s_cat = N_CATS, s_sel = 0, s_count = 1;
static int s_all_cat = -1, s_all_count;   /* the "add every item of this category" waiting for its confirmation */   /* s_cat N_CATS = all categories; s_sel = the chosen item */
static char s_query[40];
static int s_typing;
static uint8_t s_keydown[256];

/* The overlay has no text box, so the search box is the editor's own: while "Type" is on and the game's window has the keyboard,
 * key presses are read with GetAsyncKeyState (panel thread, each frame the panel is drawn). The game gets no input meanwhile. */
static void poll_typing(void) {
    if (!s_typing) return;
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (!fg || (GetWindowThreadProcessId(fg, &pid), pid != GetCurrentProcessId())) return;
    static const int keys[] = {VK_BACK, VK_RETURN, VK_ESCAPE, VK_SPACE, VK_OEM_7, VK_OEM_MINUS};
    int vks[64], n = 0;
    for (int k = 'A'; k <= 'Z'; k++) vks[n++] = k;
    for (int k = '0'; k <= '9'; k++) vks[n++] = k;
    for (size_t k = 0; k < sizeof keys / sizeof *keys; k++) vks[n++] = keys[k];
    for (int i = 0; i < n; i++) {
        int vk = vks[i], down = (GetAsyncKeyState(vk) & 0x8000) != 0, press = down && !s_keydown[vk];
        s_keydown[vk] = (uint8_t)down;
        if (!press) continue;
        size_t len = strlen(s_query);
        if (vk == VK_BACK) { if (len) s_query[len - 1] = 0; continue; }
        if (vk == VK_RETURN || vk == VK_ESCAPE) { s_typing = 0; continue; }
        char ch = vk == VK_SPACE ? ' ' : vk == VK_OEM_7 ? '\'' : vk == VK_OEM_MINUS ? '-' : (vk >= 'A' && vk <= 'Z') ? (char)(vk - 'A' + 'a') : (char)vk;
        if (len + 1 < sizeof s_query) { s_query[len] = ch; s_query[len + 1] = 0; }
    }
}

static char lower_c(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }

/* every word of the query appears in the name (any case) */
static int matches(const char* name, const char* q) {
    char word[40];
    while (*q) {
        while (*q == ' ') q++;
        size_t w = 0;
        while (*q && *q != ' ' && w + 1 < sizeof word) word[w++] = *q++;
        word[w] = 0;
        if (!w) break;
        int found = 0;
        for (const char* p = name; *p && !found; p++) {
            size_t k = 0;
            while (word[k] && p[k] && lower_c(p[k]) == word[k]) k++;
            found = !word[k];
        }
        if (!found) return 0;
    }
    return 1;
}

static void item_choice(char* out, size_t n, int idx) {
    const ItemInfo* in = &g_items[idx];
    static const char* const kinds[] = {"sword", "lance", "axe", "bow", "brawl", "black magic", "white magic", "natural"};
    const char* k = in->kind <= 7 ? kinds[in->kind] : in->kind == 13 ? "equipment" : in->kind == 14 ? (in->use == 19 ? "gift" : "item") : "other";
    if (in->dur) snprintf(out, n, "%s  (%s, %u uses)", in->name, k, in->dur);
    else snprintf(out, n, "%s  (%s)", in->name, k);
}

/* "Iron Sword (15/20)" for an item with uses, "Iron Sword" otherwise; the equipped mark for a unit's item */
static void item_label(char* out, size_t n, uint64_t it, int nitems) {
    uint16_t idx = (uint16_t)it;
    if (!idx || idx >= nitems) { snprintf(out, n, "item #%u", idx); return; }
    const ItemInfo* in = &g_items[idx];
    unsigned mult = (unsigned)(it >> 32) & 0xf, used = (unsigned)(it >> 16) & 0xff;
    unsigned max = in->dur * (mult ? mult : 1);
    const char* eq = (it >> 24) & 1 ? "  [E]" : "";
    if (in->dur) snprintf(out, n, "%s  (%u/%u)%s", in->name, used < max ? max - used : 0, max, eq);
    else snprintf(out, n, "%s%s", in->name, eq);
}

/* the chosen item (0 = none) */
static int picked(void) { return s_sel > 0 && s_sel < g_nitems ? s_sel : 0; }

static void items_panel(const NxModUi* ui, const UnitView* v, int nitems) {
    char buf[160], lbl[96];
    uint64_t id = v->unit;
    int pick = picked();
    if (!pick) snprintf(lbl, sizeof lbl, "Give (choose an item in the Inventory tab)##gv%llx", (unsigned long long)id);
    else if (s_count > 1) snprintf(lbl, sizeof lbl, "Give %d %s##gv%llx", s_count, g_items[pick].name, (unsigned long long)id);
    else snprintf(lbl, sizeof lbl, "Give %s##gv%llx", g_items[pick].name, (unsigned long long)id);
    ui->begin_disabled(!pick);
    if (ui->button(lbl)) push_item(C_GIVE, id, pick, s_count, 0);
    ui->end_disabled();
    ui->same_line();
    snprintf(lbl, sizeof lbl, "Repair all##ra%llx", (unsigned long long)id);
    if (ui->button(lbl)) push_item(C_UREPAIR, id, -1, 0, 0);
    int any = 0;
    for (int k = 0; k < N_SLOTS; k++) {
        uint64_t it = v->slots[k];
        if (!(uint16_t)it) continue;
        if (k == 6 || (!any && k > 6)) ui->text_disabled("Spells");
        any = 1;
        item_label(buf, sizeof buf, it, nitems);
        ui->text(buf);
        ui->same_line();
        snprintf(lbl, sizeof lbl, "Repair##r%d_%llx", k, (unsigned long long)id);
        ui->begin_disabled(!((it >> 16) & 0xff));
        if (ui->button(lbl)) push_item(C_UREPAIR, id, k, 0, it);
        ui->end_disabled();
        ui->same_line();
        snprintf(lbl, sizeof lbl, "To convoy##c%d_%llx", k, (unsigned long long)id);
        if (ui->button(lbl)) push_item(C_UTOCONVOY, id, k, 0, it);
        ui->same_line();
        snprintf(lbl, sizeof lbl, "Delete##d%d_%llx", k, (unsigned long long)id);
        if (ui->button(lbl)) push_item(C_UREMOVE, id, k, 0, it);
        ui->tooltip("Gone for good (not sent to the convoy)");
    }
    if (!any) ui->text_disabled("(no items)");
}

static const char* const kMonths[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
static const char* time_of_day(int h) { return h < 6 ? "night" : h < 12 ? "morning" : h < 18 ? "afternoon" : "evening"; }
static void fmt_date(char* out, size_t n, GDate t) {
    snprintf(out, n, "%d %s %d, %02d:%02d (%s)", t.d, kMonths[(t.mo >= 1 && t.mo <= 12) ? t.mo - 1 : 0], t.y, t.h, t.mi, time_of_day(t.h));
}
static void fmt_span(char* out, size_t n, int64_t secs) {
    int64_t m = secs / 60, d = m / 1440, h = m / 60 % 24, mi = m % 60;
    if (d) snprintf(out, n, "%lld day%s %lld h %02lld min", (long long)d, d == 1 ? "" : "s", (long long)h, (long long)mi);
    else snprintf(out, n, "%lld h %02lld min", (long long)h, (long long)mi);
}

static int s_time_past;

static void time_panel(const NxModUi* ui, const Snapshot* s) {
    char buf[256], a[80], b[80];
    if (!g_time_ok) { ui->text_disabled("Not available: the game's clock code differs from update 131072"); return; }
    if (!s->clock_ok || g_secs(s->now) < 0) { ui->text_disabled("No game loaded yet"); return; }
    fmt_date(a, sizeof a, s->now);
    snprintf(buf, sizeof buf, "Now: %s", a);
    ui->text(buf);
    if (!s->has_deadline) { ui->text_disabled("Not in free time right now (no deadline)"); return; }
    fmt_date(b, sizeof b, s->deadline);
    snprintf(buf, sizeof buf, "Free time ends: %s", b);
    ui->text(buf);
    int64_t left = g_secs(s->deadline) - g_secs(s->now);
    if (left < 0) left = 0;
    fmt_span(a, sizeof a, left);
    snprintf(buf, sizeof buf, "Time left: %s", a);
    ui->text_colored(left < 6 * 3600 ? 0xff9f6fff : 0x8fd18fff, buf);
    int64_t back = s->floor_ok ? g_secs(s->now) - g_secs(s->floor) : 0;
    int can = s_time_past || back > 0;
    ui->begin_disabled(!can);
    if (ui->button("Rewind 1 hour")) push(C_TIME_BACK, 0, s_time_past, 60);
    ui->same_line();
    if (ui->button("Rewind 6 hours")) push(C_TIME_BACK, 0, s_time_past, 360);
    ui->tooltip("One time of day (night, morning, afternoon, evening)");
    ui->same_line();
    if (ui->button("Rewind 1 day")) push(C_TIME_BACK, 0, s_time_past, 1440);
    ui->end_disabled();
    if (s->floor_ok) {
        fmt_date(a, sizeof a, s->floor);
        fmt_span(b, sizeof b, back > 0 ? back : 0);
        snprintf(buf, sizeof buf, "Can go back to %s, %s earlier", a, b);
        ui->text_disabled(buf);
    }
    ui->checkbox("Allow rewinding past that##tpast", &s_time_past);
    ui->tooltip("The limit is the earliest time the editor has seen in this free time, so the clock stays inside it. "
                "Tick this to go back further (for a save loaded late in its free time). Daily things can repeat either way.");
}

static void inventory_panel(const NxModUi* ui, const Snapshot* s, int nitems) {
    char buf[200], lbl[160], nm[96];
    if (!g_inv_ok) { ui->text_disabled("Not available: the game's inventory code differs from update 131072"); return; }
    if (!nitems) { ui->text_disabled("Load a save first"); return; }
    poll_typing();
    snprintf(buf, sizeof buf, "Search: %s%s", s_query, s_typing ? "_" : "");
    if (s_typing) ui->text_colored(0xffe08aff, buf); else ui->text(buf);
    ui->same_line();
    if (ui->button(s_typing ? "Stop typing##st" : "Type##st")) {
        s_typing = !s_typing;
        for (int vk = 0; vk < 256; vk++) s_keydown[vk] = (GetAsyncKeyState(vk) & 0x8000) != 0;   /* keys already held do not count */
    }
    ui->tooltip("Click Type, then type on the keyboard (Backspace deletes, Enter or Esc stops)");
    ui->same_line();
    if (ui->button("Clear##sc")) s_query[0] = 0;
    if (ui->tree_node("Letters (controller)##kb", 0)) {
        for (int i = 0; i < 28; i++) {
            char key[16];
            char ch = i < 26 ? (char)('a' + i) : i == 26 ? ' ' : '\'';
            snprintf(key, sizeof key, "%c##k%d", i < 26 ? (char)('A' + i) : i == 26 ? '_' : '\'', i);
            if (i % 10) ui->same_line();
            if (ui->button(key)) {
                size_t len = strlen(s_query);
                if (len + 1 < sizeof s_query) { s_query[len] = ch; s_query[len + 1] = 0; }
            }
        }
        ui->same_line();
        if (ui->button("<-##kbk")) { size_t len = strlen(s_query); if (len) s_query[len - 1] = 0; }
        ui->tree_pop();
    }
    snprintf(buf, sizeof buf, "%s", s_cat >= 0 && s_cat < N_CATS ? kCatNames[s_cat] : "All");
    ui->slider_int("Category", &s_cat, 0, N_CATS, buf);

    /* the results: a list of buttons, the "dropdown" */
    int nres = 0, shown = 0;
    const int max_shown = 40;
    if (s_query[0] || s_cat < N_CATS) {
        snprintf(lbl, sizeof lbl, "Results##res");
        int open = ui->tree_node(lbl, 1);
        for (int c = 0; c < N_CATS; c++) {
            if (s_cat < N_CATS && c != s_cat) continue;
            for (int j = 0; j < g_ncat[c]; j++) {
                int idx = g_cat[c][j];
                if (!matches(g_items[idx].name, s_query)) continue;
                nres++;
                if (!open || shown >= max_shown) continue;
                shown++;
                char ch[96];
                item_choice(ch, sizeof ch, idx);
                snprintf(lbl, sizeof lbl, "%s%s##pk%d", idx == s_sel ? "> " : "", ch, idx);
                if (ui->button(lbl)) { s_sel = idx; s_typing = 0; }
            }
        }
        if (open) {
            if (!nres) ui->text_disabled("No item matches");
            else if (nres > shown) {
                snprintf(buf, sizeof buf, "%d more: type more letters or pick a category", nres - shown);
                ui->text_disabled(buf);
            }
            ui->tree_pop();
        }
    } else ui->text_disabled("Type a name (or part of one), or pick a category to list it");
    int pick = picked();
    if (pick) {
        item_choice(nm, sizeof nm, pick);
        snprintf(buf, sizeof buf, "Chosen: %s", nm);
        ui->text_colored(0x8fd18fff, buf);
    } else ui->text_disabled("Chosen: (none)");
    ui->slider_int("Count", &s_count, 1, 99, NULL);
    ui->text_disabled("Give it to a unit in the Units tab (open the unit, then Items), or add it to the convoy here:");

    if (!s->convoy_ok) { ui->text_disabled("Convoy: not loaded"); return; }
    ui->begin_disabled(!pick);
    snprintf(lbl, sizeof lbl, "Add %d %s to the convoy##cadd", s_count, pick ? g_items[pick].name : "(choose an item)");
    if (ui->button(lbl)) push_item(C_CADD, 0, pick, s_count, 0);
    ui->end_disabled();

    /* every item of the category: two steps, so a whole category never lands in the convoy by one stray click */
    if (s_all_cat >= 0 && (s_all_cat != s_cat || s_all_count != s_count)) s_all_cat = -1;   /* changed: ask again */
    if (s_cat >= 0 && s_cat < N_CATS && g_ncat[s_cat]) {
        int stacking = 0;
        for (int j = 0; j < g_ncat[s_cat]; j++) stacking += g_items[g_cat[s_cat][j]].stack;
        int single = g_ncat[s_cat] - stacking, free = s->convoy_cap - s->convoy_used;
        if (s_all_cat < 0) {
            snprintf(lbl, sizeof lbl, "Add every %s item, %d of each...##call", kCatNames[s_cat], s_count);
            if (ui->button(lbl)) { s_all_cat = s_cat; s_all_count = s_count; }
            ui->tooltip("Asks before it adds anything");
        } else {
            snprintf(buf, sizeof buf, "Add all %d %s items, %d of each, to the convoy?", g_ncat[s_cat], kCatNames[s_cat], s_count);
            ui->text_colored(0xffd36bff, buf);
            if (single) {
                long need = (long)single * s_count;
                snprintf(buf, sizeof buf, "%d of them take a convoy space each: %ld spaces needed, %d free%s", single, need, free < 0 ? 0 : free,
                         need > free ? " (the rest are left out)" : "");
                ui->text_colored(need > free ? 0xff9f6fff : 0xd0d0d0ff, buf);
            }
            if (stacking) {
                snprintf(buf, sizeof buf, "%d of them stack (up to 999 each, no space used)", stacking);
                ui->text_disabled(buf);
            }
            if (ui->button("Yes, add them##cally")) { push_item(C_CADD_ALL, 0, s_all_cat, s_all_count, 0); s_all_cat = -1; }
            ui->same_line();
            if (ui->button("Cancel##calln")) s_all_cat = -1;
        }
    } else if (s_cat == N_CATS) ui->text_disabled("Pick a category (not All) to add every item of it");
    snprintf(buf, sizeof buf, "Convoy (%d entries, space %d / %d)##convoy", s->convoy_n, s->convoy_used, s->convoy_cap);
    if (ui->tree_node(buf, 0)) {
        for (int i = 0; i < s->convoy_n; i++) {
            const ConvoyView* e = &s->convoy[i];
            item_label(nm, sizeof nm, e->item, nitems);
            if (e->count > 1) snprintf(buf, sizeof buf, "%s  x%u", nm, e->count);
            else snprintf(buf, sizeof buf, "%s", nm);
            ui->text(buf);
            ui->same_line();
            snprintf(lbl, sizeof lbl, "Take out 1##co%d", e->entry);
            if (ui->button(lbl)) push_item(C_CREMOVE, 0, e->entry, 1, e->item);
            ui->tooltip("Gone for good");
            if (e->count > 1) {
                ui->same_line();
                snprintf(lbl, sizeof lbl, "Take out all##ca%d", e->entry);
                if (ui->button(lbl)) push_item(C_CREMOVE, 0, e->entry, e->count, e->item);
            }
        }
        if (!s->convoy_n) ui->text_disabled("(empty)");
        ui->tree_pop();
    }
}

static const char* const kTiers[] = {"", "Beginner", "Intermediate", "Advanced", "Master", "Divine"};
static uint64_t s_cls_pending;       /* the class whose Change button was pressed once (asks again before changing) */
static uint64_t s_qual_pending;      /* the same for Qualify */

static void skills_panel(const NxModUi* ui, const UnitView* v, int nskills, int battle) {
    char buf[160], lbl[96];
    uint64_t id = v->unit;
    if (battle) ui->text_disabled("During a battle the abilities cannot be changed here.");
    for (int kind = 1; kind <= 2; kind++) {
        const uint16_t* eq = kind == 1 ? v->abils : v->arts;
        int ne = kind == 1 ? v->nabils : v->narts, slots = kind == 1 ? ABIL_SLOTS : v->art_slots;
        snprintf(buf, sizeof buf, "%s equipped: %d / %d", kind == 1 ? "Abilities" : "Combat arts", ne, slots);
        ui->separator(buf);
        for (int i = 0; i < ne; i++) {
            if (eq[i] >= nskills) continue;
            ui->text(g_skills[eq[i]].name);
            ui->same_line();
            snprintf(lbl, sizeof lbl, "Take off##so%u_%llx", eq[i], (unsigned long long)id);
            ui->begin_disabled(battle);
            if (ui->button(lbl)) push(C_SKILL_OFF, id, eq[i], 0);
            ui->end_disabled();
        }
        int shown = 0;
        for (int i = 0; i < v->nlearned; i++) {
            uint16_t idx = v->learned[i];
            if (idx >= nskills || g_skills[idx].kind != kind || in_list(eq, ne, idx)) continue;
            if (!shown++) ui->text_disabled("Learned, not equipped:");
            ui->text(g_skills[idx].name);
            ui->same_line();
            snprintf(lbl, sizeof lbl, "Equip##sn%u_%llx", idx, (unsigned long long)id);
            ui->begin_disabled(battle || ne >= slots);
            if (ui->button(lbl)) push(C_SKILL_ON, id, idx, 0);
            ui->end_disabled();
        }
    }
    int fixed = 0;
    for (int i = 0; i < v->nlearned; i++) {
        uint16_t idx = v->learned[i];
        if (idx < nskills && g_skills[idx].kind != 1 && g_skills[idx].kind != 2) fixed++;
    }
    snprintf(buf, sizeof buf, "Also learned: %d skills that are always on (class skills, commands, ...)", fixed);
    ui->text_disabled(buf);
}

/* 2.2: the classes the unit could qualify for, as passing the trial would (the trial itself skipped) */
static void qual_panel(const NxModUi* ui, const UnitView* v, const ClassList* cl) {
    char buf[200], lbl[112];
    if (!cl->nq) return;
    ui->separator("Qualify (as passing the class trial)");
    ui->text_disabled("Divine classes and Dancer use up their one item, as the trial does; the temple can give it back later.");
    for (int i = 0; i < cl->nq; i++) {
        const QualOpt* q = &cl->q[i];
        const char* tier = q->tier < 6 ? kTiers[q->tier] : "?";
        const char* why = NULL;
        char need[112] = "";
        if (q->item) {
            if (cl->guest) why = "a guest: the game would not give the item back";
            else if (q->holder[0]) { snprintf(need, sizeof need, "held by %s (one %s)", q->holder, q->item_name); why = need; }
            else if (q->have <= 0) { snprintf(need, sizeof need, "needs the %s (none here)", q->item_name); why = need; }
            else snprintf(need, sizeof need, ", uses 1 %s (%d here)", q->item_name, q->have);
        }
        snprintf(buf, sizeof buf, "%s (%s)%s%s", q->name, tier, why ? "" : need, q->locked && !why ? ", the game would not offer this trial yet" : "");
        if (why) {
            char t[320];
            snprintf(t, sizeof t, "%s: %s", buf, why);
            ui->text_disabled(t);
            continue;
        }
        ui->text(buf);
        ui->same_line();
        if (s_qual_pending == q->job) {
            snprintf(lbl, sizeof lbl, "Yes, qualify for %s##qy%llx", q->name, (unsigned long long)q->job);
            if (ui->button(lbl)) { push_item(C_CLASS_QUALIFY, v->unit, 0, 0, q->job); s_qual_pending = 0; }
            ui->same_line();
            snprintf(lbl, sizeof lbl, "Cancel##qn%llx", (unsigned long long)q->job);
            if (ui->button(lbl)) s_qual_pending = 0;
        } else {
            snprintf(lbl, sizeof lbl, "Qualify##qq%llx", (unsigned long long)q->job);
            if (ui->button(lbl)) { s_qual_pending = q->job; s_cls_pending = 0; }
            ui->tooltip(q->item ? "Uses up the class's item like the trial; then the class is in the change list above"
                                : "No license is taken; then the class is in the change list above");
        }
    }
}

static void class_panel(const NxModUi* ui, const UnitView* v, const ClassList* cl, int battle) {
    char buf[160], lbl[96];
    uint64_t id = v->unit;
    snprintf(buf, sizeof buf, "Class: %s", v->job);
    ui->text(buf);
    if (v->temp_class) { ui->text_disabled("In a temporary class: no class change now."); return; }
    if (battle) { ui->text_disabled("During a battle the class cannot be changed."); return; }
    snprintf(lbl, sizeof lbl, "Show the classes %s can change to##cl%llx", v->name, (unsigned long long)id);
    if (ui->button(lbl)) { push(C_CLASS_LIST, id, 0, 0); s_cls_pending = 0; s_qual_pending = 0; }
    ui->tooltip("Only classes the game's own class change menu lets this unit choose");
    if (!cl->ready || cl->unit != id) return;
    if (!cl->n) ui->text_disabled("None right now (pass a class trial first)");
    for (int i = 0; i < cl->n; i++) {
        const ClassOpt* o = &cl->o[i];
        snprintf(buf, sizeof buf, "%s (%s)", o->name, o->tier < 6 ? kTiers[o->tier] : "?");
        ui->text(buf);
        ui->same_line();
        if (s_cls_pending == o->job) {
            snprintf(lbl, sizeof lbl, "Yes, change to %s##cy%llx", o->name, (unsigned long long)o->job);
            if (ui->button(lbl)) { push_item(C_CLASS_SET, id, 0, 0, o->job); s_cls_pending = 0; }
            ui->same_line();
            snprintf(lbl, sizeof lbl, "Cancel##cn%llx", (unsigned long long)o->job);
            if (ui->button(lbl)) s_cls_pending = 0;
        } else {
            snprintf(lbl, sizeof lbl, "Change##cc%llx", (unsigned long long)o->job);
            if (ui->button(lbl)) s_cls_pending = o->job;
        }
    }
    if (g_qual_ok) qual_panel(ui, v, cl);
    snprintf(buf, sizeof buf, "%d other class(es) not open to %s now", cl->others, v->name);
    ui->text_disabled(buf);
}

/* 2.3: the unit's mount: the army's free mounts of its class's kind, or a new animal of that kind */
static uint64_t s_ride_pending;      /* unit << 8 | RideData index of a "new mount" waiting for its confirmation */
static void ride_panel(const NxModUi* ui, const UnitView* v, const Snapshot* s, int nrides) {
    char buf[200], lbl[112];
    uint64_t id = v->unit;
    const char* cur = v->ride && v->ride < nrides ? g_rides[v->ride].name : "none";
    if (!v->ride_kind) {
        snprintf(buf, sizeof buf, "Mount: %s. %s", cur, v->temp_class ? "In a temporary class." : "This class does not ride an animal.");
        ui->text_disabled(buf);
        return;
    }
    snprintf(buf, sizeof buf, "Mount: %s (the class rides a %s)", cur, kRideKinds[v->ride_kind < 6 ? v->ride_kind : 0]);
    ui->text(buf);
    if (s->battle) { ui->text_disabled("During a battle mounts cannot be changed."); return; }
    if (!s->pool_ok) { ui->text_disabled("The game's ride pool is not loaded."); return; }
    int shown = 0;
    for (int i = 0; i < RIDE_MAX; i++) {
        uint8_t rd = s->pool_ride[i];
        if (!rd || rd >= nrides || s->pool_owner[i] || g_rides[rd].kind != v->ride_kind) continue;
        if (!shown++) ui->separator("The army's free mounts");
        ui->text(g_rides[rd].name);
        ui->same_line();
        snprintf(lbl, sizeof lbl, "Ride##rs%d_%llx", i, (unsigned long long)id);
        if (ui->button(lbl)) push_item(C_RIDE_SET, id, i, 0, rd);
        ui->tooltip("The current mount goes back to the army's mounts");
    }
    snprintf(buf, sizeof buf, "A new mount (the army has %d / %d)", s->pool_n, RIDE_MAX);
    ui->separator(buf);
    for (int rd = 1; rd < nrides; rd++) {
        const RideInfo* r = &g_rides[rd];
        if (r->kind != v->ride_kind || r->unique || !r->grows) continue;
        ui->text(r->name);
        ui->same_line();
        uint64_t key = id << 8 | (uint64_t)rd;
        if (s_ride_pending == key) {
            snprintf(lbl, sizeof lbl, "Yes, a new %s##ry%d_%llx", r->name, rd, (unsigned long long)id);
            if (ui->button(lbl)) { push_item(C_RIDE_NEW, id, rd, 0, 0); s_ride_pending = 0; }
            ui->same_line();
            snprintf(lbl, sizeof lbl, "Cancel##rn%d_%llx", rd, (unsigned long long)id);
            if (ui->button(lbl)) s_ride_pending = 0;
        } else {
            snprintf(lbl, sizeof lbl, "Get##rg%d_%llx", rd, (unsigned long long)id);
            ui->begin_disabled(s->pool_n >= RIDE_MAX);
            if (ui->button(lbl)) s_ride_pending = key;
            ui->end_disabled();
            ui->tooltip("A fresh animal (bond level 1), as if caught; the current mount stays with the army");
        }
    }
}

/* 2.5: the unit's supports with the other listed units */
static uint64_t s_sup_pending;       /* the unit whose "all supports to the top level" waits for its confirmation */
static void sup_panel(const NxModUi* ui, const UnitView* v, const Snapshot* s) {
    char buf[200], lbl[112], a[32], b[32];
    uint64_t id = v->unit;
    int nth = s->sup_nth, top = nth ? (int)s->sup_th[nth - 1] : 0;
    if (!s->sup_ok || !nth) { ui->text_disabled("The game's support data is not loaded."); return; }
    if (!v->sup_rec) { ui->text_disabled("This character has no supports."); return; }
    if (!v->nsup) { ui->text_disabled("No supports with the listed units."); return; }
    commas(a, sizeof a, top);
    snprintf(buf, sizeof buf, "Support Lv 1..%d (Lv %d at %s points). Points go through the game's own code, as from battles.", nth, nth, a);
    ui->text_disabled(buf);
    if (s->battle) ui->text_disabled("During a battle supports cannot be changed.");
    ui->begin_disabled(s->battle);
    snprintf(lbl, sizeof lbl, "All: next level##sn%llx", (unsigned long long)id);
    if (ui->button(lbl)) push(C_SUP_ADD, id, -1, SUP_NEXT);
    ui->tooltip("Every support of this unit with a listed unit goes up one level, where the game lets it");
    ui->same_line();
    if (s_sup_pending == id) {
        snprintf(lbl, sizeof lbl, "Yes, all to Lv %d##sy%llx", nth, (unsigned long long)id);
        if (ui->button(lbl)) { push(C_SUP_ADD, id, -1, SUP_MAX); s_sup_pending = 0; }
        ui->same_line();
        snprintf(lbl, sizeof lbl, "Cancel##sc%llx", (unsigned long long)id);
        if (ui->button(lbl)) s_sup_pending = 0;
    } else {
        snprintf(lbl, sizeof lbl, "All: top level##sx%llx", (unsigned long long)id);
        if (ui->button(lbl)) s_sup_pending = id;
    }
    for (int k = 0; k < v->nsup; k++) {
        const SupView* sv = &v->sup[k];
        const char* mate = sv->partner < s->n ? s->u[sv->partner].name : "?";
        int lv = sv->level, cap = sv->held ? (lv >= 1 && lv < nth ? (int)s->sup_th[lv] - 1 : sv->points) : top;
        commas(a, sizeof a, sv->points);
        if (lv >= nth) snprintf(buf, sizeof buf, "%-16s Lv %d (top)   %s points", mate, lv, a);
        else {
            commas(b, sizeof b, lv >= 1 ? s->sup_th[lv] : s->sup_th[0]);
            snprintf(buf, sizeof buf, "%-16s Lv %d   %s points (Lv %d at %s)%s", mate, lv, a, lv + 1, b, sv->held ? "   held for now" : "");
        }
        ui->text(buf);
        if (sv->held && lv < nth)
            ui->tooltip("The game holds this support at its level for now: it rises no further, from battles either. Points up to the next level still count.");
        uint64_t mrec = sv->partner < s->n ? s->u[sv->partner].sup_rec : 0;
        ui->same_line();
        snprintf(lbl, sizeof lbl, "+100##sp%d_%llx", k, (unsigned long long)id);
        ui->begin_disabled(sv->points >= cap || !mrec);
        if (ui->button(lbl)) push_item(C_SUP_ADD, id, (int)sv->pair, 100, mrec);
        ui->end_disabled();
        ui->same_line();
        snprintf(lbl, sizeof lbl, "Next level##sl%d_%llx", k, (unsigned long long)id);
        ui->begin_disabled(sv->held || lv >= nth || !mrec);
        if (ui->button(lbl)) push_item(C_SUP_ADD, id, (int)sv->pair, SUP_NEXT, mrec);
        ui->end_disabled();
        ui->same_line();
        snprintf(lbl, sizeof lbl, "Top##st%d_%llx", k, (unsigned long long)id);
        ui->begin_disabled(sv->held || lv >= nth || !mrec);
        if (ui->button(lbl)) push_item(C_SUP_ADD, id, (int)sv->pair, SUP_MAX, mrec);
        ui->end_disabled();
    }
    if (v->sup_more) {
        snprintf(buf, sizeof buf, "... and %d more (use the All buttons)", v->sup_more);
        ui->text_disabled(buf);
    }
    ui->end_disabled();
}

static void unit_panel(const NxModUi* ui, const UnitView* v, const Snapshot* s, int nitems, int nskills, int nrides, const ClassList* cl) {
    uint32_t track_max = s->track_max;
    int battle = s->battle;
    char buf[256], a[32], b[32], lbl[96];
    uint64_t id = v->unit;
    commas(a, sizeof a, v->exp);
    if (v->exp_next) {
        commas(b, sizeof b, v->exp_next);
        snprintf(buf, sizeof buf, "Level %d   EXP %s (next level at %s)", v->level, a, b);
    } else snprintf(buf, sizeof buf, "Level %d (max)   EXP %s", v->level, a);
    ui->text(buf);
    ui->begin_disabled(!v->exp_next);
    snprintf(lbl, sizeof lbl, "+%d level%s##lv%llx", s_levels, s_levels == 1 ? "" : "s", (unsigned long long)id);
    if (ui->button(lbl)) push(C_LEVELS, id, 0, s_levels);
    ui->same_line();
    snprintf(lbl, sizeof lbl, "+%d EXP##xp%llx", s_exp, (unsigned long long)id);
    if (ui->button(lbl)) push(C_EXP, id, 0, s_exp);
    ui->same_line();
    snprintf(lbl, sizeof lbl, "Max level##mx%llx", (unsigned long long)id);
    if (ui->button(lbl)) push(C_LEVELS, id, 0, 99);
    ui->end_disabled();

    if (v->cexp_state == 1) {
        snprintf(buf, sizeof buf, "Class EXP (%s): %d / %d", v->cjob, v->cexp, v->cexp_max);
        ui->text(buf);
        ui->begin_disabled(v->cexp >= v->cexp_max);
        snprintf(lbl, sizeof lbl, "+%d class EXP##cx%llx", s_cexp, (unsigned long long)id);
        if (ui->button(lbl)) push(C_CLASSEXP, id, 0, s_cexp);
        ui->same_line();
        snprintf(lbl, sizeof lbl, "Max class EXP##cm%llx", (unsigned long long)id);
        if (ui->button(lbl)) push(C_CLASSEXP, id, 0, 1023);
        ui->end_disabled();
    } else if (v->cexp_state == 2) {
        ui->text_disabled("Class EXP: in a temporary class (the game gives none)");
    } else {
        ui->text_disabled("Class EXP: none for this class");
    }

    snprintf(lbl, sizeof lbl, "Skill ranks##tr%llx", (unsigned long long)id);
    if (ui->tree_node(lbl, 0)) {
        snprintf(lbl, sizeof lbl, "All: next rank##an%llx", (unsigned long long)id);
        if (ui->button(lbl)) push(C_TRACK_NEXT, id, -1, 0);
        ui->same_line();
        snprintf(lbl, sizeof lbl, "All: max##am%llx", (unsigned long long)id);
        if (ui->button(lbl)) push(C_TRACK, id, -1, (int)track_max);
        for (int k = 0; k < N_TRACKS; k++) {
            if (v->tnext[k]) snprintf(buf, sizeof buf, "%-12s rank %d   EXP %u (next rank at %u)", kTrackNames[k], v->trank[k], v->texp[k], v->tnext[k]);
            else snprintf(buf, sizeof buf, "%-12s rank %d (max)   EXP %u", kTrackNames[k], v->trank[k], v->texp[k]);
            ui->text(buf);
            ui->begin_disabled(!v->tnext[k]);
            snprintf(lbl, sizeof lbl, "+%d##t%d_%llx", s_track, k, (unsigned long long)id);
            if (ui->button(lbl)) push(C_TRACK, id, k, s_track);
            ui->same_line();
            snprintf(lbl, sizeof lbl, "Next rank##n%d_%llx", k, (unsigned long long)id);
            if (ui->button(lbl)) push(C_TRACK_NEXT, id, k, 0);
            ui->same_line();
            snprintf(lbl, sizeof lbl, "Max##m%d_%llx", k, (unsigned long long)id);
            if (ui->button(lbl)) push(C_TRACK, id, k, (int)track_max);
            ui->end_disabled();
        }
        ui->tree_pop();
    }
    if (g_stat_ok && v->cap[1]) {
        snprintf(lbl, sizeof lbl, "Stats##st%llx", (unsigned long long)id);
        if (ui->tree_node(lbl, 0)) {
            if (battle) ui->text_disabled("During a battle stats cannot be changed.");
            ui->text_disabled("Without equipment and skill bonuses. Max = the game's own cap for this unit and class.");
            ui->begin_disabled(battle);
            snprintf(lbl, sizeof lbl, "All stats to their cap##sa%llx", (unsigned long long)id);
            if (ui->button(lbl)) push(C_STAT_SET, id, -1, -1);
            for (int k = 0; k < N_STATS; k++) {
                snprintf(buf, sizeof buf, "%-4s %3d / %d", kStatNames[k], v->stat[k], v->cap[k]);
                ui->text(buf);
                static const int steps[] = {-10, -1, 1, 10};
                for (int q = 0; q < 4; q++) {
                    ui->same_line();
                    snprintf(lbl, sizeof lbl, "%+d##sv%d_%d_%llx", steps[q], k, q, (unsigned long long)id);
                    int to = v->stat[k] + steps[q];
                    ui->begin_disabled(to < 0 || to > v->cap[k]);
                    if (ui->button(lbl)) push(C_STAT_SET, id, k, to);
                    ui->end_disabled();
                }
                ui->same_line();
                snprintf(lbl, sizeof lbl, "Max##sm%d_%llx", k, (unsigned long long)id);
                ui->begin_disabled(v->stat[k] >= v->cap[k]);
                if (ui->button(lbl)) push(C_STAT_SET, id, k, -1);
                ui->end_disabled();
            }
            ui->end_disabled();
            ui->tree_pop();
        }
    }
    if (g_sup_ok) {
        snprintf(lbl, sizeof lbl, "Supports (%d)##su%llx", v->nsup + v->sup_more, (unsigned long long)id);
        if (ui->tree_node(lbl, 0)) {
            sup_panel(ui, v, s);
            ui->tree_pop();
        }
    }
    if (g_inv_ok && nitems) {
        snprintf(lbl, sizeof lbl, "Items##it%llx", (unsigned long long)id);
        if (ui->tree_node(lbl, 0)) {
            items_panel(ui, v, nitems);
            ui->tree_pop();
        }
    }
    if (g_skill_ok && nskills) {
        snprintf(lbl, sizeof lbl, "Abilities##ab%llx", (unsigned long long)id);
        if (ui->tree_node(lbl, 0)) {
            skills_panel(ui, v, nskills, battle);
            ui->tree_pop();
        }
        snprintf(lbl, sizeof lbl, "Class##jb%llx", (unsigned long long)id);
        if (ui->tree_node(lbl, 0)) {
            class_panel(ui, v, cl, battle);
            ui->tree_pop();
        }
    }
    if (g_ride_ok && nrides) {
        snprintf(lbl, sizeof lbl, "Mount##rd%llx", (unsigned long long)id);
        if (ui->tree_node(lbl, 0)) {
            ride_panel(ui, v, s, nrides);
            ui->tree_pop();
        }
    }
}

/* The overlay has no tab widget, so the tabs are a row of buttons; the open one is shown in brackets. Only the open tab is drawn. */
enum { TAB_UNITS, TAB_INV, TAB_TIME, TAB_GOLD, N_TABS };
static int s_tab = TAB_UNITS;

static void tab_bar(const NxModUi* ui) {
    static const char* const names[N_TABS] = {"Units", "Inventory", "Free time", "Gold"};
    char lbl[48];
    for (int i = 0; i < N_TABS; i++) {
        if (i) ui->same_line();
        snprintf(lbl, sizeof lbl, i == s_tab ? "[ %s ]##tab%d" : "%s##tab%d", names[i], i);
        if (ui->button(lbl) && i != s_tab) {
            s_tab = i;
            s_typing = 0;              /* typing in the search box stops when the inventory is left */
            s_all_cat = -1;            /* and a pending "add every item" question is dropped */
        }
    }
}

static void gold_panel(const NxModUi* ui, const Snapshot* s) {
    char buf[256], a[32];
    if (!s->gold_ok) { ui->text_disabled("No game loaded yet"); return; }
    commas(a, sizeof a, s->gold);
    snprintf(buf, sizeof buf, "Gold: %s", a);
    ui->text(buf);
    ui->begin_disabled(!s->gold_ok);
    if (ui->button("+1,000")) push(C_GOLD_ADD, 0, 0, 1000);
    ui->same_line();
    if (ui->button("+10,000")) push(C_GOLD_ADD, 0, 0, 10000);
    ui->same_line();
    if (ui->button("+100,000")) push(C_GOLD_ADD, 0, 0, 100000);
    ui->same_line();
    if (ui->button("+1,000,000")) push(C_GOLD_ADD, 0, 0, 1000000);
    ui->same_line();
    if (ui->button("Max gold")) push(C_GOLD_SET, 0, 0, GOLD_MAX);
    if (ui->button("-10,000")) push(C_GOLD_ADD, 0, 0, -10000);
    ui->same_line();
    if (ui->button("-100,000")) push(C_GOLD_ADD, 0, 0, -100000);
    ui->slider_int("##goldset", &s_gold_set, 0, GOLD_MAX, "%d gold");
    ui->same_line();
    if (ui->button("Set gold")) push(C_GOLD_SET, 0, 0, s_gold_set);
    ui->end_disabled();
}

static void panel(const NxModUi* ui, void* user) {
    (void)user;
    char buf[256], st[sizeof g_status];
    AcquireSRWLockShared(&g_lock);
    memcpy(&g_draw, &g_view, sizeof g_view);
    memcpy(st, g_status, sizeof st);
    int nitems = g_nitems, nskills = g_nskills, nrides = g_nrides;
    memcpy(&g_cls_draw, &g_cls, sizeof g_cls);
    ReleaseSRWLockShared(&g_lock);
    const Snapshot* s = &g_draw;

    if (g_web_port) {
        snprintf(buf, sizeof buf, "Web editor: http://127.0.0.1:%d", g_web_port);
        ui->text_disabled(buf);
        ui->same_line();
        if (ui->button("Open in browser##web")) web_open_browser();
        ui->tooltip("The same editor as a page in your browser, on this PC only");
    }
    tab_bar(ui);
    ui->separator(NULL);
    if (st[0]) ui->text_colored(0x8fd18fff, st);
    if (s_tab == TAB_GOLD) { gold_panel(ui, s); return; }
    if (s_tab == TAB_TIME) { time_panel(ui, s); return; }
    if (s_tab == TAB_INV) { inventory_panel(ui, s, nitems); return; }

    ui->separator("Amounts for the buttons below");
    ui->slider_int("Levels", &s_levels, 1, 98, NULL);
    ui->slider_int("Unit EXP", &s_exp, 1, 999, NULL);
    ui->tooltip("100 EXP = 1 level");
    ui->slider_int("Class EXP", &s_cexp, 1, 1023, NULL);
    ui->slider_int("Rank EXP", &s_track, 1, s->track_max > 1 ? (int)s->track_max : 999, NULL);

    ui->separator("Units");
    if (!s->loaded || !s->n) { ui->text_disabled("No units loaded (load a save first)"); return; }
    ui->text_disabled("Changes go through the game's own EXP code; reopen a unit screen to see them.");
    if (ui->tree_node("All listed units", 0)) {
        snprintf(buf, sizeof buf, "Everyone +%d level%s", s_levels, s_levels == 1 ? "" : "s");
        if (ui->button(buf)) push(C_LEVELS, 0, 0, s_levels);
        ui->same_line();
        if (ui->button("Everyone: max class EXP")) push(C_CLASSEXP, 0, 0, 1023);
        if (ui->button("Everyone: all ranks +1")) push(C_TRACK_NEXT, 0, -1, 0);
        ui->same_line();
        if (ui->button("Everyone: all ranks max")) push(C_TRACK, 0, -1, (int)s->track_max);
        if (g_sup_ok && s->sup_ok) {
            static int s_all_sup;            /* 1: "every support to the top level" waits for its confirmation */
            ui->begin_disabled(s->battle);
            if (ui->button("Everyone: all supports +1 level")) push(C_SUP_ADD, 0, -1, SUP_NEXT);
            ui->tooltip("Every support between two listed units goes up one level, where the game lets it");
            ui->same_line();
            if (s_all_sup) {
                if (ui->button("Yes, every support to the top level")) { push(C_SUP_ADD, 0, -1, SUP_MAX); s_all_sup = 0; }
                ui->same_line();
                if (ui->button("Cancel##allsup")) s_all_sup = 0;
            } else if (ui->button("Everyone: all supports to the top level")) s_all_sup = 1;
            ui->end_disabled();
        }
        ui->tree_pop();
    }
    int shown_other = 0, other_open = 1;
    for (int i = 0; i < s->n; i++) {
        const UnitView* v = &s->u[i];
        if (v->force != 0 && !shown_other) {
            shown_other = 1;
            other_open = ui->tree_node("Other units (not in the army list)", 0);
        }
        if (v->force != 0 && !other_open) continue;
        snprintf(buf, sizeof buf, "%s   Lv %d   %s##u%llx", v->name, v->level, v->job[0] ? v->job : "", (unsigned long long)v->unit);
        if (ui->tree_node(buf, 0)) {
            unit_panel(ui, v, s, nitems, nskills, nrides, &g_cls_draw);
            ui->tree_pop();
        }
    }
    if (shown_other && other_open) ui->tree_pop();
}

#include "web_server.inc"

/* ---- entry --------------------------------------------------------------------------------------------------------------- */
typedef struct { uint32_t off; uint32_t words[4]; } Sig;
static const Sig kSigs[] = {
    {0x8cd5a0, {0xf9400001, 0xb40013c1, 0xd503237f, 0xd100c3ff}},   /* apply EXP record */
    {0x8cd67c, {0xb9401663, 0x91080020, 0x910003e2, 0x390003ff}},   /* ... its first track */
    {0x6e2680, {0xd503237f, 0xd101c3ff, 0xa9037bfd, 0xf90023f7}},   /* level-up stat roll */
    {0x6ee9a4, {0xb9404909, 0x5292cfea, 0x72a0130a, 0x4b000129}},   /* gold at +0x48, max 9,999,999 */
    {0x6c66a0, {0xf9401d08, 0x91421d08, 0x912f8109, 0x52800308}},   /* the force lists at +0x87be0 */
};

/* the inventory's game code (1.1): a mismatch only turns the inventory off */
static const Sig kInvSigs[] = {
    {0x715100, {0x12800008, 0xb9000028, 0x79400048, 0xb40002e8}},  /* add to a unit's slots */
    {0x7157a0, {0xb000d2ab, 0x8b214c0a, 0x51000449, 0x5280002c}},  /* pack slots */
    {0x8b6f50, {0x910cf260, 0x910023e1, 0x910043e2, 0x2a1f03e3}},  /* the game's give: slots at +0x33c, then 0x715100 */
    {0x8b6f70, {0x54000120, 0x52800022, 0x52800038, 0xaa1303e0}},  /* ... then 0x122efe0(unit, slot, 1) */
    {0x1026540, {0xb0008c08, 0x90008a29, 0x5280018a, 0x52800022}}, /* convoy: one less of entry [0x21a7728] */
    {0x8fd1f0, {0xb000c368, 0xf9400413, 0xf947dd08, 0x79400422}},  /* convoy: add entry {-, count, item} */
    {0x6d4a10, {0x32040108, 0xaa1303e0, 0xb901a268, 0x97ffc8a9}},  /* the refresh after an item leaves (0x6c6cc0 ...) */
    {0x6d4a20, {0xaa1303e0, 0x97ffcf97, 0xaa1303e0, 0x97ffcfdd}},
    {0x8a3320, {0xf9401c08, 0xaa0003f3, 0xf805401f, 0xb4000868}},  /* convoy layout (+0x38, +0x54) */
    {0x8a2e0c, {0xf9400688, 0x52800189, 0x9ba9200b, 0x7940096a}},  /* convoy entries: 12 bytes at +8 */
};
/* the clock code (1.5): a mismatch only turns the free time section off */
static const Sig kTimeSigs[] = {
    {0x870760, {0x79c00028, 0x79c00429, 0x1b087d28, 0x79c00829}},   /* set time */
    {0x870798, {0x79c01416, 0xaa0003e8, 0xaa0003f3, 0x79c01817}},   /* ... copies the date to clock+8 */
    {0x870be8, {0xd000cde9, 0xf9418933, 0xb4000b13, 0x79c02a6a}},   /* advance: clock = [0x222e310], deadline at +0x14 */
    {0x16e6364, {0x90005a48, 0x9000542a, 0xf0005679, 0x91278339}},  /* skip-ahead prompt: the deadline at clock+0x14 */
};
/* the skill and class code (2.1): a mismatch only turns abilities and classes off */
static const Sig kSkillSigs[] = {
    {0x6ce058, {0x9000d4f5, 0xb9400028, 0xf94462b5, 0x92402d08}},  /* art equip: SkillFile [0x22099f0], kind check */
    {0x6ce080, {0xf9425c08, 0xf9425809, 0xaa0003f3, 0xaa0103f4}},  /* ... equipped arts at +0x4b0 */
    {0x6ce2b0, {0xaa0003f3, 0x91124000, 0x9406181a, 0x36000e20}},  /* art take-off: set +0x490 */
    {0x6ce4e0, {0xf9428c08, 0xf9428809, 0xaa0003f3, 0xcb090108}},  /* ability equip: +0x510, at most 5 */
    {0x6ce798, {0x9113c260, 0xaa1403e1, 0x940616e0, 0x2a0003f4}},  /* ability take-off: set +0x4f0 */
    {0x6c6108, {0xb40004e8, 0x9110c260, 0xaa1303e1, 0x940640d3}},  /* the learned list at +0x430 */
    {0x855640, {0xf9400029, 0xb9001fbf, 0xea08013f, 0x54000720}},  /* count skills with an effect */
    {0x6fef9c, {0xf9400c15, 0x39518aa8, 0x7100051f, 0x540006a1}},  /* a skill's conditions */
    {0x96be90, {0x12001c08, 0x7100091f, 0x54000b80, 0x7100051f}},  /* class change: mode 1 */
    {0x96bef0, {0x54000080, 0xf900ca75, 0xaa1303e0, 0x97f57885}},  /* ... sets unit+0x190 */
    {0x16e7e50, {0xa9458409, 0xd10013a8, 0xaa0903e0, 0x97ca0c51}}, /* class menu item: +0x58 unit, +0x60 job, 0x96afa0 */
    {0x856700, {0x9122a108, 0xa9406d1a, 0x14000002, 0x9100235a}},  /* the class list at 0x22098a8 */
};
static const uint32_t kSkillFns[] = {FN_ART_ON, FN_ART_OFF, FN_ABIL_ON, FN_ABIL_OFF, FN_SKILLS, FN_SKILL_CNT, FN_SKILL_COND, FN_CLASS_SET,
                                     FN_CLASS_OK};
/* the class trial code (2.2): a mismatch only turns Qualify off */
static const Sig kQualSigs[] = {
    {0x8bff3c, {0xf940f101, 0xb4000101, 0xf9404e68, 0x910cf100}},  /* trial: its item (+0x1e0) from the unit's items (+0x33c) */
    {0x8bffac, {0x9402ae95, 0xa9498a61, 0x2a1f03e0, 0x9402af9e}},  /* trial passed: 0x96be30(0, unit, job) */
    {0x6df9a4, {0x910cf014, 0xaa0003f3, 0x8b214e88, 0x79400109}},  /* item use: unit slots at +0x33c */
    {0x96c1e4, {0x39c86435, 0xaa0103f4, 0x910073a1, 0xaa0003f3}},  /* trial pass: class minimums at +0x219 */
    {0x96c610, {0x52800320, 0x9401108b, 0xd000c4f4, 0xf9458a88}},  /* tier opened: story variable 0x19 on */
    {0x96afd8, {0x39c7e289, 0xaa0003f5, 0x340002e9, 0xf9400e88}},  /* class menu rules (0x96afa0): +0x1f8, base class +0x450 */
    {0x96aff8, {0xf940f288, 0xb40001e8, 0xf940c6aa, 0xb40001aa}},  /* ... trial item +0x1e0, person */
    {0x96b008, {0x3946e548, 0x71000d1f, 0x54000081, 0x396162a8}},  /* ... sex: person +0x1b9, unit +0x858 */
    {0x96b020, {0x3940ca8b, 0x3400006b, 0x6b08017f, 0x54000061}},  /* ... class sex +0x32, person +0x31 */
    {0x96b358, {0xf940fa88, 0xb4ffe708, 0x7943d28b, 0xb400012b}},  /* ... barred list +0x1f0 / +0x1e8 */
    {0x96b154, {0x7108011f, 0x5281400a, 0x1a880158, 0xf941fd3a}},  /* menu: exactly qualified = can be chosen (0xa00) */
    {0x96b22c, {0x37580878, 0x3940c693, 0x940004f3, 0x12001c16}},  /* ... a qualified class skips the tier check */
    {0x803d60, {0x79400048, 0x36500108, 0xf9400028, 0xf9400409}},  /* the unit's highest qualified tier */
    {0x96b45c, {0x3947e688, 0x34000068, 0x2a1f03e8, 0x14000002}},  /* temple return menu: only +0x1f9 classes */
    {0x96c814, {0xf94002a8, 0x3947e509, 0xf940f119, 0x7100013f}},  /* leaving: item back for +0x1f9 classes */
    {0x96c858, {0x39c7e109, 0x37f80189, 0xf9400d09, 0xf9422929}},  /* ... held = in it, or qualified */
    {0x96c8c8, {0xb94002e8, 0x12002d08, 0xb9000be8, 0x97fb9b07}},  /* ... guests: SID at 0x22197a0 */
};
static const uint32_t kQualFns[] = {FN_ITEM_USE, FN_TIER_OPEN, FN_HAS_SKILL};
/* the mount code (2.3): a mismatch only turns mounts off */
/* the stat code (2.4): a mismatch only turns stats off */
static const Sig kStatSigs[] = {
    {0x6ea170, {0xf9400408, 0x39400029, 0x7940004a, 0x8b090508}},  /* level up: adds to +0x1d4 */
    {0x6ea19c, {0x7103fd3f, 0x1a8ab129, 0x7903a909, 0xd65f03c0}},  /* ... held at -255..255 */
    {0x6def54, {0x394c9009, 0x9000c78a, 0x9112e14a, 0xf8697949}},  /* stat: field map by +0x324 (0x1fce4b8) */
    {0x6defa0, {0x79c46508, 0x79c3a96b, 0x79c3b14a, 0x0b0b0129}},  /* ... + level ups +0x1d4, cap */
    {0x6df284, {0x3940002a, 0x8b0a0529, 0x79446529, 0xb40006c8}},  /* cap */
    {0x6dec50, {0x2a0203e8, 0xf940cc02, 0xb4000062, 0x12000103}},  /* stat (unit, &stat, flag) */
    {0x6e2770, {0x97fff138, 0x6b140008, 0x540002ad, 0x79c3da69}},  /* level up: HP top-up +0x1ec */
    {0x6e27a0, {0x6b08029f, 0x54000040, 0x7903de7f, 0x79c3da69}},  /* ... +0x1ee */
};
static const uint32_t kStatFns[] = {FN_STAT, FN_STAT_CAP};
static const Sig kRideSigs[] = {
    {0x948c60, {0x39425008, 0x7100051f, 0x54000581, 0xd503237f}},  /* equip: pool active, records +0x78 */
    {0x948d48, {0x3960a328, 0xaa1903e0, 0xaa1403e1, 0x39000e88}},  /* equip: owner = unit+0x828, 0x6d4650 */
    {0x948fe0, {0xb4000ae1, 0x39425008, 0x36000aa8, 0xf9400409}},  /* unequip */
    {0x948298, {0x910013e8, 0x911d6261, 0x52800023, 0xaa1403e0}},  /* sync: adds unit+0x758, then equips */
    {0x93caa0, {0xaa0003e8, 0xf8018d1f, 0xb900081f, 0xf900001f}},  /* a new UnitRide from RideData */
    {0x93cad4, {0x39404028, 0xd000c353, 0x91226273, 0xaa0003f4}},  /* ... its index from RideData+0x10 */
    {0x6d4660, {0x395d6008, 0x39400029, 0xaa0003f3, 0x6b09011f}},  /* the unit's ride at +0x758 */
    {0x96bf30, {0xf940ca69, 0x3941812a, 0x7100095f, 0x54000161}},  /* class change: mounted +0x60 == 2, default ride +0x70 */
    {0x96bf44, {0xf000bfea, 0x39408129, 0xf944714a, 0xf940014a}},  /* ... its kind, RideFile [0x22099e8] */
    {0x949474, {0x52864001, 0x52800202, 0x2a1f03e3, 0xa902fc1f}},  /* pool: 0x3200 bytes = 200 records */
    {0x949604, {0xf000c748, 0xa900d269, 0xa9424ff4, 0xf901fd15}},  /* pool global 0x22343f8 */
    {0xf5c7c0, {0xb9409008, 0x71031d1f, 0x540000ec, 0x910003e8}},  /* capture: count +0x90 <= 199 */
};
/* the support code (2.5): a mismatch only turns supports off. 0x8ec538 is left out: FEFW Support xN changes it */
static const Sig kSupSigs[] = {
    {0x8ec520, {0xaa0003f3, 0x2a1f03e0, 0x340015c1, 0x39402a69}},  /* add: no change for amount 0 or affinity +0xa 0 */
    {0x8ec5e0, {0x5290a3e8, 0xb000c974, 0x9129e294, 0x72aa3d68}},  /* ... the level thresholds at 0x2219a78 */
    {0x8ec624, {0xf9400e60, 0x39402e78, 0x79401a76, 0x97ff8e74}},  /* ... level +0xb, points +0xc, 0x8d0000(+0x18) */
    {0x8ec644, {0x910063e0, 0x942521fa, 0x36000080, 0x910003e0}},  /* ... the check 0x1234e30 for both */
    {0x8ec718, {0x2a0b03e8, 0x79001a6b, 0x7100055f, 0x5400026b}},  /* ... stores the points */
    {0x8d2e04, {0xa90023ff, 0xf9400d08, 0x9000c9c9, 0xf9458929}},  /* a character's record: person +0x18, */
    {0x8d2e14, {0xf9437d4a, 0xf9437d08, 0xf940894a, 0xf9408908}},  /* ... +0x6f8, +0x110 */
    {0x8d2e38, {0xf9404133, 0x910063e1, 0x910003e2, 0xaa1303e0}},  /* ... the pairs: game +0x80 */
    {0x8ea200, {0xf000c968, 0x9129e108, 0xa9402508, 0xcb080129}},  /* level from points */
    {0x8eaca0, {0x79402288, 0x79402309, 0x2a09410a, 0x6b09011f}},  /* the pairs are built for every two records */
    {0x7da8c0, {0xf000d1f3, 0x9129c273, 0xf9400669, 0xb900027f}},  /* the thresholds: Growth.bin's support levels */
    {0x1234e48, {0xf9408909, 0xb40004c9, 0xd0007eb4, 0xf9458a89}}, /* the check reads the character's story variables */
};
static const uint32_t kSupFns[] = {FN_SUP_ADD, FN_SUP_CHAR, FN_SUP_CHECK};
/* 2.6: pictures */
static const Sig kFaceSigs[] = {
    {0x7ee634, {0xf940c668, 0xb4000128, 0x3946e500, 0x340000e0}},  /* face: person +0x188, its gender +0x1b9 */
    {0x7ee644, {0x71000c1f, 0x54000081, 0x39616268, 0x7100051f}},  /* ... gender 3: unit +0x858 */
    {0x7ee688, {0x910003e0, 0x97fff9ed, 0xf940abf3, 0x910003e0}},  /* ... the face record (lookup +0x150) */
    {0x18751e4, {0xf9400417, 0xaa0003f6, 0xaa1703e0, 0x94073378}}, /* the face record +8 is the FID (a menu's face) */
    {0x7ee978, {0x97fff6ba, 0xf9400260, 0xf90007e0, 0x97fef75f}},  /* full lookup: the unit's conditions (0x7ec460), then the key */
    {0x7ec480, {0xf940c428, 0xaa0103f3, 0xb4002008, 0xaa0003f4}},  /* ... from person +0x188 */
    {0x187517c, {0xf947c042, 0x97bde5d8, 0x360002a0, 0xf940abe8}}, /* a menu's face: key [0x216af80], 0x7ee8e0(lookup, unit, key) */
    {0x1875184, {0x360002a0, 0xf940abe8, 0xb4000268, 0x39400108}}, /* ... ok and a name at lookup +0x148 */
    {0x1875198, {0x910023e0, 0x94039161, 0x370008e0, 0xf940aff6}}, /* ... hidden (0x1959720)? else the record at lookup +0x150 */
    {0x18752c0, {0x910023e0, 0x97bd80ff, 0x120002a0, 0x910803ff}}, /* ... the lookup freed by 0x7d56c0 */
};
static const Sig kIconSigs[] = {
    {0x8534f0, {0xb9400028, 0xa940300a, 0xd3452d09, 0xcb0a018c}},  /* remains: a bit of [item+0x18]+8 */
    {0x6f2ac8, {0xf940e035, 0xaa0003f3, 0xb4000195, 0xaa1503e0}},  /* icon: the item's own name +0x1c0 first */
    {0x6f2b00, {0xb000d3c9, 0xf9400c28, 0xaa0103f4, 0xd10013a1}},  /* ... the remains key [0x216b370]+0x1c0, */
    {0x6f2b18, {0xb941c129, 0x12002d29, 0xb81fc3a9, 0x94058273}},  /* ... & 0xfff */
    {0x6f2b28, {0x39412289, 0xaa1303e8, 0x7800151f, 0x7100393f}},  /* ... kind +0x48 (0..14) */
    {0x6f2c54, {0x39418288, 0x71000d1f, 0x540000c0, 0x7100091f}},  /* ... rarity +0x60 */
    {0x6f2c9c, {0x39412689, 0x51000529, 0x7100553f, 0x54001388}},  /* ... use +0x49 */
    {0x6f2ecc, {0x39417a89, 0x7100093f, 0x54000420, 0x7100053f}},  /* ... food +0x5e */
};
/* the icon function's two jump tables (kind, use - 1): the names item_icon gives follow them */
static const uint8_t kIconTables[37] = {0, 36, 26, 51, 56, 31, 41, 46, 64, 64, 64, 64, 64, 97, 82,
                                        0, 75, 149, 95, 149, 90, 65, 80, 100, 105, 125, 120, 60, 85, 70, 55, 110, 115, 144, 130, 149, 50};
static const Sig kJobIconSigs[] = {
    {0x19df024, {0xf940043c, 0xb90017e5, 0xaa1c03e0, 0x94018be8}}, /* class icon: JobData +8 */
    {0x19dfe78, {0xf940cc88, 0xb50001a8, 0xf940c488, 0xb4000188}}, /* ... gender: none in a temporary class, else person */
    {0x19dfe88, {0x3946e508, 0x71000d1f, 0x54000121, 0x39616088}}, /* ... +0x1b9; 3: unit +0x858 */
};
static int sigs_ok(const Sig* t, size_t n, const char* what) {
    for (size_t i = 0; i < n; i++) {
        uint64_t a = g_base + t[i].off;
        if (!mapped(a, 16) || memcmp((const void*)a, t[i].words, 16)) { logf_(1, "code at 0x%x differs: %s", t[i].off, what); return 0; }
    }
    return 1;
}

/* 2.6: as the DLL loads, before the game reads its files: keep copies of the texture archives the pictures come from (art.inc). The
 * game is not in memory yet; only edit_file may be used here. Nothing is changed. */
__declspec(dllexport) int nxmod_early(const NxModApi* api, const char* mod_dir) {
    (void)mod_dir;
    if (!api || api->version < 3 || api->size < offsetof(NxModApi, edit_file) + sizeof(void*) || !api->edit_file) return 0;
    for (int f = 0; f < ART_N; f++) api->edit_file(kArtPath[f], art_keep, (void*)(intptr_t)f);
    return 0;
}
static const uint32_t kRideFns[] = {FN_RIDE_NEW, FN_RIDE_SET, FN_RIDE_SYNC, FN_RIDE_EQUIP, FN_RIDE_OFF, FN_HAS_SKILL};
static const uint32_t kInvFns[] = {FN_UNIT_ADD, FN_UNIT_PACK, FN_UNIT_GOT, FN_CONVOY_ADD, FN_CONVOY_DEL, FN_REFRESH1, FN_REFRESH2,
                                   FN_REFRESH3, FN_REFRESH4};

__declspec(dllexport) int nxmod_init(const NxModApi* api, const char* mod_dir) {
    g_api = api;
    if (!api || api->version < 5 || api->size < offsetof(NxModApi, panel_visible)) {
        if (api && api->log) api->log(api, 0, "FEFW Editor needs mod API version 5 (Obelisk Chamber 0.3.1 or newer)");
        return 1;
    }
    if (api->game_id && strcmp(api->game_id, "fefw")) { logf_(0, "not Fire Emblem: Fortune's Weave (%s)", api->game_id); return 1; }
    g_base = api->main_base;
    for (size_t i = 0; i < sizeof kSigs / sizeof *kSigs; i++) {
        uint64_t a = g_base + kSigs[i].off;
        if (!mapped(a, 16) || memcmp((const void*)a, kSigs[i].words, 16)) {
            logf_(0, "game code at 0x%x differs: this editor is for update 131072, not loaded", kSigs[i].off);
            return 1;
        }
    }
    if (!api->is_function(g_base + FN_APPLY) || !api->is_function(g_base + FN_LVROLL)) {
        logf_(0, "the game's EXP functions are not callable in this build, not loaded");
        return 1;
    }
    g_time_ok = 1;
    for (size_t i = 0; i < sizeof kTimeSigs / sizeof *kTimeSigs; i++) {
        uint64_t a = g_base + kTimeSigs[i].off;
        if (!mapped(a, 16) || memcmp((const void*)a, kTimeSigs[i].words, 16)) {
            logf_(1, "clock code at 0x%x differs: free time is off", kTimeSigs[i].off);
            g_time_ok = 0;
        }
    }
    if (g_time_ok && !api->is_function(g_base + FN_SET_TIME)) { logf_(1, "0x870760 is not callable: free time is off"); g_time_ok = 0; }
    g_inv_ok = 1;
    for (size_t i = 0; i < sizeof kInvSigs / sizeof *kInvSigs; i++) {
        uint64_t a = g_base + kInvSigs[i].off;
        if (!mapped(a, 16) || memcmp((const void*)a, kInvSigs[i].words, 16)) {
            logf_(1, "inventory code at 0x%x differs: the inventory is off", kInvSigs[i].off);
            g_inv_ok = 0;
        }
    }
    for (size_t i = 0; g_inv_ok && i < sizeof kInvFns / sizeof *kInvFns; i++)
        if (!api->is_function(g_base + kInvFns[i])) { logf_(1, "0x%x is not callable: the inventory is off", kInvFns[i]); g_inv_ok = 0; }
    g_skill_ok = 1;
    for (size_t i = 0; i < sizeof kSkillSigs / sizeof *kSkillSigs; i++) {
        uint64_t a = g_base + kSkillSigs[i].off;
        if (!mapped(a, 16) || memcmp((const void*)a, kSkillSigs[i].words, 16)) {
            logf_(1, "skill / class code at 0x%x differs: abilities and classes are off", kSkillSigs[i].off);
            g_skill_ok = 0;
        }
    }
    for (size_t i = 0; g_skill_ok && i < sizeof kSkillFns / sizeof *kSkillFns; i++)
        if (!api->is_function(g_base + kSkillFns[i])) { logf_(1, "0x%x is not callable: abilities and classes are off", kSkillFns[i]); g_skill_ok = 0; }
    g_qual_ok = g_skill_ok;
    for (size_t i = 0; g_qual_ok && i < sizeof kQualSigs / sizeof *kQualSigs; i++) {
        uint64_t a = g_base + kQualSigs[i].off;
        if (!mapped(a, 16) || memcmp((const void*)a, kQualSigs[i].words, 16)) {
            logf_(1, "class trial code at 0x%x differs: Qualify is off", kQualSigs[i].off);
            g_qual_ok = 0;
        }
    }
    for (size_t i = 0; g_qual_ok && i < sizeof kQualFns / sizeof *kQualFns; i++)
        if (!api->is_function(g_base + kQualFns[i])) { logf_(1, "0x%x is not callable: Qualify is off", kQualFns[i]); g_qual_ok = 0; }
    g_stat_ok = 1;
    for (size_t i = 0; i < sizeof kStatSigs / sizeof *kStatSigs; i++) {
        uint64_t a = g_base + kStatSigs[i].off;
        if (!mapped(a, 16) || memcmp((const void*)a, kStatSigs[i].words, 16)) {
            logf_(1, "stat code at 0x%x differs: stats are off", kStatSigs[i].off);
            g_stat_ok = 0;
        }
    }
    for (size_t i = 0; g_stat_ok && i < sizeof kStatFns / sizeof *kStatFns; i++)
        if (!api->is_function(g_base + kStatFns[i])) { logf_(1, "0x%x is not callable: stats are off", kStatFns[i]); g_stat_ok = 0; }
    g_ride_ok = 1;
    for (size_t i = 0; i < sizeof kRideSigs / sizeof *kRideSigs; i++) {
        uint64_t a = g_base + kRideSigs[i].off;
        if (!mapped(a, 16) || memcmp((const void*)a, kRideSigs[i].words, 16)) {
            logf_(1, "mount code at 0x%x differs: mounts are off", kRideSigs[i].off);
            g_ride_ok = 0;
        }
    }
    for (size_t i = 0; g_ride_ok && i < sizeof kRideFns / sizeof *kRideFns; i++)
        if (!api->is_function(g_base + kRideFns[i])) { logf_(1, "0x%x is not callable: mounts are off", kRideFns[i]); g_ride_ok = 0; }
    g_sup_ok = 1;
    for (size_t i = 0; i < sizeof kSupSigs / sizeof *kSupSigs; i++) {
        uint64_t a = g_base + kSupSigs[i].off;
        if (!mapped(a, 16) || memcmp((const void*)a, kSupSigs[i].words, 16)) {
            logf_(1, "support code at 0x%x differs: supports are off", kSupSigs[i].off);
            g_sup_ok = 0;
        }
    }
    for (size_t i = 0; g_sup_ok && i < sizeof kSupFns / sizeof *kSupFns; i++)
        if (!api->is_function(g_base + kSupFns[i])) { logf_(1, "0x%x is not callable: supports are off", kSupFns[i]); g_sup_ok = 0; }
    if (g_sup_ok && grd64(g_base + OFF_SUP_VT) != g_base + FN_SUP_ADD) { logf_(1, "the support pairs' add is not 0x8ec500: supports are off"); g_sup_ok = 0; }
    g_face_ok = sigs_ok(kFaceSigs, sizeof kFaceSigs / sizeof *kFaceSigs, "faces are off");
    if (g_face_ok && (!api->is_function(g_base + FN_FACE) || !api->is_function(g_base + FN_FACE_FULL) || !api->is_function(g_base + FN_FACE_HIDE)
                      || !api->is_function(g_base + FN_LOOKUP_DTOR))) { logf_(1, "the face lookup is not callable: faces are off"); g_face_ok = 0; }
    g_icon_ok = sigs_ok(kIconSigs, sizeof kIconSigs / sizeof *kIconSigs, "item icons are off");
    if (g_icon_ok && (!mapped(g_base + 0x1b724fc, 37) || memcmp((const void*)(g_base + 0x1b724fc), kIconTables, 15)
                      || memcmp((const void*)(g_base + 0x1b7250b), kIconTables + 15, 22))) { logf_(1, "the item icon tables differ: item icons are off"); g_icon_ok = 0; }
    if (g_icon_ok && !api->is_function(g_base + FN_REMAINS)) { logf_(1, "0x8534f0 is not callable: item icons are off"); g_icon_ok = 0; }
    g_jicon_ok = sigs_ok(kJobIconSigs, sizeof kJobIconSigs / sizeof *kJobIconSigs, "class icons are off");
    g_art_ver = (uint32_t)(now_ms() & 0x7fffffff);
    api->on_frame(on_frame, NULL);
    api->add_panel("FEFW Editor", panel, NULL);
    web_start(mod_dir);
    logf_(2, "FEFW Editor " VERSION " ready (F8 > FEFW Editor)");
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID r) { (void)h; (void)reason; (void)r; return TRUE; }
