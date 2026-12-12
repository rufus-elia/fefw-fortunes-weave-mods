/* ---- the web editor (2.0): a small HTTP server on this PC only -----------------------------------------------------------------
 *
 * A thread of its own serves the page web/index.html from the mod's folder (read again for every request, so a new page needs no
 * restart) and a JSON API:
 *   GET  /api/state  the snapshot (the same one the F8 panel draws), the last status line and its number
 *   GET  /api/items  the item table (names, kinds, categories), once a save is loaded
 *   GET  /api/skills the skill table (names, kinds: 1 ability, 2 combat art), once a save is loaded (2.1)
 *   POST /api/cmd    {"op": "...", "unit": "hex", "kind": n, "amount": n, "extra": "hex"}: queues one command, as a panel button does
 *   GET  /art/<f|i|j|s|y>/<n>.png  a face / item / class / skill icon from the game's own files (2.6, art.inc); the JSON gives the
 *                    numbers (-1: none), "art" the run's number for the URLs, the mount and weapon track icons
 * The thread never calls the game: like the panel it reads the snapshot under g_lock and queues commands, which on_frame runs on
 * the main thread. While the page polls, on_frame keeps the snapshot fresh even with the F8 window closed.
 *
 * It listens on 127.0.0.1 only (nothing outside this PC can reach it). A request must name this PC as its Host (127.0.0.1 or
 * localhost), so another website cannot reach it through a DNS trick, and a command must carry the header X-FEFW: 1, which a
 * page of another site cannot send here without the server's permission (it never gives any). */
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <shellapi.h>
typedef SOCKET sock_t;
#define SOCK_BAD INVALID_SOCKET
#define sock_close closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
typedef int sock_t;
#define SOCK_BAD (-1)
#define sock_close close
#endif
#include <stdlib.h>

#define WEB_PORT_FIRST 8787
#define WEB_PORT_LAST  8796
static char g_mod_dir[1024];

static uint64_t now_ms(void) {
#ifdef _WIN32
    return GetTickCount64();
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
#endif
}
/* g_web_seen: when the page last asked for the state (on_frame keeps the snapshot fresh for 3 s after) */

typedef struct { char* p; size_t n, cap; int bad; } Buf;
static void bgrow(Buf* b, size_t more) {
    if (b->bad || b->n + more + 1 <= b->cap) return;
    size_t cap = b->cap ? b->cap : 4096;
    while (cap < b->n + more + 1) cap *= 2;
    char* p = (char*)realloc(b->p, cap);
    if (!p) { b->bad = 1; return; }
    b->p = p;
    b->cap = cap;
}
static void bput(Buf* b, const char* fmt, ...) {
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (k < 0) return;
    if ((size_t)k >= sizeof tmp) k = sizeof tmp - 1;
    bgrow(b, (size_t)k);
    if (b->bad) return;
    memcpy(b->p + b->n, tmp, (size_t)k);
    b->n += (size_t)k;
    b->p[b->n] = 0;
}
static void bmem(Buf* b, const char* s, size_t k) {
    bgrow(b, k);
    if (b->bad) return;
    memcpy(b->p + b->n, s, k);
    b->n += k;
    b->p[b->n] = 0;
}
/* a JSON string */
static void bstr(Buf* b, const char* s) {
    bmem(b, "\"", 1);
    for (const unsigned char* q = (const unsigned char*)s; *q; q++) {
        if (*q == '"' || *q == '\\') { char e[2] = {'\\', (char)*q}; bmem(b, e, 2); }
        else if (*q < 0x20) bput(b, "\\u%04x", *q);
        else bmem(b, (const char*)q, 1);
    }
    bmem(b, "\"", 1);
}
static void bdate(Buf* b, GDate t) { bput(b, "[%d,%d,%d,%d,%d,%d]", t.y, t.mo, t.d, t.h, t.mi, t.s); }

#include "art.inc"

static Snapshot g_web;               /* web thread only */

/* the gender of the unit a class list is for (its class icons are that gender's) */
static int cl_gender(const Snapshot* s, uint64_t unit) {
    for (int i = 0; i < s->n; i++) if (s->u[i].unit == unit) return s->u[i].gender ? s->u[i].gender : 1;
    return 1;
}

