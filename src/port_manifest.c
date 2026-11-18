/*
 * The versus manifest: see port_manifest.h and docs/multiplayer-plan.md, section 4 ("Manifest").
 *
 * The mod digest: SHA-256 over, for every file of the mod in byte order of its relative path (UTF-8, '/' separators), the path, a
 * NUL, the size as 8 bytes big-endian and the file's own 32-byte SHA-256. Names that start with a dot (.gitkeep, .DS_Store: the mod
 * loader skips them too), Thumbs.db and desktop.ini are left out: the system writes them and the game never reads them.
 *
 * The hash cache (port_manifest_cache_path): a text file, one entry per line, tab separated.
 *   FKHASHCACHE	1
 *   F	<sha256>	<size>	<mtime ns>	<path>                                       a file (a mod's, the executable)
 *   D	<sha256>	<size>	<mtime ns>	<decoded size>	<retail 0|1>	<sha1>	<path>   a disc image (size and time of the image file)
 * An entry is used when the path, the size and the modification time are the same. Written whole to <file>.tmp and renamed.
 */
#include "port_manifest.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_atomic.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_mutex.h>
#include <SDL3/SDL_thread.h>
#include <SDL3/SDL_timer.h>
#include <dolphin/types.h>

#include "port_cheats.h"
#include "port_disc.h"
#include "port_dol_data.h"
#include "port_mods_fs.h"
#include "port_paths.h"
#include "port_settings.h"
#include "port_sha256.h"
#include "port_version.h"

const u8* DVDGetDOLLocation(s32* out_size); /* Aurora: the disc's main.dol */

#define MAX_MOD_FILES 100000
#define MAX_DEPTH 32
#define CACHE_MAX_FILES 50000

/* ---- small helpers ----------------------------------------------------------------------------------------------------- */

static void copy_field(char* dst, size_t size, const char* src)
{
    size_t i = 0;

    if (src != NULL) {
        for (; src[i] != '\0' && i + 1 < size; i++) {
            unsigned char ch = (unsigned char)src[i];

            dst[i] = ch < 0x20 || ch == 0x7F ? ' ' : (char)ch; /* no tab or line break inside a field */
        }
    }
    dst[i] = '\0';
}

static double now_s(void)
{
    return (double)SDL_GetTicksNS() / 1e9;
}

static int is_hex64(const char* s)
{
    uint8_t d[PORT_SHA256_SIZE];

    return s != NULL && port_sha256_from_hex(s, d);
}

static int ieq(const char* a, const char* b)
{
    for (; *a != '\0' && *b != '\0'; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a;
        char y = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;

        if (x != y) {
            return 0;
        }
    }
    return *a == *b;
}

/* ---- the hash cache ---------------------------------------------------------------------------------------------------- */

typedef struct CacheEntry {
    char kind; /* 'F' or 'D' */
    char sha256[65];
    char sha1[41];
    uint64_t size;
    int64_t mtime;
    uint64_t dsize;
    int retail;
    int used;
    char* path;
} CacheEntry;

typedef struct Cache {
    CacheEntry* e;
    int n, cap;
    int dirty;
    char file[1024];
} Cache;

static void cache_free(Cache* c)
{
    int i;

    for (i = 0; i < c->n; i++) {
        free(c->e[i].path);
    }
    free(c->e);
    memset(c, 0, sizeof(*c));
}

static CacheEntry* cache_add(Cache* c)
{
    if (c->n == c->cap) {
        int cap = c->cap > 0 ? c->cap * 2 : 64;
        CacheEntry* e = (CacheEntry*)realloc(c->e, (size_t)cap * sizeof(*e));

        if (e == NULL) {
            return NULL;
        }
        c->e = e;
        c->cap = cap;
    }
    memset(&c->e[c->n], 0, sizeof(c->e[0]));
    return &c->e[c->n++];
}

/* Splits `line` at tabs in place: up to `max` fields; returns how many. */
static int split_tabs(char* line, char** f, int max)
{
    int n = 0;

    while (n < max) {
        char* t = strchr(line, '\t');

        f[n++] = line;
        if (t == NULL) {
            break;
        }
        *t = '\0';
        line = t + 1;
    }
    return n;
}

