/* ---- 2.6: pictures from the game's own files: faces, item, class, skill and mount icons ------------------------------------------
 *
 * Nothing from the game is copied into the mod or written to disk. As the game sets up its file system, nxmod_early asks the runtime
 * for four of its texture archives (edit_file, which hands over the game's file, or an installed RomFS mod's, without changing it):
 *
 *   Layout/Textures/Face.arc.zst       faces, 350 x 350, "FID_<name>" (the names the game's own face lookup gives)
 *   Layout/Textures/Icon_Item.arc.zst  item icons, 40 x 40, "IconItem_<kind>" and "IconAnimal_<animal>"
 *   Layout/Textures/Icon_Job.arc.zst   class icons (the map sprites), 32 x 32, "JID_<class><男|女>" plus a "_Clr" mask for the army colour
 *   Layout/Textures/Icon_Skill.arc.zst ability / combat art icons, "IconSkill_SID_<skill>"
 *   Layout/Textures/Icon_System.arc.zst the skill rank icons "IconMastery_<track>^q" and rank letters "IconMasteryLv_<E..SP>^q"
 *
 * Each is a zstd-compressed SARC holding one BNTX ("timg/__Combined.bntx"). The web thread unpacks them the first time the page asks
 * for a picture, keeps them in memory and answers GET /art/<f|i|j|s|y>/<index>.png with that texture as a PNG.
 *
 * Switch 2 textures ("Ounc" in the BNTX header) keep the Tegra block-linear layout (GOBs of 64 bytes x 8 rows, block height from the
 * texture's header) but order the 512 bytes of a GOB differently from the Switch: bytes 0-15 are x 0-15, then address bit 4 is y bit 0,
 * bit 5 y bit 1, bit 6 x bit 4, bit 7 y bit 2, bit 8 x bit 5 (checked on BC7 and RGBA8 textures of block heights 1, 4 and 16).
 * Formats: BC1 / BC2 / BC3 / BC7 (bcdec) and RGBA8; others are skipped. Only the first mip level and layer are used.
 */
#define BCDEC_IMPLEMENTATION
#define BCDEC_STATIC
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "third_party/bcdec.h"
#pragma GCC diagnostic pop

enum { ART_FACE, ART_ITEM, ART_JOB, ART_SKILL, ART_SYS, ART_N };
static const char* const kArtPath[ART_N] = {"Layout/Textures/Face.arc.zst", "Layout/Textures/Icon_Item.arc.zst",
                                            "Layout/Textures/Icon_Job.arc.zst", "Layout/Textures/Icon_Skill.arc.zst",
                                            "Layout/Textures/Icon_System.arc.zst"};
static const char kArtKey[ART_N] = {'f', 'i', 'j', 's', 'y'};

typedef struct { const char* name; uint32_t fmt, w, h, blkh, size; uint64_t off; } ArtTex;
typedef struct {
    uint8_t* z;                      /* the file as the game has it (compressed), from edit_file */
    uint64_t zn;
    uint8_t* bntx;                   /* the unpacked archive, then the BNTX inside it */
    uint64_t bn;
    uint8_t* raw;                    /* the unpacked file (bntx points into it) */
    ArtTex* tex;                     /* sorted by name (bytes) */
    int n;
} ArtFile;
static ArtFile g_art[ART_N];
static int g_art_state;              /* web thread: 0 not loaded yet, 1 loaded (some files may be missing) */
static uint32_t g_art_ver;           /* a number of this run, so the browser asks again after a restart */

/* edit_file's callback (the thread that sets up the file system, before the game runs): keep a copy, change nothing */
static void art_keep(const NxModFile* f, void* user) {
    ArtFile* a = &g_art[(int)(intptr_t)user];
    if (a->z || !f->data || !f->size || f->size > (64u << 20)) return;
    a->z = (uint8_t*)malloc((size_t)f->size);
    if (!a->z) return;
    memcpy(a->z, f->data, (size_t)f->size);
    a->zn = f->size;
}