static void json_state(Buf* b) {
    char st[sizeof g_status];
    AcquireSRWLockShared(&g_lock);
    memcpy(&g_web, &g_view, sizeof g_view);
    memcpy(st, g_status, sizeof st);
    unsigned seq = g_status_seq;
    int nitems = g_nitems, nskills = g_nskills, nrides = g_nrides;
    unsigned icons_seq = g_icons_seq;
    static ClassList cl;
    memcpy(&cl, &g_cls, sizeof cl);
    ReleaseSRWLockShared(&g_lock);
    g_web_seen = now_ms();
    const Snapshot* s = &g_web;
    bput(b, "{\"version\":\"%s\",\"seq\":%u,\"status\":", VERSION, seq);
    bstr(b, st);
    bput(b, ",\"inv_ok\":%s,\"time_ok\":%s,\"items_n\":%d", g_inv_ok ? "true" : "false", g_time_ok ? "true" : "false", nitems);
    bput(b, ",\"stat_ok\":%s,\"stat_names\":[", g_stat_ok ? "true" : "false");
    for (int k = 0; k < N_STATS; k++) { if (k) bmem(b, ",", 1); bstr(b, kStatNames[k]); }
    bput(b, "]");
    bput(b, ",\"skills_ok\":%s,\"skills_n\":%d,\"battle\":%s,\"abil_slots\":%d", g_skill_ok ? "true" : "false", nskills,
         s->battle ? "true" : "false", ABIL_SLOTS);
    bput(b, ",\"sup_ok\":%s,\"sup_th\":[", g_sup_ok && s->sup_ok ? "true" : "false");
    for (int k = 0; s->sup_ok && k < s->sup_nth; k++) bput(b, "%s%u", k ? "," : "", s->sup_th[k]);
    bput(b, "]");
    bput(b, ",\"gold_ok\":%s,\"gold\":%d,\"gold_max\":%d", s->gold_ok ? "true" : "false", s->gold, GOLD_MAX);
    art_ensure();
    bput(b, ",\"art\":{\"v\":%u,\"faces\":%d,\"icons_seq\":%u,\"ride\":[-1", g_art_ver, g_art[ART_FACE].n, icons_seq);
    for (int k = 1; k < 6; k++) bput(b, ",%d", art_find(ART_ITEM, kRideIcon[k]));
    bput(b, "],\"track\":[");
    for (int k = 0; k < 8; k++) bput(b, "%s%d", k ? "," : "", art_find(ART_ITEM, kTrackIcon[k]));
    bput(b, "],\"mastery\":[");             /* the rank icons (Icon_System, "y"), by track */
    for (int k = 0; k < N_TRACKS; k++) bput(b, "%s%d", k ? "," : "", art_find(ART_SYS, kMasteryIcon[k]));
    bput(b, "],\"mlv\":[");                 /* the rank letters by rank value 0..12 */
    for (int r = 0; r <= 12; r++) bput(b, "%s%d", r ? "," : "", art_rank(r));
    bput(b, "]}");
    bput(b, ",\"loaded\":%s,\"track_max\":%u,\"tracks\":[", s->loaded ? "true" : "false", s->track_max);
    for (int k = 0; k < N_TRACKS; k++) { if (k) bmem(b, ",", 1); bstr(b, kTrackNames[k]); }
    bput(b, "],\"units\":[");
    for (int i = 0; i < s->n; i++) {
        const UnitView* v = &s->u[i];
        bput(b, "%s{\"id\":\"%llx\",\"force\":%d,\"name\":", i ? "," : "", (unsigned long long)v->unit, v->force);
        bstr(b, v->name);
        bput(b, ",\"job\":");
        bstr(b, v->job);
        bput(b, ",\"face\":%d,\"jicon\":%d", art_face(v->face), art_job(v->jid, v->gender));
        bput(b, ",\"cjob\":");
        bstr(b, v->cjob);
        bput(b, ",\"level\":%d,\"max_level\":%d,\"exp\":%u,\"exp_next\":%u,\"cexp_state\":%d,\"cexp\":%d,\"cexp_max\":%d,\"ranks\":[",
             v->level, v->max_level, v->exp, v->exp_next, v->cexp_state, v->cexp, v->cexp_max);
        for (int k = 0; k < N_TRACKS; k++) bput(b, "%s[%u,%u,%u]", k ? "," : "", v->texp[k], v->trank[k], v->tnext[k]);
        bput(b, "],\"slots\":[");
        int first = 1;
        for (int k = 0; k < N_SLOTS; k++) {
            uint64_t it = v->slots[k];
            if (!(uint16_t)it) continue;
            bput(b, "%s[%d,\"%llx\",%u,%u,%u,%u]", first ? "" : ",", k, (unsigned long long)it, (unsigned)(uint16_t)it,
                 (unsigned)(it >> 16) & 0xff, (unsigned)(it >> 32) & 0xf, (unsigned)(it >> 24) & 1);
            first = 0;
        }
        bput(b, "],\"uid\":%u,\"ride\":%u,\"ride_kind\":%u,\"stats\":[", v->uid, v->ride, v->ride_kind);
        for (int k = 0; g_stat_ok && v->cap[1] && k < N_STATS; k++) bput(b, "%s[%d,%d]", k ? "," : "", v->stat[k], v->cap[k]);
        bput(b, "]");
        bput(b, ",\"temp_class\":%s,\"art_slots\":%d,\"learned\":[", v->temp_class ? "true" : "false", v->art_slots);
        for (int k = 0; k < v->nlearned; k++) bput(b, "%s%u", k ? "," : "", v->learned[k]);
        bput(b, "],\"abils\":[");
        for (int k = 0; k < v->nabils; k++) bput(b, "%s%u", k ? "," : "", v->abils[k]);
        bput(b, "],\"arts\":[");
        for (int k = 0; k < v->narts; k++) bput(b, "%s%u", k ? "," : "", v->arts[k]);
        /* 2.5: [partner (index in units), level, points, held, pair] */
        bput(b, "],\"sup_rec\":\"%llx\",\"sup_more\":%u,\"sup\":[", (unsigned long long)v->sup_rec, v->sup_more);
        for (int k = 0; s->sup_ok && k < v->nsup; k++) {
            const SupView* sv = &v->sup[k];
            bput(b, "%s[%u,%u,%u,%s,%u]", k ? "," : "", sv->partner, sv->level, sv->points, sv->held ? "true" : "false", sv->pair);
        }
        bput(b, "]}");
    }
    bput(b, "],\"clock\":{\"ok\":%s,\"has_deadline\":%s,\"floor_ok\":%s,\"now\":", s->clock_ok && g_secs(s->now) >= 0 ? "true" : "false",
         s->has_deadline ? "true" : "false", s->floor_ok ? "true" : "false");
    bdate(b, s->now);
    bput(b, ",\"deadline\":");
    bdate(b, s->deadline);
    bput(b, ",\"floor\":");
    bdate(b, s->floor);
    bput(b, ",\"left\":%lld,\"back\":%lld}", s->has_deadline ? (long long)(g_secs(s->deadline) - g_secs(s->now)) : 0LL,
         s->floor_ok ? (long long)(g_secs(s->now) - g_secs(s->floor)) : 0LL);
    bput(b, ",\"convoy\":{\"ok\":%s,\"cap\":%d,\"used\":%d,\"entries\":[", s->convoy_ok ? "true" : "false", s->convoy_cap, s->convoy_used);
    for (int i = 0; i < s->convoy_n; i++) {
        const ConvoyView* e = &s->convoy[i];
        bput(b, "%s[%d,%u,\"%llx\",%u,%u,%u]", i ? "," : "", e->entry, e->count, (unsigned long long)e->item, (unsigned)(uint16_t)e->item,
             (unsigned)(e->item >> 16) & 0xff, (unsigned)(e->item >> 32) & 0xf);
    }
    bput(b, "]},\"classes\":{\"unit\":\"%llx\",\"ready\":%s,\"others\":%d,\"list\":[", (unsigned long long)cl.unit,
         cl.ready ? "true" : "false", cl.others);
    for (int i = 0; i < cl.n; i++) {
        bput(b, "%s[\"%llx\",", i ? "," : "", (unsigned long long)cl.o[i].job);
        bstr(b, cl.o[i].name);
        bput(b, ",%u,%d]", cl.o[i].tier, art_job(cl.o[i].jid, cl_gender(s, cl.unit)));
    }
    bput(b, "],\"qual_ok\":%s,\"tier_cap\":%d,\"guest\":%s,\"qual\":[", g_qual_ok ? "true" : "false", cl.tier_cap, cl.guest ? "true" : "false");
    for (int i = 0; i < cl.nq; i++) {          /* [class, name, tier, item index (0: none taken), item name, have, holder, locked] */
        const QualOpt* q = &cl.q[i];
        bput(b, "%s[\"%llx\",", i ? "," : "", (unsigned long long)q->job);
        bstr(b, q->name);
        bput(b, ",%u,%u,", q->tier, q->item);
        bstr(b, q->item_name);
        bput(b, ",%d,", q->have);
        bstr(b, q->holder);
        bput(b, ",%s,%d]", q->locked ? "true" : "false", art_job(q->jid, cl_gender(s, cl.unit)));
    }
    bput(b, "]}");
    /* 2.3: [RideData index, name, kind, can be made new] and the pool's used records [record, RideData index, owner id] */
    bput(b, ",\"rides_ok\":%s,\"rides\":[", g_ride_ok && nrides ? "true" : "false");
    for (int i = 1, first = 1; i < nrides; i++) {
        if (!g_rides[i].kind) continue;
        bput(b, "%s[%d,", first ? "" : ",", i);
        bstr(b, g_rides[i].name);
        bput(b, ",%u,%s]", g_rides[i].kind, !g_rides[i].unique && g_rides[i].grows ? "true" : "false");
        first = 0;
    }
    bput(b, "],\"pool\":{\"ok\":%s,\"n\":%d,\"max\":%d,\"recs\":[", s->pool_ok ? "true" : "false", s->pool_n, RIDE_MAX);
    for (int i = 0, first = 1; s->pool_ok && i < RIDE_MAX; i++) {
        if (!s->pool_ride[i]) continue;
        bput(b, "%s[%d,%u,%u]", first ? "" : ",", i, s->pool_ride[i], s->pool_owner[i]);
        first = 0;
    }
    bput(b, "]}}");
}