static void cache_load(Cache* c, const char* file)
{
    size_t len = 0;
    char* text;
    char* line;

    memset(c, 0, sizeof(*c));
    if (file == NULL || file[0] == '\0') {
        return;
    }
    snprintf(c->file, sizeof(c->file), "%s", file);
    text = (char*)SDL_LoadFile(file, &len);
    if (text == NULL) {
        return;
    }
    line = text;
    if (strncmp(line, "FKHASHCACHE\t1\n", 14) != 0) {
        SDL_free(text);
        return; /* another format: started again */
    }
    while (line != NULL && *line != '\0') {
        char* next = strchr(line, '\n');
        char* f[8];
        int n;

        if (next != NULL) {
            *next++ = '\0';
        }
        n = split_tabs(line, f, 8);
        if (n == 5 && strcmp(f[0], "F") == 0 && is_hex64(f[1])) {
            CacheEntry* e = cache_add(c);

            if (e != NULL) {
                e->kind = 'F';
                snprintf(e->sha256, sizeof(e->sha256), "%s", f[1]);
                e->size = strtoull(f[2], NULL, 10);
                e->mtime = strtoll(f[3], NULL, 10);
                e->path = strdup(f[4]);
            }
        } else if (n == 8 && strcmp(f[0], "D") == 0 && is_hex64(f[1])) {
            CacheEntry* e = cache_add(c);

            if (e != NULL) {
                e->kind = 'D';
                snprintf(e->sha256, sizeof(e->sha256), "%s", f[1]);
                e->size = strtoull(f[2], NULL, 10);
                e->mtime = strtoll(f[3], NULL, 10);
                e->dsize = strtoull(f[4], NULL, 10);
                e->retail = atoi(f[5]) != 0;
                snprintf(e->sha1, sizeof(e->sha1), "%s", f[6]);
                e->path = strdup(f[7]);
            }
        }
        line = next;
    }
    SDL_free(text);
}

static CacheEntry* cache_find(Cache* c, char kind, const char* path, uint64_t size, int64_t mtime)
{
    int i;

    for (i = 0; i < c->n; i++) {
        CacheEntry* e = &c->e[i];

        if (e->kind == kind && e->size == size && e->mtime == mtime && e->path != NULL && strcmp(e->path, path) == 0) {
            e->used = 1;
            return e;
        }
    }
    return NULL;
}

/* An entry for `path` of this kind, replacing an old one of the same path. */
static CacheEntry* cache_put(Cache* c, char kind, const char* path, uint64_t size, int64_t mtime)
{
    CacheEntry* e = NULL;
    int i;

    for (i = 0; i < c->n; i++) {
        if (c->e[i].kind == kind && c->e[i].path != NULL && strcmp(c->e[i].path, path) == 0) {
            e = &c->e[i];
            break;
        }
    }
    if (e == NULL) {
        e = cache_add(c);
        if (e == NULL) {
            return NULL;
        }
        e->path = strdup(path);
    }
    e->kind = kind;
    e->size = size;
    e->mtime = mtime;
    e->used = 1;
    c->dirty = 1;
    return e;
}

static void cache_save(Cache* c)
{
    char tmp[1100];
    SDL_IOStream* io;
    int i, files = 0, keep_unused;

    if (!c->dirty || c->file[0] == '\0') {
        return;
    }
    for (i = 0; i < c->n; i++) {
        files += c->e[i].kind == 'F';
    }
    keep_unused = files <= CACHE_MAX_FILES; /* past the limit, only the entries of this run are kept */
    {
        char* slash = NULL;
        char* p;

        snprintf(tmp, sizeof(tmp), "%s", c->file); /* its folder (cache/ in the game's folder) may not exist yet: --verify-disc on a fresh folder */
        for (p = tmp; *p != '\0'; p++) {
            if (*p == '/' || *p == '\\') {
                slash = p;
            }
        }
        if (slash != NULL) {
            *slash = '\0';
            SDL_CreateDirectory(tmp);
        }
    }
    snprintf(tmp, sizeof(tmp), "%s.tmp", c->file);
    io = SDL_IOFromFile(tmp, "wb");
    if (io == NULL) {
        return;
    }
    SDL_IOprintf(io, "FKHASHCACHE\t1\n");
    for (i = 0; i < c->n; i++) {
        const CacheEntry* e = &c->e[i];

        if (e->path == NULL || (e->kind == 'F' && !e->used && !keep_unused)) {
            continue;
        }
        if (e->kind == 'F') {
            SDL_IOprintf(io, "F\t%s\t%llu\t%lld\t%s\n", e->sha256, (unsigned long long)e->size, (long long)e->mtime, e->path);
        } else {
            SDL_IOprintf(io, "D\t%s\t%llu\t%lld\t%llu\t%d\t%s\t%s\n", e->sha256, (unsigned long long)e->size, (long long)e->mtime,
                         (unsigned long long)e->dsize, e->retail, e->sha1, e->path);
        }
    }
    if (SDL_CloseIO(io) && SDL_RenamePath(tmp, c->file)) {
        c->dirty = 0;
    } else {
        SDL_RemovePath(tmp);
    }
}

const char* port_manifest_cache_path(void)
{
    static char path[1024];

    snprintf(path, sizeof(path), "%s%s", port_paths_own_cache_dir(), PORT_MANIFEST_CACHE_NAME); /* cache/ in the game's folder (port_paths.h) */
    return path;
}

/* ---- hashing files ----------------------------------------------------------------------------------------------------- */

static int stat_file(const char* path, uint64_t* size, int64_t* mtime)
{
    SDL_PathInfo info;

    if (!SDL_GetPathInfo(path, &info) || info.type != SDL_PATHTYPE_FILE) {
        return 0;
    }
    *size = info.size;
    *mtime = (int64_t)info.modify_time;
    return 1;
}