static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t le64(const uint8_t* p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }

/* the .bntx inside a SARC (little-endian), or NULL */
static const uint8_t* sarc_bntx(const uint8_t* b, uint64_t n, uint64_t* out_n) {
    if (n < 0x20 || memcmp(b, "SARC", 4) || le16(b + 6) != 0xfeff) return NULL;
    uint32_t hl = le16(b + 4), dofs = le32(b + 12);
    if (hl + 12 > n || memcmp(b + hl, "SFAT", 4)) return NULL;
    uint32_t cnt = le16(b + hl + 6);
    uint64_t fat = hl + 12, fnt = fat + 16ull * cnt;
    if (fnt + 8 > n || memcmp(b + fnt, "SFNT", 4)) return NULL;
    uint64_t names = fnt + 8;
    for (uint32_t i = 0; i < cnt; i++) {
        const uint8_t* e = b + fat + 16ull * i;
        uint32_t attr = le32(e + 4), s = le32(e + 8), t = le32(e + 12);
        uint64_t no = names + 4ull * (attr & 0xffff);
        if (!(attr >> 24) || no >= n || t < s || (uint64_t)dofs + t > n) continue;
        const char* nm = (const char*)b + no;
        size_t k = strnlen(nm, (size_t)(n - no));
        if (k >= 5 && !memcmp(nm + k - 5, ".bntx", 5) && t - s >= 0x40) { *out_n = t - s; return b + dofs + s; }
    }
    return NULL;
}

static int tex_cmp(const void* a, const void* b) { return strcmp(((const ArtTex*)a)->name, ((const ArtTex*)b)->name); }

/* the textures of a BNTX (names point into it); 0 when it is not one */
static int bntx_parse(ArtFile* a) {
    const uint8_t* b = a->bntx;
    uint64_t n = a->bn;
    if (n < 0x40 || memcmp(b, "BNTX", 4)) return 0;
    uint32_t cnt = le32(b + 0x24);
    uint64_t list = le64(b + 0x28);
    if (!cnt || cnt > 8192 || list > n || list + 8ull * cnt > n) return 0;
    a->tex = (ArtTex*)calloc(cnt, sizeof(ArtTex));
    if (!a->tex) return 0;
    int k = 0;
    for (uint32_t i = 0; i < cnt; i++) {
        uint64_t p = le64(b + list + 8ull * i);
        if (p + 0xa0 > n || memcmp(b + p, "BRTI", 4)) continue;
        ArtTex* t = &a->tex[k];
        t->fmt = le32(b + p + 0x1c);
        t->w = le32(b + p + 0x24);
        t->h = le32(b + p + 0x28);
        t->blkh = le32(b + p + 0x34);
        t->size = le32(b + p + 0x50);
        uint64_t np = le64(b + p + 0x60), mips = le64(b + p + 0x70);
        if (np + 2 > n || mips + 8 > n || !t->w || !t->h || t->w > 4096 || t->h > 4096 || t->blkh > 5) continue;
        uint16_t ln = le16(b + np);
        if (!ln || np + 2 + ln >= n || b[np + 2 + ln]) continue;  /* names are stored with a terminator after them */
        t->name = (const char*)b + np + 2;
        t->off = le64(b + mips);
        if (t->off > n || t->size > n - t->off) continue;
        k++;
    }
    a->n = k;
    qsort(a->tex, (size_t)k, sizeof(ArtTex), tex_cmp);
    return k > 0;
}