static void json_skills(Buf* b) {
    AcquireSRWLockShared(&g_lock);
    int n = g_nskills;
    ReleaseSRWLockShared(&g_lock);
    art_ensure();
    bput(b, "{\"n\":%d,\"skills\":[", n);
    int first = 1;
    for (int i = 1; i < n; i++) {            /* [index, name, kind] */
        if (!g_skills[i].name[0]) continue;
        bput(b, "%s[%d,", first ? "" : ",", i);
        bstr(b, g_skills[i].name);
        bput(b, ",%u,%d]", g_skills[i].kind, art_skill(g_skills[i].sid));
        first = 0;
    }
    bput(b, "]}");
}

static void json_items(Buf* b) {
    art_ensure();
    static char icon[MAX_ITEMS][ART_NAME];
    AcquireSRWLockShared(&g_lock);
    int n = g_nitems;
    unsigned icons_seq = g_icons_seq;
    memcpy(icon, g_item_icon, sizeof icon[0] * (size_t)(n > 0 ? n : 0));
    ReleaseSRWLockShared(&g_lock);
    static int8_t cat_of[MAX_ITEMS];
    memset(cat_of, -1, sizeof cat_of);
    if (n) for (int c = 0; c < N_CATS; c++) for (int j = 0; j < g_ncat[c]; j++) cat_of[g_cat[c][j]] = (int8_t)c;
    bput(b, "{\"n\":%d,\"icons_seq\":%u,\"cats\":[", n, icons_seq);
    for (int c = 0; c < N_CATS; c++) { if (c) bmem(b, ",", 1); bstr(b, kCatNames[c]); }
    bput(b, "],\"items\":[");
    for (int i = 1; i < n; i++) {           /* [index, name, kind, use, uses, stacks, category or -1 (not offered), icon or -1] */
        const ItemInfo* it = &g_items[i];
        bput(b, "%s[%d,", i > 1 ? "," : "", i);
        bstr(b, it->name);
        bput(b, ",%u,%u,%u,%u,%d,%d]", it->kind, it->use, it->dur, it->stack, cat_of[i], art_item(icon[i]));
    }
    bput(b, "]}");
}

