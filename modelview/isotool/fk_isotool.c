/*
 * fk_isotool: writes a patched COPY of the user's own Yu-Gi-Oh! The Falsebound Kingdom disc image (GYFEA4) with replaced files
 * or archive records, the same replacement as a PC-port mod folder, and small patch files (.fkp) that carry only what is new so a
 * modder can share a change without sharing the game. The input image is only ever read. See port/modelview/IMPORT.md.
 *
 *   fk_isotool info   --disc <iso>
 *   fk_isotool patch  --disc <iso> --out <new.iso> [--file <disc path>=<local file>]... [--record <disc path>:<index>=<local file>]...
 *                     [--patch <mod.fkp>]... [--mod-dir <mods/Name>]
 *   fk_isotool make-patch --disc <iso> --out <mod.fkp> [--file ...] [--record ...] [--name <text>]
 *   fk_isotool verify --disc <iso> --patched <new.iso>
 *
 * Plain .iso / .gcm images only (1,459,978,240 bytes). Records: archives whose records sit at a fixed stride (Model/MONSTER.MRG
 * 0x80000, Texture/PICTURE.MRG and MINIMAP.MRG 0x1240, Texture/GENERAL.MRG and BASE.MRG 0x1840, sd_intr/SECTL.MRG 0x100); a record
 * is written in place and zero-filled to the stride. A whole file that grows is moved to the free area of the disc (between the
 * file system table and the first file, junk on retail images) and the FST entry is updated.
 */
#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#define fseek64 _fseeki64
#define ftell64 _ftelli64
#define MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define fseek64 fseeko
#define ftell64 ftello
#define MKDIR(p) mkdir(p, 0777)
#endif

#define DISC_SIZE 1459978240ull
#define DOL_SHA1 "1fad2150196a99221f9f52bf748eb25b17076825"
#define REF_ISO_SHA1 "4668698865061072a1d2dabf43ae04d2ad3b6ff1" /* the decomp's reference dump (docs/recon.md) */

/* ---- SHA-1 -------------------------------------------------------------------------------------------------------------- */

typedef struct Sha1 {
    uint32_t h[5];
    uint8_t buf[64];
    uint64_t len;
    int n;
} Sha1;

static uint32_t rol(uint32_t x, int k)
{
    return (x << k) | (x >> (32 - k));
}