static int hash_file_raw(const char* path, char out[65], uint64_t* bytes)
{
    SDL_IOStream* io = SDL_IOFromFile(path, "rb");
    PortSha256 c;
    uint8_t* buf;
    size_t got;
    int ok = 1;

    *bytes = 0;
    if (io == NULL) {
        return 0;
    }
    buf = (uint8_t*)malloc(1u << 20);
    if (buf == NULL) {
        SDL_CloseIO(io);
        return 0;
    }
    port_sha256_init(&c);
    while ((got = SDL_ReadIO(io, buf, 1u << 20)) > 0) {
        port_sha256_update(&c, buf, got);
        *bytes += got;
    }
    if (SDL_GetIOStatus(io) == SDL_IO_STATUS_ERROR) {
        ok = 0;
    }
    port_sha256_final_hex(&c, out);
    free(buf);
    SDL_CloseIO(io);
    return ok;
}

/* A file's SHA-256 through the cache. */
static int hash_file(Cache* cache, const char* path, char out[65], uint64_t* size_out, PortManifestStats* st)
{
    uint64_t size, read;
    int64_t mtime;
    CacheEntry* e;

    if (!stat_file(path, &size, &mtime)) {
        return 0;
    }
    *size_out = size;
    e = cache != NULL ? cache_find(cache, 'F', path, size, mtime) : NULL;
    if (e != NULL) {
        memcpy(out, e->sha256, 65);
        st->files_cached++;
        return 1;
    }
    if (!hash_file_raw(path, out, &read) || read != size) {
        return 0;
    }
    st->files_hashed++;
    st->bytes_hashed += read;
    if (cache != NULL && (e = cache_put(cache, 'F', path, size, mtime)) != NULL) {
        memcpy(e->sha256, out, 65);
    }
    return 1;
}

/* ---- a mod's files ------------------------------------------------------------------------------------------------------ */

typedef struct Walk {
    char** rel;
    int n, cap;
    int depth;
    int overflow;
    size_t root_len; /* length of "<mod folder>/" */
} Walk;

static int skip_name(const char* name)
{
    return name[0] == '.' || ieq(name, "Thumbs.db") || ieq(name, "desktop.ini");
}

static SDL_EnumerationResult SDLCALL walk_cb(void* ud, const char* dirname, const char* fname)
{
    Walk* w = (Walk*)ud;
    char full[1400];
    SDL_PathInfo info;
    size_t dn = strlen(dirname);
    char* b;

    if (skip_name(fname)) {
        return SDL_ENUM_CONTINUE;
    }
    snprintf(full, sizeof(full), "%s%s%s", dirname, (dn > 0 && dirname[dn - 1] != '/' && dirname[dn - 1] != '\\') ? "/" : "", fname);
    for (b = full; *b != '\0'; b++) {
        if (*b == '\\') {
            *b = '/';
        }
    }
    if (!SDL_GetPathInfo(full, &info) || strlen(full) <= w->root_len) {
        return SDL_ENUM_CONTINUE;
    }
    if (info.type == SDL_PATHTYPE_DIRECTORY) {
        if (w->depth < MAX_DEPTH) {
            w->depth++;
            SDL_EnumerateDirectory(full, walk_cb, w);
            w->depth--;
        } else {
            w->overflow = 1;
        }
        return SDL_ENUM_CONTINUE;
    }
    if (info.type != SDL_PATHTYPE_FILE) {
        return SDL_ENUM_CONTINUE;
    }
    if (w->n >= MAX_MOD_FILES) {
        w->overflow = 1;
        return SDL_ENUM_FAILURE;
    }
    if (w->n == w->cap) {
        int cap = w->cap > 0 ? w->cap * 2 : 64;
        char** r = (char**)realloc(w->rel, (size_t)cap * sizeof(*r));

        if (r == NULL) {
            w->overflow = 1;
            return SDL_ENUM_FAILURE;
        }
        w->rel = r;
        w->cap = cap;
    }
    w->rel[w->n] = strdup(full + w->root_len);
    if (w->rel[w->n] != NULL) {
        w->n++;
    }
    return SDL_ENUM_CONTINUE;
}

static int rel_cmp(const void* a, const void* b)
{
    return strcmp(*(char* const*)a, *(char* const*)b);
}