/* a flat JSON object's value for key: the number, or the string's text (hex ids); 0 when it is missing */
static int jfind(const char* body, const char* key, char* out, size_t n) {
    char pat[40];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char* p = strstr(body, pat);
    if (!p) return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return 0;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    size_t k = 0;
    if (*p == '"') {
        p++;
        while (*p && *p != '"' && k + 1 < n) out[k++] = *p++;
    } else {
        while (*p && (*p == '-' || (*p >= '0' && *p <= '9')) && k + 1 < n) out[k++] = *p++;
    }
    out[k] = 0;
    return k > 0;
}
static long long jint(const char* body, const char* key, long long def) {
    char v[32];
    return jfind(body, key, v, sizeof v) ? strtoll(v, NULL, 10) : def;
}
static uint64_t jhex(const char* body, const char* key) {
    char v[32];
    return jfind(body, key, v, sizeof v) ? strtoull(v, NULL, 16) : 0;
}
static int clampi(long long v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : (int)v; }

/* the command, checked as the panel's own buttons limit it; NULL when it is queued */
static const char* web_command(const char* body) {
    static const struct { const char* name; int op; } ops[] = {
        {"gold_set", C_GOLD_SET}, {"gold_add", C_GOLD_ADD}, {"levels", C_LEVELS}, {"exp", C_EXP}, {"class_exp", C_CLASSEXP},
        {"track", C_TRACK}, {"track_next", C_TRACK_NEXT}, {"give", C_GIVE}, {"unit_remove", C_UREMOVE}, {"unit_to_convoy", C_UTOCONVOY},
        {"unit_repair", C_UREPAIR}, {"convoy_add", C_CADD}, {"convoy_remove", C_CREMOVE}, {"time_back", C_TIME_BACK},
        {"convoy_add_all", C_CADD_ALL}, {"skill_on", C_SKILL_ON}, {"skill_off", C_SKILL_OFF}, {"class_list", C_CLASS_LIST},
        {"class_set", C_CLASS_SET}, {"class_qualify", C_CLASS_QUALIFY},
        {"ride_set", C_RIDE_SET}, {"ride_new", C_RIDE_NEW}, {"stat_set", C_STAT_SET}, {"sup_add", C_SUP_ADD},
    };
    char name[32];
    if (!jfind(body, "op", name, sizeof name)) return "no op";
    int op = -1;
    for (size_t i = 0; i < sizeof ops / sizeof *ops; i++) if (!strcmp(name, ops[i].name)) op = ops[i].op;
    if (op < 0) return "unknown op";
    uint64_t unit = jhex(body, "unit"), extra = jhex(body, "extra");
    long long kind = jint(body, "kind", 0), amount = jint(body, "amount", 0);
    int inv = op >= C_GIVE && op <= C_CADD_ALL && op != C_TIME_BACK;
    if (inv && !g_inv_ok) return "the inventory is off in this build";
    if (op == C_TIME_BACK && !g_time_ok) return "free time is off in this build";
    if (op == C_STAT_SET && !g_stat_ok) return "stats are off in this build";
    if (op == C_SUP_ADD && !g_sup_ok) return "supports are off in this build";
    if (op >= C_RIDE_SET && op != C_STAT_SET && op != C_SUP_ADD && !g_ride_ok) return "mounts are off in this build";
    if (op >= C_SKILL_ON && op < C_RIDE_SET && !g_skill_ok) return "abilities and classes are off in this build";
    switch (op) {
    case C_GOLD_SET: push(op, 0, 0, clampi(amount, 0, GOLD_MAX)); break;
    case C_GOLD_ADD: push(op, 0, 0, clampi(amount, -GOLD_MAX, GOLD_MAX)); break;
    case C_LEVELS: if (amount < 1) return "bad amount"; push(op, unit, 0, clampi(amount, 1, 99)); break;
    case C_EXP: if (!unit || amount < 1) return "bad amount"; push(op, unit, 0, clampi(amount, 1, 999)); break;
    case C_CLASSEXP: if (amount < 1) return "bad amount"; push(op, unit, 0, clampi(amount, 1, 1023)); break;
    case C_TRACK: if (kind < -1 || kind >= N_TRACKS || amount < 1) return "bad track"; push(op, unit, (int)kind, clampi(amount, 1, 65535)); break;
    case C_TRACK_NEXT: if (kind < -1 || kind >= N_TRACKS) return "bad track"; push(op, unit, (int)kind, 0); break;
    case C_GIVE: if (!unit || kind <= 0 || kind >= MAX_ITEMS) return "bad item"; push_item(op, unit, (int)kind, clampi(amount, 1, 99), 0); break;
    case C_UREMOVE:
    case C_UTOCONVOY: if (!unit || kind < 0 || kind >= N_SLOTS || !extra) return "bad slot"; push_item(op, unit, (int)kind, 0, extra); break;
    case C_UREPAIR: if (!unit || kind < -1 || kind >= N_SLOTS) return "bad slot"; push_item(op, unit, (int)kind, 0, extra); break;
    case C_CADD: if (kind <= 0 || kind >= MAX_ITEMS) return "bad item"; push_item(op, 0, (int)kind, clampi(amount, 1, 999), 0); break;
    case C_CREMOVE: if (kind < 0 || !extra) return "bad entry"; push_item(op, 0, (int)kind, clampi(amount, 1, 999), extra); break;
    case C_TIME_BACK: if (amount < 1) return "bad amount"; push(op, 0, kind ? 1 : 0, clampi(amount, 1, 7 * 1440)); break;
    case C_CADD_ALL: if (kind < 0 || kind >= N_CATS) return "bad category"; push_item(op, 0, (int)kind, clampi(amount, 1, 99), 0); break;
    case C_SKILL_ON:
    case C_SKILL_OFF: if (!unit || kind <= 0 || kind >= MAX_SKILLS) return "bad skill"; push(op, unit, (int)kind, 0); break;
    case C_CLASS_LIST: if (!unit) return "no unit"; push(op, unit, 0, 0); break;
    case C_CLASS_SET: if (!unit || !extra) return "no class"; push_item(op, unit, 0, 0, extra); break;
    case C_STAT_SET: if (!unit || kind < -1 || kind >= N_STATS || amount < -1) return "bad stat"; push(op, unit, (int)kind, clampi(amount, -1, 999)); break;
    case C_RIDE_SET: if (!unit || kind < 0 || kind >= RIDE_MAX || extra <= 0 || extra >= MAX_RIDES) return "bad mount"; push_item(op, unit, (int)kind, 0, extra); break;
    case C_RIDE_NEW: if (!unit || kind <= 0 || kind >= MAX_RIDES) return "bad mount"; push_item(op, unit, (int)kind, 0, 0); break;
    case C_SUP_ADD:
        if (kind < -1 || kind >= SUP_PAIRS_MAX || amount == 0 || amount < SUP_MAX) return "bad support";
        if (kind >= 0 && (!unit || !extra)) return "bad support";
        push_item(op, unit, (int)kind, clampi(amount, SUP_MAX, 9999), kind >= 0 ? extra : 0);
        break;
    case C_CLASS_QUALIFY: if (!g_qual_ok) return "qualify is off in this build"; if (!unit || !extra) return "no class"; push_item(op, unit, 0, 0, extra); break;
    }
    return NULL;
}