static void art_load_one(int f) {
    ArtFile* a = &g_art[f];
    if (!a->z || !g_api || g_api->version < 3 || !g_api->zstd_decompress) return;
    int64_t want = g_api->zstd_decompress(a->z, a->zn, NULL, 0);
    uint64_t cap = want > 0 && want <= (256 << 20) ? (uint64_t)want : a->zn * 8;
    for (int tries = 0; tries < 4 && !a->raw; tries++, cap *= 2) {
        if (cap > (256u << 20)) break;
        uint8_t* p = (uint8_t*)malloc((size_t)cap);
        if (!p) break;
        int64_t got = g_api->zstd_decompress(a->z, a->zn, p, cap);
        if (got > 0) {
            uint64_t bn = 0;
            const uint8_t* bt = sarc_bntx(p, (uint64_t)got, &bn);
            if (bt) { a->raw = p; a->bntx = (uint8_t*)bt; a->bn = bn; break; }
            free(p);
            logf_(1, "pictures: %s is not the archive the editor knows", kArtPath[f]);
            return;
        }
        free(p);
        if (want > 0) break;            /* the size was declared: a failure is bad data, not a small buffer */
    }
    if (!a->raw) { logf_(1, "pictures: %s could not be unpacked", kArtPath[f]); return; }
    if (!bntx_parse(a)) { logf_(1, "pictures: no textures read from %s", kArtPath[f]); return; }
    free(a->z);                          /* the unpacked copy is kept instead */
    a->z = NULL;
    a->zn = 0;
}

/* web thread */
static void art_ensure(void) {
    if (g_art_state) return;
    g_art_state = 1;
    int total = 0;
    for (int f = 0; f < ART_N; f++) { art_load_one(f); total += g_art[f].n; }
    if (total) logf_(2, "pictures: %d faces, %d item, %d class, %d skill and %d system icons from the game's files", g_art[ART_FACE].n,
                     g_art[ART_ITEM].n, g_art[ART_JOB].n, g_art[ART_SKILL].n, g_art[ART_SYS].n);
}

/* the texture's index in its file, or -1 */
static int art_find(int f, const char* name) {
    const ArtFile* a = &g_art[f];
    int lo = 0, hi = a->n - 1;
    while (name && name[0] && lo <= hi) {
        int mid = (lo + hi) / 2, c = strcmp(name, a->tex[mid].name);
        if (!c) return mid;
        if (c < 0) hi = mid - 1; else lo = mid + 1;
    }
    return -1;
}

/* ---- decoding ---- */
/* the byte at (xb, y) of a block-linear surface: xb in bytes along a row, y in rows (of blocks for compressed formats) */
static uint64_t gob_addr(uint32_t xb, uint32_t y, uint32_t gobs_x, uint32_t bh) {
    uint64_t gob = (uint64_t)(y / (8 * bh)) * 512 * bh * gobs_x + (uint64_t)(xb / 64) * 512 * bh + (uint64_t)((y % (8 * bh)) / 8) * 512;
    return gob + ((xb & 15) | (y & 1) << 4 | ((y >> 1) & 1) << 5 | ((xb >> 4) & 1) << 6 | ((y >> 2) & 1) << 7 | ((xb >> 5) & 1) << 8);
}

/* the texture as w * h RGBA pixels (malloc'd), or NULL */
static uint8_t* art_rgba(const ArtFile* a, const ArtTex* t) {
    uint32_t type = t->fmt >> 8, bpb, bw;      /* bytes per block, block width (1: not compressed) */
    switch (type) {
    case 0x0b: bpb = 4; bw = 1; break;          /* R8G8B8A8 */
    case 0x1a: bpb = 8; bw = 4; break;          /* BC1 */
    case 0x1b: case 0x1c: case 0x20: bpb = 16; bw = 4; break;   /* BC2, BC3, BC7 */
    default: return NULL;
    }
    uint32_t wb = (t->w + bw - 1) / bw, hb = (t->h + bw - 1) / bw, row = wb * bpb, gx = (row + 63) / 64, bh = 1u << t->blkh;
    uint64_t need = (uint64_t)((hb + 8 * bh - 1) / (8 * bh)) * 512 * bh * gx;
    if (need > t->size) return NULL;
    const uint8_t* src = a->bntx + t->off;
    uint8_t* out = (uint8_t*)malloc((size_t)t->w * t->h * 4);
    if (!out) return NULL;
    uint8_t blk[16], px[4 * 4 * 4];
    for (uint32_t by = 0; by < hb; by++)
        for (uint32_t bx = 0; bx < wb; bx++) {
            for (uint32_t i = 0; i < bpb; i++) blk[i] = src[gob_addr(bx * bpb + i, by, gx, bh)];
            if (bw == 1) { memcpy(out + ((size_t)by * t->w + bx) * 4, blk, 4); continue; }
            if (type == 0x1a) bcdec_bc1(blk, px, 16);
            else if (type == 0x1b) bcdec_bc2(blk, px, 16);
            else if (type == 0x1c) bcdec_bc3(blk, px, 16);
            else bcdec_bc7(blk, px, 16);
            for (uint32_t y = 0; y < 4; y++) {
                uint32_t oy = by * 4 + y;
                if (oy >= t->h) break;
                for (uint32_t x = 0; x < 4; x++) {
                    uint32_t ox = bx * 4 + x;
                    if (ox < t->w) memcpy(out + ((size_t)oy * t->w + ox) * 4, px + (y * 4 + x) * 4, 4);
                }
            }
        }
    return out;
}