/* Fills the digest, the counts and the file list of `m` from the folder `path`. */
static int hash_mod(Cache* cache, const char* path, PortManifestMod* m, PortManifestStats* st)
{
    Walk w;
    char root[1024];
    size_t rn;
    PortSha256 c;
    int i, ok = 1;

    memset(&w, 0, sizeof(w));
    snprintf(root, sizeof(root), "%s", path);
    for (rn = 0; root[rn] != '\0'; rn++) {
        if (root[rn] == '\\') {
            root[rn] = '/';
        }
    }
    while (rn > 0 && root[rn - 1] == '/') {
        root[--rn] = '\0';
    }
    w.root_len = rn + 1;
    if (!SDL_EnumerateDirectory(root, walk_cb, &w) && w.n == 0) {
        ok = 0;
    }
    if (w.overflow) {
        ok = 0;
    }
    if (w.n > 1) {
        qsort(w.rel, (size_t)w.n, sizeof(w.rel[0]), rel_cmp);
    }
    m->file = w.n > 0 ? (PortManifestFile*)calloc((size_t)w.n, sizeof(PortManifestFile)) : NULL;
    m->files = m->file != NULL ? w.n : 0;
    m->bytes = 0;
    port_sha256_init(&c);
    for (i = 0; i < w.n; i++) {
        char full[1400];
        char hex[65];
        uint8_t d[PORT_SHA256_SIZE], be[8];
        uint64_t size = 0;
        int k;

        snprintf(full, sizeof(full), "%s/%s", root, w.rel[i]);
        if (!hash_file(cache, full, hex, &size, st)) {
            ok = 0;
            memset(hex, '0', 64);
            hex[64] = '\0';
        }
        port_sha256_from_hex(hex, d);
        for (k = 0; k < 8; k++) {
            be[k] = (uint8_t)(size >> (56 - 8 * k));
        }
        port_sha256_update(&c, w.rel[i], strlen(w.rel[i]) + 1);
        port_sha256_update(&c, be, 8);
        port_sha256_update(&c, d, sizeof(d));
        m->bytes += size;
        if (m->file != NULL) {
            copy_field(m->file[i].rel, sizeof(m->file[i].rel), w.rel[i]);
            m->file[i].size = size;
            memcpy(m->file[i].sha256, hex, 65);
        }
        free(w.rel[i]);
    }
    free(w.rel);
    port_sha256_final_hex(&c, m->sha256);
    return ok;
}

/* ---- the disc ------------------------------------------------------------------------------------------------------------ */

int port_manifest_disc_hash(const char* disc_path, const char* cache_path, char sha256[65], uint64_t* size, int* retail, int* from_cache,
                            volatile float* progress, char* msg, size_t msg_size)
{
    Cache cache;
    uint64_t fsize = 0;
    int64_t mtime = 0;
    CacheEntry* e;
    PortDiscVerify v;
    PortDiscVerifyState s;

    (void)progress;
    sha256[0] = '\0';
    if (from_cache != NULL) {
        *from_cache = 0;
    }
    if (disc_path == NULL || disc_path[0] == '\0' || !stat_file(disc_path, &fsize, &mtime)) {
        snprintf(msg, msg_size, "The disc image cannot be read.");
        return 0;
    }
    cache_load(&cache, cache_path);
    e = cache_find(&cache, 'D', disc_path, fsize, mtime);
    if (e != NULL) {
        memcpy(sha256, e->sha256, 65);
        *size = e->dsize;
        *retail = e->retail;
        if (from_cache != NULL) {
            *from_cache = 1;
        }
        cache_free(&cache);
        msg[0] = '\0';
        return 1;
    }
    cache_free(&cache); /* not held for the seconds of the read */
    s = port_disc_verify_run_quiet(disc_path, &v);
    if (s != PORT_DISC_VERIFY_MATCH && s != PORT_DISC_VERIFY_DIFFERS) {
        snprintf(msg, msg_size, "%s", v.msg);
        return 0;
    }
    memcpy(sha256, v.sha256, 65);
    *size = v.done;
    *retail = s == PORT_DISC_VERIFY_MATCH;
    port_manifest_disc_cache_store(disc_path, cache_path, v.sha256, v.sha1, v.done, *retail);
    msg[0] = '\0';
    return 1;
}

void port_manifest_disc_cache_store(const char* disc_path, const char* cache_path, const char* sha256, const char* sha1, uint64_t size,
                                    int retail)
{
    Cache cache;
    uint64_t fsize = 0;
    int64_t mtime = 0;
    CacheEntry* e;

    if (cache_path == NULL || cache_path[0] == '\0' || !is_hex64(sha256) || !stat_file(disc_path, &fsize, &mtime)) {
        return;
    }
    cache_load(&cache, cache_path);
    e = cache_put(&cache, 'D', disc_path, fsize, mtime);
    if (e != NULL) {
        memcpy(e->sha256, sha256, 65);
        snprintf(e->sha1, sizeof(e->sha1), "%s", sha1 != NULL && sha1[0] != '\0' ? sha1 : "-");
        e->dsize = size;
        e->retail = retail != 0;
    }
    cache_save(&cache);
    cache_free(&cache);
}

/* ---- building ------------------------------------------------------------------------------------------------------------ */

static const char* platform_name(void)
{
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#elif defined(__linux__)
    return "linux";
#else
    return "other";
#endif
}

static void set_error(PortManifestStats* st, const char* text)
{
    if (st->error[0] == '\0') {
        snprintf(st->error, sizeof(st->error), "%s", text);
    }
}