static void send_all(sock_t s, const char* p, size_t n) {
    while (n) {
        int k = (int)send(s, p, (int)(n > 65536 ? 65536 : n), 0);
        if (k <= 0) return;
        p += k;
        n -= (size_t)k;
    }
}
static void respond_c(sock_t s, int code, const char* type, const char* body, size_t n, const char* cache) {
    char h[512];
    const char* why = code == 200 ? "OK" : code == 400 ? "Bad Request" : code == 403 ? "Forbidden" : code == 404 ? "Not Found" : "Error";
    int k = snprintf(h, sizeof h,
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: %s\r\n"
                     "X-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\n\r\n",
                     code, why, type, n, cache);
    send_all(s, h, (size_t)k);
    send_all(s, body, n);
}
static void respond(sock_t s, int code, const char* type, const char* body, size_t n) { respond_c(s, code, type, body, n, "no-store"); }

static char* read_page(size_t* n) {
    char path[1200];
    snprintf(path, sizeof path, "%s/web/index.html", g_mod_dir);
    FILE* f = NULL;
#ifdef _WIN32
    wchar_t w[1200];
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1200)) f = _wfopen(w, L"rb");
#else
    f = fopen(path, "rb");
#endif
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* p = len > 0 && len < (8 << 20) ? (char*)malloc((size_t)len) : NULL;
    if (p && fread(p, 1, (size_t)len, f) != (size_t)len) { free(p); p = NULL; }
    fclose(f);
    if (p) *n = (size_t)len;
    return p;
}