/* the class icon: the sprite, with its "_Clr" mask (white where the army colour goes) laid over it in the player army's blue */
static void art_tint(uint8_t* px, const uint8_t* mask, uint32_t n) {
    static const float kBlue[3] = {0.27f, 0.55f, 1.0f};
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t* m = mask + 4 * i;
        if (!m[3]) continue;
        uint8_t* p = px + 4 * i;
        float ma = m[3] / 255.0f, pa = p[3] / 255.0f, oa = ma + pa * (1 - ma);
        for (int c = 0; c < 3; c++) {
            float mc = m[c] / 255.0f * kBlue[c];
            float v = (mc * ma + p[c] / 255.0f * pa * (1 - ma)) / (oa > 0 ? oa : 1);
            p[c] = (uint8_t)(v * 255.0f + 0.5f);
        }
        p[3] = (uint8_t)(oa * 255.0f + 0.5f);
    }
}

/* ---- PNG (stored deflate blocks: the page is on this PC, so size does not matter and the encoder stays tiny) ---- */
static uint32_t crc32_of(const uint8_t* p, size_t n, uint32_t c) {
    static uint32_t tab[256];
    static int init = 0;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) { uint32_t v = i; for (int k = 0; k < 8; k++) v = v & 1 ? 0xedb88320u ^ (v >> 1) : v >> 1; tab[i] = v; }
        init = 1;
    }
    c = ~c;
    while (n--) c = tab[(c ^ *p++) & 0xff] ^ (c >> 8);
    return ~c;
}
static void be32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void png_chunk(Buf* b, const char* type, const uint8_t* data, uint32_t n) {
    uint8_t h[8];
    be32(h, n);
    memcpy(h + 4, type, 4);
    bmem(b, (const char*)h, 8);
    if (n) bmem(b, (const char*)data, n);
    uint32_t c = crc32_of((const uint8_t*)type, 4, 0);
    if (n) c = crc32_of(data, n, c);
    be32(h, c);
    bmem(b, (const char*)h, 4);
}
static void png_rgba(Buf* b, const uint8_t* px, uint32_t w, uint32_t h) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    bmem(b, (const char*)sig, 8);
    uint8_t ihdr[13];
    be32(ihdr, w);
    be32(ihdr + 4, h);
    ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    png_chunk(b, "IHDR", ihdr, 13);
    size_t raw = (size_t)h * (1 + 4 * (size_t)w), blocks = (raw + 65534) / 65535;
    size_t zn = 2 + raw + 5 * blocks + 4;
    uint8_t* z = (uint8_t*)malloc(zn);
    if (!z) { b->bad = 1; return; }
    size_t o = 0, left = raw, row = 1 + 4 * (size_t)w, pos = 0;
    uint32_t s1 = 1, s2 = 0;
    z[o++] = 0x78; z[o++] = 0x01;
    while (left) {
        uint16_t k = (uint16_t)(left > 65535 ? 65535 : left);
        z[o++] = left == k;
        z[o++] = (uint8_t)k; z[o++] = (uint8_t)(k >> 8); z[o++] = (uint8_t)~k; z[o++] = (uint8_t)(~k >> 8);
        for (uint16_t i = 0; i < k; i++, pos++) {
            size_t y = pos / row, x = pos % row;
            uint8_t v = x ? px[y * 4 * (size_t)w + x - 1] : 0;   /* filter 0 (none) at the start of each row */
            z[o++] = v;
            s1 = (s1 + v) % 65521;
            s2 = (s2 + s1) % 65521;
        }
        left -= k;
    }
    be32(z + o, s2 << 16 | s1);
    o += 4;
    png_chunk(b, "IDAT", z, (uint32_t)o);
    free(z);
    png_chunk(b, "IEND", NULL, 0);
}