int port_manifest_build(const PortManifestInputs* in, PortManifest* out, PortManifestStats* stats, volatile float* progress)
{
    PortManifestStats local;
    PortManifestStats* st = stats != NULL ? stats : &local;
    Cache cache;
    Cache* cp = NULL;
    double t0 = now_s();
    char exe[1024];
    int i;

    memset(st, 0, sizeof(*st));
    port_manifest_free(out);
    memset(out, 0, sizeof(*out));
    out->format = PORT_MANIFEST_FORMAT;
    copy_field(out->program_version, sizeof(out->program_version), in->program_version != NULL ? in->program_version : PORT_VERSION_STRING);
    copy_field(out->platform, sizeof(out->platform), platform_name());
    if (progress != NULL) {
        *progress = 0.0f;
    }

    /* the disc first: its cache entry is read and written on its own */
    if (in->disc_path != NULL && in->disc_path[0] != '\0') {
        char msg[400];
        double d0 = now_s();

        if (!port_manifest_disc_hash(in->disc_path, in->cache_path, out->disc_sha256, &out->disc_size, &out->disc_retail, &st->disc_cached,
                                     progress, msg, sizeof(msg))) {
            set_error(st, msg);
        }
        st->disc_seconds = now_s() - d0;
    }
    if (progress != NULL) {
        *progress = 0.9f;
    }
    if (in->cache_path != NULL && in->cache_path[0] != '\0') {
        cache_load(&cache, in->cache_path);
        cp = &cache;
    }

    /* the program */
    if (in->exe_path == NULL ? port_fs_exe_path(exe, sizeof(exe)) : snprintf(exe, sizeof(exe), "%s", in->exe_path) > 0) {
        uint64_t size;

        if (!hash_file(cp, exe, out->program_sha256, &size, st)) {
            out->program_sha256[0] = '\0';
            set_error(st, "The program's own file cannot be read.");
        }
    }

    /* the tables of the disc's main.dol */
    if (in->dol != NULL) {
        for (i = 0; i < PDT_COUNT && out->n_tables < PORT_MANIFEST_MAX_TABLES; i++) {
            PortManifestTable* t = &out->table[out->n_tables];
            const PortDolTableInfo* info = port_doldata_info(i);
            char sha1[41];

            copy_field(t->name, sizeof(t->name), info != NULL ? info->name : "?");
            port_doldata_raw_sha256(i, in->dol, in->dol_size, t->sha256);
            port_doldata_raw_sha1(i, in->dol, in->dol_size, sha1);
            t->changed = strcmp(sha1, port_doldata_retail_sha1(i)) != 0;
            out->n_tables++;
        }
    }

    /* the mods, in load order */
    out->mods_on = in->mods_on != 0;
    for (i = 0; i < in->n_mods && out->n_mods < PORT_MANIFEST_MAX_MODS; i++) {
        PortManifestMod* m = &out->mod[out->n_mods++];

        copy_field(m->name, sizeof(m->name), in->mods[i].name);
        copy_field(m->title, sizeof(m->title), in->mods[i].title[0] != '\0' ? in->mods[i].title : in->mods[i].name);
        copy_field(m->version, sizeof(m->version), in->mods[i].version);
        if (!hash_mod(cp, in->mods[i].path, m, st)) {
            char text[256];

            snprintf(text, sizeof(text), "The files of the mod \"%s\" cannot all be read.", m->title);
            set_error(st, text);
        }
    }
    if (cp != NULL) {
        cache_save(cp);
        cache_free(cp);
    }
    if (progress != NULL) {
        *progress = 1.0f;
    }
    st->seconds = now_s() - t0;
    return st->error[0] == '\0';
}

void port_manifest_set_setting(PortManifest* m, const char* key, const char* label, const char* value)
{
    PortManifestSetting* s = NULL;
    int i;

    for (i = 0; i < m->n_settings; i++) {
        if (strcmp(m->setting[i].key, key) == 0) {
            s = &m->setting[i];
            break;
        }
    }
    if (s == NULL) {
        if (m->n_settings >= PORT_MANIFEST_MAX_SETTINGS) {
            return;
        }
        s = &m->setting[m->n_settings++];
    }
    copy_field(s->key, sizeof(s->key), key);
    copy_field(s->label, sizeof(s->label), label != NULL ? label : key);
    copy_field(s->value, sizeof(s->value), value);
}

void port_manifest_fill_settings(PortManifest* m)
{
    const char* v;

    /* stub: every effect ends at once, which shortens every action (measured, docs/multiplayer-plan.md section 1) */
    v = port_settings_get_enum_name("effects.mode");
    port_manifest_set_setting(m, "effects.mode", "Battle effects", v != NULL && v[0] != '\0' ? v : "c");
    /* the bisecting aids of effect_module_host.c: modules forced to the stub, a module drawn in place of another */
    v = getenv("PORT_EFFECT_STUB");
    port_manifest_set_setting(m, "effects.stub_list", "Effect modules forced off (PORT_EFFECT_STUB)", v != NULL && v[0] != '\0' ? v : "none");
    v = getenv("PORT_FX_FORCE_B");
    port_manifest_set_setting(m, "effects.force_b", "Effect module override (PORT_FX_FORCE_B)", v != NULL && v[0] != '\0' ? v : "none");
    /* cheats change hit points, energy, experience and rolls: off on both sides (the session locks them, port_cheats_lock) */
    port_manifest_set_setting(m, "cheats", "Cheats", port_cheats_enabled() ? "on" : port_cheats_locked() ? "off (locked)" : "off");
}