/* the value of header name (any case), or NULL */
static const char* header(const char* head, const char* name, char* out, size_t n) {
    size_t ln = strlen(name);
    for (const char* p = strstr(head, "\r\n"); p && p[2]; p = strstr(p + 2, "\r\n")) {
        const char* l = p + 2;
        size_t k = 0;
        while (k < ln && l[k] && lower_c(l[k]) == lower_c(name[k])) k++;
        if (k == ln && l[k] == ':') {
            l += k + 1;
            while (*l == ' ') l++;
            size_t o = 0;
            while (l[o] && l[o] != '\r' && o + 1 < n) { out[o] = l[o]; o++; }
            out[o] = 0;
            return out;
        }
    }
    return NULL;
}

static int host_ok(const char* host) {
    char a[48], b2[48];
    snprintf(a, sizeof a, "127.0.0.1:%d", g_web_port);
    snprintf(b2, sizeof b2, "localhost:%d", g_web_port);
    return host && (!strcmp(host, a) || !strcmp(host, b2));
}
static int origin_ok(const char* origin) {
    char a[64], b2[64];
    snprintf(a, sizeof a, "http://127.0.0.1:%d", g_web_port);
    snprintf(b2, sizeof b2, "http://localhost:%d", g_web_port);
    return !origin || !strcmp(origin, a) || !strcmp(origin, b2);
}