/* GET /art/<key>/<index>.png: 1 when answered with a picture in b */
static int art_png(char key, int idx, Buf* b) {
    art_ensure();
    int f = -1;
    for (int i = 0; i < ART_N; i++) if (kArtKey[i] == key) f = i;
    if (f < 0 || idx < 0 || idx >= g_art[f].n) return 0;
    const ArtFile* a = &g_art[f];
    const ArtTex* t = &a->tex[idx];
    uint8_t* px = art_rgba(a, t);
    if (!px) return 0;
    if (f == ART_JOB) {
        char mname[160];
        snprintf(mname, sizeof mname, "%s_Clr", t->name);
        int m = art_find(ART_JOB, mname);
        if (m >= 0 && a->tex[m].w == t->w && a->tex[m].h == t->h) {
            uint8_t* mp = art_rgba(a, &a->tex[m]);
            if (mp) { art_tint(px, mp, t->w * t->h); free(mp); }
        }
    }
    png_rgba(b, px, t->w, t->h);
    free(px);
    return !b->bad;
}

/* ---- names -> indexes for the page (web thread) ---- */
/* the face's index for a face name ("FID_..."), -1 when the game draws that face another way (some have no picture here) */
static int art_face(const char* fid) { art_ensure(); return art_find(ART_FACE, fid); }

/* the item icon's index: the name the game's own function gives, else without its rarity, then without "remains", then the plain item
 * icon (the game has no picture for a few of the names it can make) */
static int art_item(const char* icon) {
    art_ensure();
    if (!icon || !icon[0]) return -1;
    int i = art_find(ART_ITEM, icon);
    if (i >= 0) return i;
    char s[96];
    snprintf(s, sizeof s, "%s", icon);
    static const char* const kTail[] = {"_\xe3\x83\xac\xe3\x82\xa2" "1", "_\xe3\x83\xac\xe3\x82\xa2" "2", "_\xe9\x81\xba\xe9\xaa\xb8"};  /* _レア1 _レア2 _遺骸 */
    for (int pass = 0; pass < 3; pass++) {
        size_t n = strlen(s);
        for (int k = 0; k < 3; k++) {
            size_t tl = strlen(kTail[k]);
            if (n > tl && !strcmp(s + n - tl, kTail[k])) { s[n - tl] = 0; break; }
        }
        if ((i = art_find(ART_ITEM, s)) >= 0) return i;
    }
    return strncmp(icon, "IconItem_", 9) ? -1 : art_find(ART_ITEM, "IconItem_\xe9\x81\x93\xe5\x85\xb7");   /* IconItem_道具 */
}

/* the class icon's index: as the game's class icon code does, the class ID without "下馬" (dismounted), with 男 / 女 for the unit's
 * gender when that sprite exists, else the plain one, else the other gender's */