void port_manifest_free(PortManifest* m)
{
    int i;

    for (i = 0; i < m->n_mods && i < PORT_MANIFEST_MAX_MODS; i++) {
        free(m->mod[i].file);
        m->mod[i].file = NULL;
    }
}

void port_manifest_copy(PortManifest* dst, const PortManifest* src)
{
    int i;

    *dst = *src;
    for (i = 0; i < dst->n_mods; i++) {
        if (src->mod[i].file != NULL && src->mod[i].files > 0) {
            dst->mod[i].file = (PortManifestFile*)malloc((size_t)src->mod[i].files * sizeof(PortManifestFile));
            if (dst->mod[i].file != NULL) {
                memcpy(dst->mod[i].file, src->mod[i].file, (size_t)src->mod[i].files * sizeof(PortManifestFile));
            } else {
                dst->mod[i].files = src->mod[i].files; /* the count stays, the list is lost */
            }
        } else {
            dst->mod[i].file = NULL;
        }
    }
}

/* ---- this PC's manifest in the background ------------------------------------------------------------------------------- */

static struct {
    SDL_Thread* thread;
    SDL_AtomicInt state; /* 0 idle, 1 running, 2 done, 3 failed */
    volatile float progress;
    PortManifestInputs in;
    PortModLive mods[PORT_MANIFEST_MAX_MODS];
    char disc[1024];
    char cache[1024];
    PortManifest* m;
    PortManifestStats stats;
} g_local;

static int SDLCALL local_thread(void* data)
{
    int ok;

    (void)data;
    ok = port_manifest_build(&g_local.in, g_local.m, &g_local.stats, &g_local.progress);
    printf("[manifest] built in %.2f s (disc %.2f s%s; %d file(s) hashed, %d from the cache)%s%s\n", g_local.stats.seconds,
           g_local.stats.disc_seconds, g_local.stats.disc_cached ? ", cached" : "", g_local.stats.files_hashed, g_local.stats.files_cached,
           ok ? "" : ": ", ok ? "" : g_local.stats.error);
    /* a disc that could not be hashed fails the build; a mod file that cannot be read only marks that mod (its digest differs) */
    SDL_SetAtomicInt(&g_local.state, g_local.m->disc_sha256[0] != '\0' || g_local.in.disc_path == NULL ? 2 : 3);
    return 0;
}

void port_manifest_local_begin(void)
{
    s32 dol_size = 0;
    const char* disc;

    if (SDL_GetAtomicInt(&g_local.state) == 1) {
        return;
    }
    if (g_local.thread != NULL) {
        SDL_WaitThread(g_local.thread, NULL);
        g_local.thread = NULL;
    }
    if (g_local.m == NULL) {
        g_local.m = (PortManifest*)calloc(1, sizeof(PortManifest));
        if (g_local.m == NULL) {
            SDL_SetAtomicInt(&g_local.state, 3);
            return;
        }
    }
    memset(&g_local.in, 0, sizeof(g_local.in));
    g_local.in.n_mods = port_mods_live_list(g_local.mods, PORT_MANIFEST_MAX_MODS);
    if (g_local.in.n_mods > PORT_MANIFEST_MAX_MODS) {
        g_local.in.n_mods = PORT_MANIFEST_MAX_MODS;
    }
    g_local.in.mods = g_local.mods;
    g_local.in.mods_on = port_settings_get_int("mods.enabled") != 0;
    disc = port_disc_path();
    snprintf(g_local.disc, sizeof(g_local.disc), "%s", disc != NULL ? disc : "");
    g_local.in.disc_path = g_local.disc[0] != '\0' ? g_local.disc : NULL;
    snprintf(g_local.cache, sizeof(g_local.cache), "%s", port_manifest_cache_path());
    g_local.in.cache_path = g_local.cache;
    g_local.in.dol = DVDGetDOLLocation(&dol_size);
    g_local.in.dol_size = dol_size > 0 ? (size_t)dol_size : 0;
    g_local.progress = 0.0f;
    SDL_SetAtomicInt(&g_local.state, 1);
    g_local.thread = SDL_CreateThread(local_thread, "manifest", NULL);
    if (g_local.thread == NULL) {
        snprintf(g_local.stats.error, sizeof(g_local.stats.error), "The check cannot be started: %s", SDL_GetError());
        SDL_SetAtomicInt(&g_local.state, 3);
    }
}

int port_manifest_local_poll(const PortManifest** out, float* progress, char* msg, size_t msg_size)
{
    int s = SDL_GetAtomicInt(&g_local.state);

    if (progress != NULL) {
        *progress = g_local.progress;
    }
    if (msg != NULL && msg_size > 0) {
        msg[0] = '\0';
    }
    if (s == 2) {
        port_manifest_fill_settings(g_local.m);
        if (out != NULL) {
            *out = g_local.m;
        }
        if (msg != NULL && g_local.stats.error[0] != '\0') {
            snprintf(msg, msg_size, "%s", g_local.stats.error);
        }
        return 1;
    }
    if (s == 3) {
        if (msg != NULL) {
            snprintf(msg, msg_size, "%s", g_local.stats.error[0] != '\0' ? g_local.stats.error : "The check failed.");
        }
        return -1;
    }
    return 0;
}