static void sha1_block(uint32_t h[5], const uint8_t* p)
{
    uint32_t w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    }
    for (i = 16; i < 80; i++) {
        w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    for (i = 0; i < 80; i++) {
        uint32_t f, k, t;

        if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
        else { f = b ^ c ^ d; k = 0xCA62C1D6; }
        t = rol(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rol(b, 30);
        b = a;
        a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}

static void sha1_init(Sha1* s)
{
    s->h[0] = 0x67452301; s->h[1] = 0xEFCDAB89; s->h[2] = 0x98BADCFE; s->h[3] = 0x10325476; s->h[4] = 0xC3D2E1F0;
    s->len = 0;
    s->n = 0;
}

static void sha1_add(Sha1* s, const void* data, size_t n)
{
    const uint8_t* p = (const uint8_t*)data;

    s->len += n;
    while (n > 0) {
        if (s->n == 0 && n >= 64) {
            sha1_block(s->h, p);
            p += 64;
            n -= 64;
            continue;
        }
        s->buf[s->n++] = *p++;
        n--;
        if (s->n == 64) {
            sha1_block(s->h, s->buf);
            s->n = 0;
        }
    }
}

static void sha1_end(Sha1* s, uint8_t out[20])
{
    uint64_t bits = s->len * 8;
    uint8_t pad = 0x80, z = 0, lb[8];
    int i;

    sha1_add(s, &pad, 1);
    while (s->n != 56) {
        sha1_add(s, &z, 1);
    }
    for (i = 0; i < 8; i++) {
        lb[i] = (uint8_t)(bits >> (56 - 8 * i));
    }
    sha1_add(s, lb, 8);
    for (i = 0; i < 5; i++) {
        out[i * 4] = (uint8_t)(s->h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(s->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(s->h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)s->h[i];
    }
}

static void sha1_hex(const void* d, size_t n, char hex[41])
{
    Sha1 s;
    uint8_t o[20];
    int i;

    sha1_init(&s);
    sha1_add(&s, d, n);
    sha1_end(&s, o);
    for (i = 0; i < 20; i++) {
        sprintf(hex + i * 2, "%02x", o[i]);
    }
}

/* ---- the disc ----------------------------------------------------------------------------------------------------------- */

static uint32_t be32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void wbe32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

typedef struct DFile {
    char path[256];
    int entry;         /* FST entry index */
    uint32_t off, size;
} DFile;

typedef struct Disc {
    FILE* f;
    uint64_t size;
    uint8_t boot[0x440];
    uint32_t fst_off, fst_size, dol_off;
    uint8_t* fst;
    DFile* files;
    int n_files;
} Disc;

static int disc_read(Disc* d, uint64_t off, void* dst, size_t n)
{
    return fseek64(d->f, (int64_t)off, SEEK_SET) == 0 && fread(dst, 1, n, d->f) == n;
}

static void fst_walk(Disc* d, int i, int end, const char* prefix, int* cap)
{
    uint32_t n = be32(d->fst + 8);
    const char* strs = (const char*)d->fst + n * 12;

    while (i < end) {
        const uint8_t* e = d->fst + (size_t)i * 12;
        const char* name = strs + (be32(e) & 0xFFFFFF);
        char path[256];

        snprintf(path, sizeof(path), "%s%s", prefix, name);
        if (e[0] != 0) {
            char sub[256];

            snprintf(sub, sizeof(sub), "%s/", path);
            fst_walk(d, i + 1, (int)be32(e + 8), sub, cap);
            i = (int)be32(e + 8);
        } else {
            if (d->n_files == *cap) {
                *cap = *cap * 2 + 64;
                d->files = (DFile*)realloc(d->files, (size_t)*cap * sizeof(DFile));
            }
            snprintf(d->files[d->n_files].path, sizeof(d->files[0].path), "%s", path);
            d->files[d->n_files].entry = i;
            d->files[d->n_files].off = be32(e + 4);
            d->files[d->n_files].size = be32(e + 8);
            d->n_files++;
            i++;
        }
    }
}

static int disc_open(Disc* d, const char* path, int check)
{
    int cap = 0;

    memset(d, 0, sizeof(*d));
    d->f = fopen(path, "rb");
    if (d->f == NULL) {
        fprintf(stderr, "cannot open %s\n", path);
        return 0;
    }
    fseek64(d->f, 0, SEEK_END);
    d->size = (uint64_t)ftell64(d->f);
    if (!disc_read(d, 0, d->boot, sizeof(d->boot))) {
        fprintf(stderr, "%s: too short\n", path);
        return 0;
    }
    if (memcmp(d->boot, "GYFEA4", 6) != 0 || be32(d->boot + 0x1C) != 0xC2339F3D) {
        fprintf(stderr, "%s: not Yu-Gi-Oh! The Falsebound Kingdom (USA, GYFEA4); only plain .iso/.gcm images are read\n", path);
        if (check) {
            return 0;
        }
    }
    d->dol_off = be32(d->boot + 0x420);
    d->fst_off = be32(d->boot + 0x424);
    d->fst_size = be32(d->boot + 0x428);
    d->fst = (uint8_t*)malloc(d->fst_size + 1);
    if (d->fst_size < 12 || !disc_read(d, d->fst_off, d->fst, d->fst_size)) {
        fprintf(stderr, "%s: no file system table\n", path);
        return 0;
    }
    fst_walk(d, 1, (int)be32(d->fst + 8), "", &cap);
    if (check) {
        /* main.dol must be the retail one: the size from its header, then its SHA-1 */
        uint8_t hdr[0x100];
        uint32_t end = 0;
        int i;

        disc_read(d, d->dol_off, hdr, sizeof(hdr));
        for (i = 0; i < 18; i++) {
            uint32_t o = be32(hdr + i * 4), s = be32(hdr + 0x90 + i * 4);

            if (o + s > end) {
                end = o + s;
            }
        }
        {
            uint8_t* dol = (uint8_t*)malloc(end + 1);
            char hex[41];

            if (end == 0 || end > 0x800000 || !disc_read(d, d->dol_off, dol, end)) {
                fprintf(stderr, "%s: cannot read main.dol\n", path);
                free(dol);
                return 0;
            }
            sha1_hex(dol, end, hex);
            free(dol);
            if (strcmp(hex, DOL_SHA1) != 0) {
                fprintf(stderr, "%s: main.dol SHA-1 %s is not the retail one (%s)\n", path, hex, DOL_SHA1);
                return 0;
            }
        }
    }
    return 1;
}

static void disc_close(Disc* d)
{
    if (d->f != NULL) {
        fclose(d->f);
    }
    free(d->fst);
    free(d->files);
    memset(d, 0, sizeof(*d));
}

static int str_ieq(const char* a, const char* b)
{
    for (; *a && *b; a++, b++) {
        char x = *a == '\\' ? '/' : *a, y = *b == '\\' ? '/' : *b;

        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) {
            return 0;
        }
    }
    return *a == *b;
}

static DFile* find_file(Disc* d, const char* path)
{
    int i;

    for (i = 0; i < d->n_files; i++) {
        if (str_ieq(d->files[i].path, path)) {
            return &d->files[i];
        }
    }
    return NULL;
}

/* fixed-stride record archives (the game's own reads: port/docs/mods.md "Archives with records") */
static uint32_t record_stride(const char* path)
{
    static const struct { const char* p; uint32_t s; } t[] = {
        { "Model/MONSTER.MRG", 0x80000 }, { "Texture/PICTURE.MRG", 0x1240 }, { "Texture/MINIMAP.MRG", 0x1240 },
        { "Texture/GENERAL.MRG", 0x1840 }, { "Texture/BASE.MRG", 0x1840 }, { "sd_intr/SECTL.MRG", 0x100 },
    };
    size_t i;

    for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        if (str_ieq(t[i].p, path)) {
            return t[i].s;
        }
    }
    return 0;
}

static uint8_t* read_local(const char* path, size_t* n)
{
    FILE* f = fopen(path, "rb");
    int64_t len;
    uint8_t* d;

    if (f == NULL) {
        return NULL;
    }
    fseek64(f, 0, SEEK_END);
    len = ftell64(f);
    fseek64(f, 0, SEEK_SET);
    d = (uint8_t*)malloc((size_t)len + 1);
    if (len < 0 || fread(d, 1, (size_t)len, f) != (size_t)len) {
        fclose(f);
        free(d);
        return NULL;
    }
    fclose(f);
    *n = (size_t)len;
    return d;
}

/* ---- replacements ------------------------------------------------------------------------------------------------------- */

typedef struct Repl {
    char path[256];
    int record;       /* -1 = the whole file */
    uint8_t* data;
    size_t size;
} Repl;

typedef struct Job {
    Repl* r;
    int n;
} Job;

static void job_add(Job* j, const char* path, int record, uint8_t* data, size_t size)
{
    int i;

    for (i = 0; i < j->n; i++) { /* a later replacement of the same target wins */
        if (str_ieq(j->r[i].path, path) && j->r[i].record == record) {
            free(j->r[i].data);
            j->r[i].data = data;
            j->r[i].size = size;
            return;
        }
    }
    j->r = (Repl*)realloc(j->r, (size_t)(j->n + 1) * sizeof(Repl));
    snprintf(j->r[j->n].path, sizeof(j->r[0].path), "%s", path);
    j->r[j->n].record = record;
    j->r[j->n].data = data;
    j->r[j->n].size = size;
    j->n++;
}

/* "--file <disc path>=<local>" / "--record <disc path>:<index>=<local>" */
static int parse_repl(Disc* d, Job* j, const char* arg, int is_record)
{
    const char* eq = strrchr(arg, '=');
    char target[256];
    int rec = -1;
    uint8_t* data;
    size_t n = 0;
    DFile* df;

    if (eq == NULL || (size_t)(eq - arg) >= sizeof(target)) {
        fprintf(stderr, "bad replacement '%s' (expected <disc path>%s=<file>)\n", arg, is_record ? ":<index>" : "");
        return 0;
    }
    snprintf(target, sizeof(target), "%.*s", (int)(eq - arg), arg);
    if (is_record) {
        char* c = strrchr(target, ':');

        if (c == NULL) {
            fprintf(stderr, "bad record '%s'\n", arg);
            return 0;
        }
        *c = '\0';
        rec = (int)strtol(c + 1, NULL, 0);
    }
    df = find_file(d, target);
    if (df == NULL) {
        fprintf(stderr, "the disc has no file %s\n", target);
        return 0;
    }
    data = read_local(eq + 1, &n);
    if (data == NULL) {
        fprintf(stderr, "cannot read %s\n", eq + 1);
        return 0;
    }
    if (is_record) {
        uint32_t st = record_stride(df->path);

        if (st == 0) {
            fprintf(stderr, "%s has no fixed-size records the tool knows; replace the whole file\n", df->path);
            free(data);
            return 0;
        }
        if (rec < 0 || (uint64_t)(rec + 1) * st > df->size) {
            fprintf(stderr, "%s has no record %d (%u records)\n", df->path, rec, df->size / st);
            free(data);
            return 0;
        }
        if (n > st) {
            fprintf(stderr, "%s record %d: %zu bytes, the record holds 0x%X\n", df->path, rec, n, st);
            free(data);
            return 0;
        }
        if (st == 0x80000 && (n < 4 || be32(data) != n)) {
            fprintf(stderr, "warning: %s is not an archive whose first word is its size (%zu bytes)\n", eq + 1, n);
        }
    }
    job_add(j, df->path, rec, data, n);
    return 1;
}

/* ---- patch files (.fkp) ------------------------------------------------------------------------------------------------- */
/*
 * "FKP1", u32 count, then per entry: u16 path length, path, s32 record (-1 = whole file), 20-byte SHA-1 of the original bytes
 * (the record's stride or the whole file, as on the user's disc), u32 result size, 20-byte SHA-1 of the result, u32 op count,
 * ops: u8 0 = COPY (u32 source offset, u32 length) from the original bytes, u8 1 = ADD (u32 length, bytes). Big-endian.
 * Only ADD carries data; COPY points into the user's own disc, so a patch holds nothing of the game but what the modder changed
 * (plus the bytes the change moves around, such as rewritten pointer words).
 */

typedef struct Buf {
    uint8_t* d;
    size_t n, cap;
} Buf;

static void put(Buf* b, const void* p, size_t n)
{
    if (b->n + n > b->cap) {
        b->cap = (b->n + n) * 2 + 4096;
        b->d = (uint8_t*)realloc(b->d, b->cap);
    }
    memcpy(b->d + b->n, p, n);
    b->n += n;
}

static void put32(Buf* b, uint32_t v)
{
    uint8_t t[4];

    wbe32(t, v);
    put(b, t, 4);
}

static void sha1_raw(const void* d, size_t n, uint8_t out[20])
{
    Sha1 s;

    sha1_init(&s);
    sha1_add(&s, d, n);
    sha1_end(&s, out);
}

#define MIN_COPY 16

static uint32_t h16(const uint8_t* p)
{
    uint32_t h = 2166136261u;
    int i;

    for (i = 0; i < MIN_COPY; i++) {
        h = (h ^ p[i]) * 16777619u;
    }
    return h;
}

/* greedy delta of `dst` against `src` (hash of every 16-byte window of the source at 4-byte steps) */
static void delta(Buf* out, const uint8_t* src, size_t sn, const uint8_t* dst, size_t dn, uint32_t* n_ops, size_t* added)
{
    size_t hcap = 1, i;
    int64_t* head;
    int64_t* next;
    size_t pos = 0, lit = 0;

    while (hcap < sn / 2 + 16) {
        hcap <<= 1;
    }
    head = (int64_t*)malloc(hcap * sizeof(int64_t));
    next = (int64_t*)malloc((sn / 4 + 1) * sizeof(int64_t));
    for (i = 0; i < hcap; i++) {
        head[i] = -1;
    }
    for (i = 0; i + MIN_COPY <= sn; i += 4) {
        uint32_t h = h16(src + i) & (uint32_t)(hcap - 1);

        next[i / 4] = head[h];
        head[h] = (int64_t)i;
    }
    *n_ops = 0;
    *added = 0;
#define FLUSH_LIT()                                                                                                                   \
    if (lit > 0) {                                                                                                                    \
        uint8_t t = 1;                                                                                                                \
        put(out, &t, 1);                                                                                                              \
        put32(out, (uint32_t)lit);                                                                                                    \
        put(out, dst + pos - lit, lit);                                                                                               \
        *added += lit;                                                                                                                \
        (*n_ops)++;                                                                                                                   \
        lit = 0;                                                                                                                      \
    }
    while (pos < dn) {
        size_t best_len = 0, best_off = 0;

        if (pos + MIN_COPY <= dn) {
            int64_t c = head[h16(dst + pos) & (uint32_t)(hcap - 1)];
            int tries = 0;

            while (c >= 0 && tries++ < 64) {
                size_t l = 0;

                while ((size_t)c + l < sn && pos + l < dn && src[c + l] == dst[pos + l]) {
                    l++;
                }
                if (l > best_len) {
                    best_len = l;
                    best_off = (size_t)c;
                }
                c = next[c / 4];
            }
        }
        if (best_len >= MIN_COPY) {
            uint8_t t = 0;

            FLUSH_LIT();
            put(out, &t, 1);
            put32(out, (uint32_t)best_off);
            put32(out, (uint32_t)best_len);
            (*n_ops)++;
            pos += best_len;
        } else {
            pos++;
            lit++;
        }
    }
    FLUSH_LIT();
#undef FLUSH_LIT
    free(head);
    free(next);
}

/* the original bytes a replacement applies to: the record (its whole stride) or the whole file */
static uint8_t* original_of(Disc* d, const Repl* r, size_t* n)
{
    DFile* df = find_file(d, r->path);
    uint32_t st = r->record >= 0 ? record_stride(df->path) : 0;
    uint64_t off = df->off + (r->record >= 0 ? (uint64_t)r->record * st : 0);
    size_t len = r->record >= 0 ? st : df->size;
    uint8_t* b = (uint8_t*)malloc(len + 1);

    if (!disc_read(d, off, b, len)) {
        free(b);
        return NULL;
    }
    *n = len;
    return b;
}

static int make_patch(Disc* d, Job* j, const char* out_path, const char* name)
{
    Buf b = { 0 };
    int i;
    FILE* f;

    put(&b, "FKP1", 4);
    put32(&b, (uint32_t)j->n);
    for (i = 0; i < j->n; i++) {
        const Repl* r = &j->r[i];
        size_t on = 0, added = 0;
        uint8_t* orig = original_of(d, r, &on);
        uint8_t sha[20];
        uint32_t n_ops = 0;
        Buf ops = { 0 };
        uint16_t pl = (uint16_t)strlen(r->path);
        uint8_t t2[2] = { (uint8_t)(pl >> 8), (uint8_t)pl };

        if (orig == NULL) {
            fprintf(stderr, "cannot read %s from the disc\n", r->path);
            return 0;
        }
        put(&b, t2, 2);
        put(&b, r->path, pl);
        put32(&b, (uint32_t)r->record);
        sha1_raw(orig, on, sha);
        put(&b, sha, 20);
        put32(&b, (uint32_t)r->size);
        sha1_raw(r->data, r->size, sha);
        put(&b, sha, 20);
        delta(&ops, orig, on, r->data, r->size, &n_ops, &added);
        put32(&b, n_ops);
        put(&b, ops.d, ops.n);
        printf("%s%s%d: %zu bytes, %u ops, %zu new bytes (%.1f%%), the rest copied from the user's disc\n", r->path, r->record >= 0 ? " record " : "",
               r->record, r->size, n_ops, added, r->size ? 100.0 * (double)added / (double)r->size : 0.0);
        free(ops.d);
        free(orig);
    }
    (void)name;
    f = fopen(out_path, "wb");
    if (f == NULL || fwrite(b.d, 1, b.n, f) != b.n) {
        fprintf(stderr, "cannot write %s\n", out_path);
        if (f != NULL) {
            fclose(f);
        }
        return 0;
    }
    fclose(f);
    printf("wrote %s (%zu bytes)\n", out_path, b.n);
    free(b.d);
    return 1;
}

static int load_patch(Disc* d, Job* j, const char* path)
{
    size_t n = 0, p = 8;
    uint8_t* b = read_local(path, &n);
    uint32_t cnt, i;

    if (b == NULL || n < 8 || memcmp(b, "FKP1", 4) != 0) {
        fprintf(stderr, "%s is not an fk_isotool patch\n", path);
        free(b);
        return 0;
    }
    cnt = be32(b + 4);
    for (i = 0; i < cnt; i++) {
        char tpath[256];
        uint32_t pl, out_size, n_ops, k;
        int32_t rec;
        uint8_t want_src[20], want_out[20], got[20];
        uint8_t* orig;
        uint8_t* outb;
        size_t on = 0, w = 0;
        Repl tmp;

        if (p + 2 > n) goto bad;
        pl = (uint32_t)(b[p] << 8 | b[p + 1]);
        p += 2;
        if (p + pl + 52 > n || pl >= sizeof(tpath)) goto bad;
        memcpy(tpath, b + p, pl);
        tpath[pl] = '\0';
        p += pl;
        rec = (int32_t)be32(b + p);
        memcpy(want_src, b + p + 4, 20);
        out_size = be32(b + p + 24);
        memcpy(want_out, b + p + 28, 20);
        n_ops = be32(b + p + 48);
        p += 52;
        if (find_file(d, tpath) == NULL) {
            fprintf(stderr, "%s: the disc has no %s\n", path, tpath);
            free(b);
            return 0;
        }
        snprintf(tmp.path, sizeof(tmp.path), "%s", find_file(d, tpath)->path);
        tmp.record = rec;
        orig = original_of(d, &tmp, &on);
        sha1_raw(orig, on, got);
        if (memcmp(got, want_src, 20) != 0) {
            fprintf(stderr, "%s: %s%s differs from the disc the patch was made for (another version or an already modified disc)\n", path, tpath,
                    rec >= 0 ? " record" : "");
            free(orig);
            free(b);
            return 0;
        }
        outb = (uint8_t*)malloc((size_t)out_size + 1);
        for (k = 0; k < n_ops; k++) {
            if (p + 5 > n) goto bad;
            if (b[p] == 0) {
                uint32_t so, len;

                if (p + 9 > n) goto bad;
                so = be32(b + p + 1);
                len = be32(b + p + 5);

                if ((uint64_t)so + len > on || w + len > out_size) goto bad;
                memcpy(outb + w, orig + so, len);
                w += len;
                p += 9;
            } else {
                uint32_t len = be32(b + p + 1);

                if (p + 5 + len > n || w + len > out_size) goto bad;
                memcpy(outb + w, b + p + 5, len);
                w += len;
                p += 5 + len;
            }
        }
        sha1_raw(outb, w, got);
        if (w != out_size || memcmp(got, want_out, 20) != 0) {
            fprintf(stderr, "%s: %s rebuilt wrongly (damaged patch)\n", path, tpath);
            free(outb);
            free(orig);
            free(b);
            return 0;
        }
        free(orig);
        job_add(j, tmp.path, rec, outb, out_size);
        printf("patch %s: %s%s%d (%u bytes) rebuilt from the disc\n", path, tmp.path, rec >= 0 ? " record " : "", rec, out_size);
    }
    free(b);
    return 1;
bad:
    fprintf(stderr, "%s: damaged patch\n", path);
    free(b);
    return 0;
}

/* ---- writing the patched copy ------------------------------------------------------------------------------------------- */

typedef struct Span {
    uint64_t off;
    const uint8_t* data;
    size_t n;     /* bytes of data */
    size_t len;   /* bytes the span covers (zero-filled past n) */
} Span;

static int cmp_span(const void* a, const void* b)
{
    const Span* x = (const Span*)a;
    const Span* y = (const Span*)b;

    return x->off < y->off ? -1 : (x->off > y->off ? 1 : 0);
}

static int write_patched(Disc* d, Job* j, const char* out_path)
{
    Span* sp = (Span*)calloc((size_t)j->n + 2, sizeof(Span));
    int ns = 0, i;
    uint8_t* fst = (uint8_t*)malloc(d->fst_size);
    uint64_t free_lo, free_hi = DISC_SIZE, pos;
    FILE* o;
    uint8_t* chunk;
    const size_t CH = 4 << 20;

    memcpy(fst, d->fst, d->fst_size);
    /* free area: after the system files (boot, bi2, apploader, main.dol, FST), before the lowest file */
    free_lo = (uint64_t)d->fst_off + be32(d->boot + 0x42C); /* the FST's maximum size */
    {
        /* never below the end of main.dol (its sections from the header) */
        uint8_t hdr[0x100];
        uint64_t dol_end = d->dol_off;
        int k;

        if (disc_read(d, d->dol_off, hdr, sizeof(hdr))) {
            for (k = 0; k < 18; k++) {
                uint64_t e = (uint64_t)d->dol_off + be32(hdr + k * 4) + be32(hdr + 0x90 + k * 4);

                if (e > dol_end) {
                    dol_end = e;
                }
            }
        }
        if (dol_end > free_lo) {
            free_lo = dol_end;
        }
    }
    for (i = 0; i < d->n_files; i++) {
        if (d->files[i].off < free_hi) {
            free_hi = d->files[i].off;
        }
    }
    free_lo = (free_lo + 0x7FFF) & ~0x7FFFull;
    for (i = 0; i < j->n; i++) {
        Repl* r = &j->r[i];
        DFile* df = find_file(d, r->path);
        uint8_t* e = fst + (size_t)df->entry * 12;

        if (r->record >= 0) {
            uint32_t st = record_stride(df->path);

            sp[ns].off = df->off + (uint64_t)r->record * st;
            sp[ns].data = r->data;
            sp[ns].n = r->size;
            sp[ns].len = st;
            ns++;
            printf("%s record %d: %zu bytes at 0x%llX (in place, zero-filled to 0x%X)\n", df->path, r->record, r->size,
                   (unsigned long long)sp[ns - 1].off, st);
            continue;
        }
        if (r->size <= df->size) {
            sp[ns].off = df->off;
            sp[ns].data = r->data;
            sp[ns].n = r->size;
            sp[ns].len = df->size;
            ns++;
            wbe32(e + 8, (uint32_t)r->size);
            printf("%s: %zu bytes in place (was %u)\n", df->path, r->size, df->size);
        } else {
            if (free_lo + r->size > free_hi) {
                fprintf(stderr, "%s: %zu bytes do not fit the free area of the disc (%llu bytes left)\n", df->path, r->size,
                         (unsigned long long)(free_hi - free_lo));
                free(sp);
                free(fst);
                return 0;
            }
            sp[ns].off = free_lo;
            sp[ns].data = r->data;
            sp[ns].n = r->size;
            sp[ns].len = r->size;
            ns++;
            wbe32(e + 4, (uint32_t)free_lo);
            wbe32(e + 8, (uint32_t)r->size);
            printf("%s: %zu bytes (was %u) moved to 0x%llX\n", df->path, r->size, df->size, (unsigned long long)free_lo);
            free_lo = (free_lo + r->size + 0x7FFF) & ~0x7FFFull;
        }
    }
    sp[ns].off = d->fst_off;
    sp[ns].data = fst;
    sp[ns].n = d->fst_size;
    sp[ns].len = d->fst_size;
    ns++;
    qsort(sp, (size_t)ns, sizeof(Span), cmp_span);
    for (i = 0; i + 1 < ns; i++) {
        if (sp[i].off + sp[i].len > sp[i + 1].off) {
            fprintf(stderr, "two replacements overlap at 0x%llX\n", (unsigned long long)sp[i + 1].off);
            free(sp);
            free(fst);
            return 0;
        }
    }
    o = fopen(out_path, "wb");
    if (o == NULL) {
        fprintf(stderr, "cannot create %s\n", out_path);
        free(sp);
        free(fst);
        return 0;
    }
    chunk = (uint8_t*)malloc(CH);
    for (pos = 0; pos < d->size; pos += CH) {
        size_t n = (size_t)(d->size - pos < CH ? d->size - pos : CH);
        int k;

        if (!disc_read(d, pos, chunk, n)) {
            fprintf(stderr, "read error at 0x%llX\n", (unsigned long long)pos);
            fclose(o);
            free(chunk);
            free(sp);
            free(fst);
            return 0;
        }
        for (k = 0; k < ns; k++) {
            uint64_t a = sp[k].off > pos ? sp[k].off : pos, b = sp[k].off + sp[k].len < pos + n ? sp[k].off + sp[k].len : pos + n;
            uint64_t q;

            if (a >= b) {
                continue;
            }
            for (q = a; q < b; q++) {
                uint64_t r = q - sp[k].off;

                chunk[q - pos] = r < sp[k].n ? sp[k].data[r] : 0;
            }
        }
        if (fwrite(chunk, 1, n, o) != n) {
            fprintf(stderr, "write error (disk full?) at 0x%llX\n", (unsigned long long)pos);
            fclose(o);
            free(chunk);
            free(sp);
            free(fst);
            return 0;
        }
    }
    fclose(o);
    free(chunk);
    free(sp);
    free(fst);
    printf("wrote %s\n", out_path);
    return 1;
}

/* the same replacements as a mod folder of the PC port (port/docs/mods.md) */
static int mkdirs(const char* path)
{
    char t[1024];
    size_t i, n;

    snprintf(t, sizeof(t), "%s", path);
    n = strlen(t);
    for (i = 1; i <= n; i++) {
        if (t[i] == '/' || t[i] == '\\' || t[i] == '\0') {
            char c = t[i];

            t[i] = '\0';
            if (!(i == 2 && t[1] == ':')) {
                MKDIR(t);
            }
            t[i] = c;
        }
    }
    return 1;
}

static int write_mod(Job* j, const char* mod_dir, const char* name)
{
    char p[1024];
    int i;
    FILE* f;

    for (i = 0; i < j->n; i++) {
        const Repl* r = &j->r[i];
        char dir[1024];

        if (r->record >= 0) {
            snprintf(dir, sizeof(dir), "%s/files/%s", mod_dir, r->path);
            mkdirs(dir);
            snprintf(p, sizeof(p), "%s/%03d.%s", dir, r->record, strstr(r->path, "MONSTER") ? "dat" : (strstr(r->path, "SECTL") ? "bin" : "tpl"));
        } else {
            const char* sl = strrchr(r->path, '/');

            snprintf(dir, sizeof(dir), "%s/files/%.*s", mod_dir, sl != NULL ? (int)(sl - r->path) : 0, r->path);
            mkdirs(dir);
            snprintf(p, sizeof(p), "%s/files/%s", mod_dir, r->path);
        }
        f = fopen(p, "wb");
        if (f == NULL || fwrite(r->data, 1, r->size, f) != r->size) {
            fprintf(stderr, "cannot write %s\n", p);
            if (f != NULL) {
                fclose(f);
            }
            return 0;
        }
        fclose(f);
        printf("mod file %s\n", p);
    }
    snprintf(p, sizeof(p), "%s/mod.ini", mod_dir);
    f = fopen(p, "r");
    if (f != NULL) {
        fclose(f);
    } else {
        f = fopen(p, "w");
        if (f != NULL) {
            fprintf(f, "name = %s\ndescription = made with fk_isotool\n", name != NULL ? name : "imported model");
            fclose(f);
        }
    }
    return 1;
}

/* ---- verify ------------------------------------------------------------------------------------------------------------- */

static int file_sha(Disc* d, uint32_t off, uint32_t size, char hex[41])
{
    Sha1 s;
    uint8_t* b = (uint8_t*)malloc(1 << 20);
    uint32_t done = 0;
    uint8_t o[20];
    int i;

    sha1_init(&s);
    while (done < size) {
        uint32_t n = size - done < (1u << 20) ? size - done : (1u << 20);

        if (!disc_read(d, (uint64_t)off + done, b, n)) {
            free(b);
            return 0;
        }
        sha1_add(&s, b, n);
        done += n;
    }
    free(b);
    sha1_end(&s, o);
    for (i = 0; i < 20; i++) {
        sprintf(hex + i * 2, "%02x", o[i]);
    }
    return 1;
}

static int verify(Disc* a, Disc* b)
{
    int i, same = 0, changed = 0, bad = 0;

    if (a->n_files != b->n_files || memcmp(a->boot, b->boot, 0x440) != 0 || a->size != b->size) {
        printf("boot block, size or file count differ (%d vs %d files)\n", a->n_files, b->n_files);
        bad++;
    }
    for (i = 0; i < a->n_files && i < b->n_files; i++) {
        DFile* x = &a->files[i];
        DFile* y = &b->files[i];
        char h1[41], h2[41];

        if (strcmp(x->path, y->path) != 0) {
            printf("file %d: %s vs %s\n", i, x->path, y->path);
            bad++;
            continue;
        }
        if (y->off % 4 != 0 || (uint64_t)y->off + y->size > b->size) {
            printf("%s: bad place 0x%X + %u\n", y->path, y->off, y->size);
            bad++;
        }
        if (!file_sha(a, x->off, x->size, h1) || !file_sha(b, y->off, y->size, h2)) {
            printf("%s: read error\n", x->path);
            bad++;
            continue;
        }
        if (x->size == y->size && strcmp(h1, h2) == 0) {
            same++;
        } else {
            changed++;
            printf("changed: %-28s %9u -> %9u bytes at 0x%08X%s  sha1 %s\n", y->path, x->size, y->size, y->off, x->off != y->off ? " (moved)" : "", h2);
            if (record_stride(y->path) != 0 && x->size == y->size) {
                uint32_t st = record_stride(y->path), r;
                uint8_t* p = (uint8_t*)malloc(st);
                uint8_t* q = (uint8_t*)malloc(st);

                for (r = 0; r < x->size / st; r++) {
                    disc_read(a, x->off + (uint64_t)r * st, p, st);
                    disc_read(b, y->off + (uint64_t)r * st, q, st);
                    if (memcmp(p, q, st) != 0) {
                        printf("         record %u differs\n", r);
                    }
                }
                free(p);
                free(q);
            }
        }
    }
    /* files must not overlap */
    for (i = 0; i < b->n_files; i++) {
        int k;

        for (k = i + 1; k < b->n_files; k++) {
            DFile* x = &b->files[i];
            DFile* y = &b->files[k];

            if (x->size && y->size && x->off < y->off + y->size && y->off < x->off + x->size) {
                printf("overlap: %s and %s\n", x->path, y->path);
                bad++;
            }
        }
    }
    printf("verify: %d files identical, %d changed, %d problems\n", same, changed, bad);
    return bad == 0;
}

/* ---- main --------------------------------------------------------------------------------------------------------------- */

static void usage(void)
{
    printf("fk_isotool info --disc <iso>\n"
           "fk_isotool patch --disc <iso> --out <new.iso> [--file <disc path>=<file>]... [--record <disc path>:<index>=<file>]... [--patch <mod.fkp>]...\n"
           "                 [--mod-dir <mods/Name>] [--no-iso]\n"
           "fk_isotool make-patch --disc <iso> --out <mod.fkp> [--file ...] [--record ...]\n"
           "fk_isotool verify --disc <iso> --patched <new.iso>\n"
           "The disc image is only read; the patched copy is a new file (never share it: it is the game).\n");
}

int main(int argc, char** argv)
{
    const char *cmd, *disc = NULL, *out = NULL, *patched = NULL, *mod_dir = NULL, *name = NULL;
    Disc d;
    Job j = { 0 };
    int i, ok = 1, no_iso = 0;

    if (argc < 2) {
        usage();
        return 2;
    }
    cmd = argv[1];
    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--disc") == 0 && i + 1 < argc) disc = argv[++i];
        else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) out = argv[++i];
        else if (strcmp(argv[i], "--patched") == 0 && i + 1 < argc) patched = argv[++i];
        else if (strcmp(argv[i], "--mod-dir") == 0 && i + 1 < argc) mod_dir = argv[++i];
        else if (strcmp(argv[i], "--name") == 0 && i + 1 < argc) name = argv[++i];
        else if (strcmp(argv[i], "--no-iso") == 0) no_iso = 1;
        else if ((strcmp(argv[i], "--file") == 0 || strcmp(argv[i], "--record") == 0 || strcmp(argv[i], "--patch") == 0) && i + 1 < argc) i++;
        else {
            usage();
            return 2;
        }
    }
    if (disc == NULL) {
        usage();
        return 2;
    }
    if (!disc_open(&d, disc, 1)) {
        return 1;
    }
    if (strcmp(cmd, "info") == 0) {
        char hex[41];

        printf("GYFEA4, main.dol retail, %d files, FST at 0x%X (%u bytes), image %llu bytes\n", d.n_files, d.fst_off, d.fst_size, (unsigned long long)d.size);
        if (file_sha(&d, 0, (uint32_t)(d.size > 0xFFFFFFFFull ? 0 : d.size), hex)) {
            printf("image SHA-1 %s%s\n", hex, strcmp(hex, REF_ISO_SHA1) == 0 ? " (the decomp's reference dump)" : "");
        }
        disc_close(&d);
        return 0;
    }
    if (strcmp(cmd, "verify") == 0) {
        Disc p;

        if (patched == NULL || !disc_open(&p, patched, 1)) {
            disc_close(&d);
            return 1;
        }
        ok = verify(&d, &p);
        disc_close(&p);
        disc_close(&d);
        return ok ? 0 : 1;
    }
    for (i = 2; i < argc && ok; i++) {
        if (strcmp(argv[i], "--file") == 0) ok = parse_repl(&d, &j, argv[++i], 0);
        else if (strcmp(argv[i], "--record") == 0) ok = parse_repl(&d, &j, argv[++i], 1);
        else if (strcmp(argv[i], "--patch") == 0) ok = load_patch(&d, &j, argv[++i]);
        else if (strcmp(argv[i], "--disc") == 0 || strcmp(argv[i], "--out") == 0 || strcmp(argv[i], "--patched") == 0 || strcmp(argv[i], "--mod-dir") == 0 ||
                 strcmp(argv[i], "--name") == 0) i++;
    }
    if (ok && j.n == 0) {
        fprintf(stderr, "nothing to replace\n");
        ok = 0;
    }
    if (ok && strcmp(cmd, "make-patch") == 0) {
        ok = out != NULL && make_patch(&d, &j, out, name);
    } else if (ok && strcmp(cmd, "patch") == 0) {
        if (!no_iso) {
            if (out == NULL) {
                fprintf(stderr, "--out <new.iso> is needed (or --no-iso with --mod-dir)\n");
                ok = 0;
            } else if (str_ieq(out, disc)) {
                fprintf(stderr, "--out must be a new file, never the disc image itself\n");
                ok = 0;
            } else {
                ok = write_patched(&d, &j, out);
            }
        }
        if (ok && mod_dir != NULL) {
            ok = write_mod(&j, mod_dir, name);
        }
    } else if (ok) {
        usage();
        ok = 0;
    }
    for (i = 0; i < j.n; i++) {
        free(j.r[i].data);
    }
    free(j.r);
    disc_close(&d);
    return ok ? 0 : 1;
}