static int art_job(const char* jid, int gender) {
    art_ensure();
    if (!jid || strncmp(jid, "JID_", 4)) return -1;
    char base[96], s[112];
    snprintf(base, sizeof base, "%s", jid);
    char* cut = strstr(base, "\xe4\xb8\x8b\xe9\xa6\xac");   /* 下馬 */
    if (cut) *cut = 0;
    static const char* const kSex[3] = {"", "\xe7\x94\xb7", "\xe5\xa5\xb3"};   /* 男 女 */
    int i;
    if (gender == 1 || gender == 2) { snprintf(s, sizeof s, "%s%s", base, kSex[gender]); if ((i = art_find(ART_JOB, s)) >= 0) return i; }
    if ((i = art_find(ART_JOB, base)) >= 0) return i;
    snprintf(s, sizeof s, "%s%s", base, kSex[gender == 2 ? 1 : 2]);
    if ((i = art_find(ART_JOB, s)) >= 0) return i;
    snprintf(s, sizeof s, "%s%s", base, kSex[1]);
    return art_find(ART_JOB, s);
}

/* the skill icon's index for a skill ID ("SID_...") */
static int art_skill(const char* sid) {
    art_ensure();
    if (!sid || strncmp(sid, "SID_", 4)) return -1;
    static const char* const kPre[] = {"IconSkill_", "IconBlood_", "IconLegion_"};
    char s[128];
    for (int k = 0; k < 3; k++) {
        snprintf(s, sizeof s, "%s%s", kPre[k], sid);
        int i = art_find(ART_SKILL, s);
        if (i >= 0) return i;
    }
    return -1;
}

/* the game's skill rank icons, by track (the editor's order: sword, lance, axe, bow, brawl, black magic, white magic, special,
 * infantry, riding, armor, flying, command), and its rank letters by the unit's rank value (0x1875d50: the table at 0x21217f0,
 * 0 "Disable", 1 E, 2 E+ ... 11 S, 12 S+) */
static const char* const kMasteryIcon[N_TRACKS] = {"IconMastery_Sword^q", "IconMastery_Lance^q", "IconMastery_Axe^q", "IconMastery_Bow^q",
    "IconMastery_Fist^q", "IconMastery_Black^q", "IconMastery_White^q", "IconMastery_Special^q", "IconMastery_Foot^q",
    "IconMastery_Cavalry^q", "IconMastery_Heavy^q", "IconMastery_Fly^q", "IconMastery_Tactics^q"};
static const char* const kRankLetter[13] = {"Disable", "E", "EP", "D", "DP", "C", "CP", "B", "BP", "A", "AP", "S", "SP"};
static int art_rank(int r) {
    if (r < 0 || r > 12) return -1;
    char s[48];
    snprintf(s, sizeof s, "IconMasteryLv_%s^q", kRankLetter[r]);
    return art_find(ART_SYS, s);
}

/* the item icons the page uses as pictures of their own: the mount kinds (1 horse, 2 Ornius, 3 pegasus, 4 Bau, 5 elephant) and the
 * weapon tracks (sword ... special; older pages, before the rank icons) */
static const char* const kRideIcon[6] = {NULL, "IconAnimal_\xe9\xa8\x8e\xe9\xa6\xac", "IconAnimal_\xe9\xa7\x9d\xe9\xb3\xa5",
                                         "IconAnimal_\xe5\xa4\xa9\xe9\xa6\xac", "IconAnimal_\xe9\xa3\x9b\xe7\xab\x9c",
                                         "IconAnimal_\xe6\x88\xa6\xe8\xb1\xa1"};   /* 騎馬 駝鳥 天馬 飛竜 戦象 */
static const char* const kTrackIcon[8] = {"IconItem_\xe5\x89\xa3", "IconItem_\xe6\xa7\x8d", "IconItem_\xe6\x96\xa7",
                                          "IconItem_\xe5\xbc\x93", "IconItem_\xe6\xa0\xbc\xe9\x97\x98", "IconItem_\xe9\xbb\x92\xe9\xad\x94",
                                          "IconItem_\xe7\x99\xbd\xe9\xad\x94", "IconItem_\xe7\x89\xb9\xe6\xae\x8a"};
                                          /* 剣 槍 斧 弓 格闘 黒魔 白魔 特殊 */