static const char kNoPage[] =
    "<!doctype html><meta charset=utf-8><title>FEFW Editor</title><body style=\"font:15px system-ui;margin:40px\">"
    "<h1>FEFW Editor</h1><p>The page is missing: put <b>web\\index.html</b> in the editor's mod folder "
    "(mods\\FEFW Editor\\web\\index.html). The editor's API is running.</p>";

static void serve_one(sock_t c) {
    static char req[65536];
    size_t got = 0;
    char* end = NULL;
    while (got + 1 < sizeof req) {
        int k = (int)recv(c, req + got, (int)(sizeof req - 1 - got), 0);
        if (k <= 0) break;
        got += (size_t)k;
        req[got] = 0;
        end = strstr(req, "\r\n\r\n");
        if (end) {
            char cl[24];
            size_t want = header(req, "Content-Length", cl, sizeof cl) ? (size_t)strtoul(cl, NULL, 10) : 0;
            if ((size_t)(got - (size_t)(end + 4 - req)) >= want || want > 8192) break;
        }
    }
    req[got] = 0;
    if (!end) return;
    *end = 0;
    const char* body = end + 4;
    char method[8] = {0}, path[128] = {0}, hv[128], ov[128];
    if (sscanf(req, "%7s %127s", method, path) != 2) { respond(c, 400, "text/plain", "bad request", 11); return; }
    if (!host_ok(header(req, "Host", hv, sizeof hv))) { respond(c, 403, "text/plain", "this server only answers 127.0.0.1", 34); return; }
    const char* origin = header(req, "Origin", ov, sizeof ov);
    char* q = strchr(path, '?');
    if (q) *q = 0;
    Buf b = {0};
    if (!strcmp(method, "GET") && (!strcmp(path, "/") || !strcmp(path, "/index.html"))) {
        size_t n = 0;
        char* page = read_page(&n);
        if (page) { respond(c, 200, "text/html; charset=utf-8", page, n); free(page); }
        else respond(c, 200, "text/html; charset=utf-8", kNoPage, sizeof kNoPage - 1);
        return;
    }
    {
        char key = 0, tail[8] = {0};
        int idx = -1;
        if (!strcmp(method, "GET") && sscanf(path, "/art/%c/%d.%4s", &key, &idx, tail) == 3 && !strcmp(tail, "png")) {
            /* the picture changes only with the game's files: the page asks with ?v=<this run>, so it may be kept */
            if (art_png(key, idx, &b)) respond_c(c, 200, "image/png", b.p, b.n, "private, max-age=86400");
            else respond(c, 404, "text/plain", "no such picture", 15);
            free(b.p);
            return;
        }
    }
    if (!strcmp(method, "GET") && !strcmp(path, "/api/state")) json_state(&b);
    else if (!strcmp(method, "GET") && !strcmp(path, "/api/items")) json_items(&b);
    else if (!strcmp(method, "GET") && !strcmp(path, "/api/skills")) json_skills(&b);
    else if (!strcmp(method, "POST") && !strcmp(path, "/api/cmd")) {
        if (!header(req, "X-FEFW", hv, sizeof hv) || strcmp(hv, "1") || !origin_ok(origin)) {
            respond(c, 403, "text/plain", "forbidden", 9);
            return;
        }
        const char* err = web_command(body);
        if (err) { bput(&b, "{\"ok\":false,\"error\":"); bstr(&b, err); bput(&b, "}"); }
        else bput(&b, "{\"ok\":true}");
    } else { respond(c, 404, "text/plain", "not found", 9); return; }
    if (b.bad || !b.p) respond(c, 500, "text/plain", "out of memory", 13);
    else respond(c, 200, "application/json", b.p, b.n);
    free(b.p);
}