void port_manifest_shutdown(void)
{
    if (g_local.thread != NULL) {
        SDL_WaitThread(g_local.thread, NULL);
        g_local.thread = NULL;
    }
}

/* ---- the message --------------------------------------------------------------------------------------------------------- */

typedef struct Out {
    char* p;
    size_t n, cap;
    int fail;
} Out;

static void put(Out* o, const char* fmt, ...)
{
    va_list ap;
    int need;

    if (o->fail) {
        return;
    }
    for (;;) {
        va_start(ap, fmt);
        need = vsnprintf(o->p != NULL ? o->p + o->n : NULL, o->p != NULL ? o->cap - o->n : 0, fmt, ap);
        va_end(ap);
        if (need < 0) {
            o->fail = 1;
            return;
        }
        if (o->p != NULL && o->n + (size_t)need < o->cap) {
            o->n += (size_t)need;
            return;
        }
        {
            size_t cap = (o->cap > 0 ? o->cap * 2 : 4096) + (size_t)need;
            char* p = (char*)realloc(o->p, cap);

            if (p == NULL) {
                o->fail = 1;
                return;
            }
            o->p = p;
            o->cap = cap;
        }
    }
}

char* port_manifest_serialize(const PortManifest* m, int with_files, size_t* size)
{
    Out o = { 0 };
    char end[65];
    int i, k;

    put(&o, "FKMANIFEST\t%d\n", m->format);
    put(&o, "program\t%s\t%s\n", m->program_version, m->program_sha256);
    put(&o, "platform\t%s\n", m->platform);
    put(&o, "disc\t%s\t%llu\t%s\n", m->disc_sha256, (unsigned long long)m->disc_size, m->disc_retail ? "retail" : "other");
    for (i = 0; i < m->n_tables; i++) {
        put(&o, "table\t%s\t%s\t%s\n", m->table[i].name, m->table[i].sha256, m->table[i].changed ? "changed" : "retail");
    }
    put(&o, "mods\t%s\t%d\n", m->mods_on ? "on" : "off", m->n_mods);
    for (i = 0; i < m->n_mods; i++) {
        const PortManifestMod* d = &m->mod[i];

        put(&o, "mod\t%s\t%s\t%s\t%s\t%d\t%llu\n", d->name, d->title, d->version, d->sha256, d->files, (unsigned long long)d->bytes);
        for (k = 0; with_files && d->file != NULL && k < d->files; k++) {
            put(&o, "file\t%s\t%llu\t%s\n", d->file[k].sha256, (unsigned long long)d->file[k].size, d->file[k].rel);
        }
    }
    for (i = 0; i < m->n_settings; i++) {
        put(&o, "setting\t%s\t%s\t%s\n", m->setting[i].key, m->setting[i].label, m->setting[i].value);
    }
    if (o.fail) {
        free(o.p);
        return NULL;
    }
    port_sha256_hex(o.p, o.n, end);
    put(&o, "end\t%s\n", end);
    if (o.fail) {
        free(o.p);
        return NULL;
    }
    if (size != NULL) {
        *size = o.n;
    }
    return o.p;
}

static int fail_why(char* why, size_t why_size, const char* text, int line)
{
    if (why != NULL && why_size > 0) {
        if (line > 0) {
            snprintf(why, why_size, "%s (line %d)", text, line);
        } else {
            snprintf(why, why_size, "%s", text);
        }
    }
    return 0;
}

static int hex_or_empty(const char* s)
{
    return s[0] == '\0' || is_hex64(s);
}