static sock_t g_listen = SOCK_BAD;

/* binds 127.0.0.1 on the first free port of 8787..8796; 0 = none */
static int web_listen(void) {
#ifdef _WIN32
    WSADATA wd;
    if (WSAStartup(MAKEWORD(2, 2), &wd)) return 0;
#endif
    for (int port = WEB_PORT_FIRST; port <= WEB_PORT_LAST; port++) {
        sock_t s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == SOCK_BAD) return 0;
#ifdef _WIN32
        BOOL excl = TRUE;            /* no other program may take the same port alongside */
        setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&excl, sizeof excl);
#endif
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_port = htons((unsigned short)port);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (!bind(s, (struct sockaddr*)&a, sizeof a) && !listen(s, 8)) {
            g_listen = s;
            g_web_port = port;
            return port;
        }
        sock_close(s);
    }
    return 0;
}

static void web_loop(void) {
    for (;;) {
        sock_t c = accept(g_listen, NULL, NULL);
        if (c == SOCK_BAD) continue;
#ifdef _WIN32
        DWORD tmo = 3000;
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tmo, sizeof tmo);
        setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tmo, sizeof tmo);
#else
        struct timeval tmo = {3, 0};
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tmo, sizeof tmo);
        setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tmo, sizeof tmo);
#endif
        serve_one(c);
#ifdef _WIN32
        shutdown(c, SD_SEND);
#else
        shutdown(c, SHUT_WR);
#endif
        sock_close(c);
    }
}

#ifdef _WIN32
static DWORD WINAPI web_thread(LPVOID p) { (void)p; web_loop(); return 0; }
#else
static void* web_thread(void* p) { (void)p; web_loop(); return NULL; }
#endif

static void web_start(const char* mod_dir) {
    snprintf(g_mod_dir, sizeof g_mod_dir, "%s", mod_dir ? mod_dir : ".");
    if (!web_listen()) { logf_(1, "web editor: no free port in %d..%d, the web editor is off", WEB_PORT_FIRST, WEB_PORT_LAST); return; }
#ifdef _WIN32
    HANDLE h = CreateThread(NULL, 0, web_thread, NULL, 0, NULL);
    if (h) CloseHandle(h);
    else { logf_(1, "web editor: no thread, off"); g_web_port = 0; return; }
#else
    pthread_t t;
    if (pthread_create(&t, NULL, web_thread, NULL)) { g_web_port = 0; return; }
    pthread_detach(t);
#endif
    logf_(2, "web editor: open http://127.0.0.1:%d in a browser on this PC", g_web_port);
}

#ifdef _WIN32
static DWORD WINAPI open_thread(LPVOID p) {
    (void)p;
    char url[48];
    snprintf(url, sizeof url, "http://127.0.0.1:%d/", g_web_port);
    ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
    return 0;
}
#endif

/* opens the page in the default browser (on a thread of its own: the overlay's thread must not wait for the shell) */
static void web_open_browser(void) {
#ifdef _WIN32
    HANDLE h = CreateThread(NULL, 0, open_thread, NULL, 0, NULL);
    if (h) CloseHandle(h);
#endif
}