int port_manifest_parse(const char* data, size_t size, PortManifest* out, char* why, size_t why_size)
{
    char* text;
    char* line;
    int ln = 0, ended = 0, have_head = 0;
    PortManifestMod* cur = NULL;
    int cur_files = 0;

    port_manifest_free(out);
    memset(out, 0, sizeof(*out));
    if (data == NULL || size == 0 || size > PORT_MANIFEST_MAX_MESSAGE) {
        return fail_why(why, why_size, size > PORT_MANIFEST_MAX_MESSAGE ? "the message is too long" : "the message is empty", 0);
    }
    if (memchr(data, '\0', size) != NULL) {
        return fail_why(why, why_size, "the message is not text", 0);
    }
    /* the last line holds the hash of everything before it */
    {
        const char* endl;
        char hex[65];
        size_t body;

        if (size < 70 || data[size - 1] != '\n') {
            return fail_why(why, why_size, "the message is cut short", 0);
        }
        endl = data + size - 1;
        while (endl > data && endl[-1] != '\n') {
            endl--;
        }
        body = (size_t)(endl - data);
        if (size - body != 4 + 64 + 1 || strncmp(endl, "end\t", 4) != 0) {
            return fail_why(why, why_size, "the message is cut short", 0);
        }
        port_sha256_hex(data, body, hex);
        if (strncmp(hex, endl + 4, 64) != 0) {
            return fail_why(why, why_size, "the message is damaged (its hash does not match)", 0);
        }
    }
    text = (char*)malloc(size + 1);
    if (text == NULL) {
        return fail_why(why, why_size, "out of memory", 0);
    }
    memcpy(text, data, size);
    text[size] = '\0';
    for (line = text; line != NULL && *line != '\0';) {
        char* next = strchr(line, '\n');
        char* f[8];
        int n;

        if (next != NULL) {
            *next++ = '\0';
        }
        ln++;
        n = split_tabs(line, f, 8);
        if (ln == 1) {
            if (n != 2 || strcmp(f[0], "FKMANIFEST") != 0) {
                free(text);
                return fail_why(why, why_size, "this is not a game check message", 0);
            }
            out->format = atoi(f[1]);
            have_head = 1;
            if (out->format != PORT_MANIFEST_FORMAT) {
                free(text);
                return 1; /* another release: the compare names it from the format alone */
            }
        } else if (strcmp(f[0], "end") == 0) {
            ended = 1;
            break;
        } else if (cur != NULL && strcmp(f[0], "file") == 0) {
            if (n != 4 || !is_hex64(f[1]) || cur_files >= cur->files) {
                free(text);
                return fail_why(why, why_size, "a file line is wrong", ln);
            }
            if (cur->file == NULL) {
                cur->file = (PortManifestFile*)calloc((size_t)cur->files, sizeof(PortManifestFile));
                if (cur->file == NULL) {
                    free(text);
                    return fail_why(why, why_size, "out of memory", 0);
                }
            }
            memcpy(cur->file[cur_files].sha256, f[1], 65);
            cur->file[cur_files].size = strtoull(f[2], NULL, 10);
            copy_field(cur->file[cur_files].rel, sizeof(cur->file[cur_files].rel), f[3]);
            cur_files++;
        } else {
            if (cur != NULL && cur->file != NULL && cur_files != cur->files) {
                free(text);
                return fail_why(why, why_size, "a mod's file list is incomplete", ln);
            }
            cur = NULL;
            if (strcmp(f[0], "program") == 0 && n == 3 && hex_or_empty(f[2])) {
                copy_field(out->program_version, sizeof(out->program_version), f[1]);
                copy_field(out->program_sha256, sizeof(out->program_sha256), f[2]);
            } else if (strcmp(f[0], "platform") == 0 && n == 2) {
                copy_field(out->platform, sizeof(out->platform), f[1]);
            } else if (strcmp(f[0], "disc") == 0 && n == 4 && hex_or_empty(f[1])) {
                copy_field(out->disc_sha256, sizeof(out->disc_sha256), f[1]);
                out->disc_size = strtoull(f[2], NULL, 10);
                out->disc_retail = strcmp(f[3], "retail") == 0;
            } else if (strcmp(f[0], "table") == 0 && n == 4 && hex_or_empty(f[2])) {
                if (out->n_tables < PORT_MANIFEST_MAX_TABLES) {
                    PortManifestTable* t = &out->table[out->n_tables++];

                    copy_field(t->name, sizeof(t->name), f[1]);
                    copy_field(t->sha256, sizeof(t->sha256), f[2]);
                    t->changed = strcmp(f[3], "changed") == 0;
                }
            } else if (strcmp(f[0], "mods") == 0 && n == 3) {
                out->mods_on = strcmp(f[1], "on") == 0;
            } else if (strcmp(f[0], "mod") == 0 && n == 7 && is_hex64(f[4])) {
                long files = strtol(f[5], NULL, 10);

                if (out->n_mods >= PORT_MANIFEST_MAX_MODS || files < 0 || files > MAX_MOD_FILES) {
                    free(text);
                    return fail_why(why, why_size, "too many mods or files", ln);
                }
                cur = &out->mod[out->n_mods++];
                copy_field(cur->name, sizeof(cur->name), f[1]);
                copy_field(cur->title, sizeof(cur->title), f[2]);
                copy_field(cur->version, sizeof(cur->version), f[3]);
                copy_field(cur->sha256, sizeof(cur->sha256), f[4]);
                cur->files = (int)files;
                cur->bytes = strtoull(f[6], NULL, 10);
                cur_files = 0;
            } else if (strcmp(f[0], "setting") == 0 && n == 4) {
                port_manifest_set_setting(out, f[1], f[2], f[3]);
            } else {
                free(text);
                return fail_why(why, why_size, "a line is wrong", ln);
            }
        }
        line = next;
    }
    free(text);
    if (!have_head || !ended) {
        port_manifest_free(out);
        return fail_why(why, why_size, "the message is cut short", 0);
    }
    if (cur != NULL && cur->file != NULL && cur_files != cur->files) {
        port_manifest_free(out);
        return fail_why(why, why_size, "a mod's file list is incomplete", 0);
    }
    return 1;
}
