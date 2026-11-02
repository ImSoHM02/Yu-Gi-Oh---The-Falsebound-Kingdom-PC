/*
 * The mod loader of the PC port, stage 1. See port_mods.h and docs/mods.md.
 *
 * Three steps, each usable on its own (the self test builds synthetic mods with them):
 *   scan     reads a folder of mods: mod.ini, and every file below <mod>/files, classified as a whole-file override or as a
 *            record of an archive and checked (path safety, links, the game's size limits). Refusals and warnings are kept
 *            per mod for the menu.
 *   resolve  orders the mods (settings mods.order / mods.disabled), lets the later mod win where two override the same file
 *            or record, and builds the lookup tables the hooks use. Conflicts are collected as text.
 *   install  makes a resolved index the live set: its whole files become Aurora DVD overlay files, its records are patched
 *            into reads by the host loader (dvd_host.c).
 */
#include "port_paths.h"
#include "port_mods.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_misc.h>
#include <aurora/dvd.h>
#include <dolphin/dvd.h>
#include <game/marshal.h>
#include <game/thp.h>

#include "file_convert.h"
#include "port_arena_check.h"
#include "port_arenas.h"
#include "port_data_tables.h"
#include "port_debug.h"
#include "port_dol_data.h"
#include "port_enemy_routes.h"
#include "port_missions.h"
#include "port_mods_data.h"
#include "port_mods_fs.h"
#include "port_mods_layouts.h"
#include "port_mods_validate.h"
#include "port_monsters.h"
#include "port_props.h"
#include "port_settings.h"
#include "port_stages.h"

#define MAX_MODS 128
#define MAX_FILES_PER_MOD 20000
#define MAX_DEPTH 12
#define MOD_MSG_MAX 64
#define NAME_MAX_LEN 96
#define MAX_REQUIRES 16 /* mods one `requires` line may name */

/* ---- helpers -------------------------------------------------------------------------------------------------------- */

static void* xrealloc(void* p, size_t n)
{
    void* q = realloc(p, n);

    if (q == NULL) {
        fprintf(stderr, "[mods] out of memory\n");
        abort();
    }
    return q;
}

static char* xstrdup(const char* s)
{
    size_t n = strlen(s) + 1;
    char* p = (char*)xrealloc(NULL, n);

    memcpy(p, s, n);
    return p;
}

#define GROW(arr, n, cap)                                                                                              \
    do {                                                                                                               \
        if ((n) >= (cap)) {                                                                                            \
            (cap) = (cap) ? (cap) * 2 : 8;                                                                             \
            (arr) = xrealloc((arr), (size_t)(cap) * sizeof(*(arr)));                                                   \
        }                                                                                                              \
    } while (0)

static int ieq(const char* a, const char* b)
{
    for (; *a != '\0' && *b != '\0'; a++, b++) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return 0;
        }
    }
    return *a == *b;
}

static int icmp(const char* a, const char* b)
{
    for (; *a != '\0' && *b != '\0'; a++, b++) {
        int d = tolower((unsigned char)*a) - tolower((unsigned char)*b);

        if (d != 0) {
            return d;
        }
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static void copy_str(char* dst, size_t size, const char* src)
{
    snprintf(dst, size, "%s", src);
}

static int trace_on(void)
{
    return port_debug(PORT_DBG_TRACE_MODS);
}

/* ---- types ---------------------------------------------------------------------------------------------------------- */

typedef struct ModMsg {
    int level; /* 0 note, 1 warning, 2 refused */
    char text[480];
} ModMsg;

/* One accepted file of a mod. */
typedef struct ModEntry {
    char* host;                      /* absolute path of the loose file */
    char* rel;                       /* path below files/, as found */
    char key[160];                   /* normalised game path of a whole file, or of the archive for a record */
    uint64_t size;
    const PortArchiveLayout* layout; /* non-NULL: a record of that archive */
    uint32_t index;                  /* record index */
    uint32_t start;                  /* record: byte offset in the archive */
    uint32_t room;                   /* record: bytes the layout gives it */
    uint64_t arena_borrow;           /* the arenas of required mods the file names (bit a: arena a), port_arena_check.h */
} ModEntry;

typedef struct PortMod {
    char name[NAME_MAX_LEN]; /* folder name */
    char path[320];          /* the mod's folder */
    char title[96];
    char author[64];
    char version[32];
    char description[256];
    ModEntry* entries;
    int n_entries, cap_entries;
    ModMsg msgs[MOD_MSG_MAX];
    int n_msgs;
    int whole, records, refused, warned;
    PortModData* data;           /* the checked edits of data/*.toml, or NULL (stage 2) */
    int data_fields, data_text;  /* how many of them (members of tables, text messages) */
    /* mod.ini's `requires` line (docs/mods.md, "Requires"): the mods it names, each one's position in the scan (-1: not installed),
     * and per arena the 1-based place on that line of the mod whose arena entry it takes (0: none) */
    char requires[MAX_REQUIRES][NAME_MAX_LEN];
    int req_scan[MAX_REQUIRES];
    int n_requires;
    uint8_t borrowed[PORT_ARENA_IDS];
} PortMod;

struct PortModScan {
    char dir[520];
    PortMod* mods;
    int n_mods;
    unsigned serial;
};

typedef struct IdxRecord {
    uint32_t index, start, room;
    uint64_t size;
    char* host;        /* the loose file, or "disc:<path>" for bytes of a disc file (a new stage's scenery reference, port_stages.h) */
    uint32_t disc_off; /* "disc:" records: the first byte in that file */
    int mod; /* position in the load order */
} IdxRecord;

typedef struct IdxArchive {
    char key[160];
    const PortArchiveLayout* layout;
    IdxRecord* recs;
    int n, cap;
    uint32_t virt_len; /* the longest end of a record: the file is at least this long */
} IdxArchive;

typedef struct IdxWhole {
    char key[160];
    char* rel;
    char* host;
    uint64_t size;
    int mod;
    uint8_t* mem; /* the file's bytes as served when they differ from the host file (a mission script with renumbered text ids), or NULL */
} IdxWhole;

struct PortModIndex {
    int n_mods;
    char (*mod_name)[NAME_MAX_LEN]; /* load order */
    PortModLive* mod_live;          /* load order: name, title, version and folder (the versus manifest, port_mods_live_list) */
    unsigned char* mod_enabled;
    int* mod_scan;                  /* load order position -> scan position */
    int* win;                       /* entries of each position that win */
    IdxWhole* whole;
    int n_whole, cap_whole;
    IdxArchive* arch;
    int n_arch, cap_arch;
    char** conflicts;
    int n_conflicts, cap_conflicts;
    int refused;
    int enabled;
    int installed;
    unsigned scan_serial;
    PortDataSet* data;       /* the merged data edits of the enabled mods */
    PortRoutePlan* routes;   /* the enemy routes of the set, checked (port_enemy_routes.h) */
    /* the resolve's own lines on a mod (a required mod that is disabled, the order a requires line changed), shown with its scan messages */
    struct IdxNote* notes;
    int n_notes, cap_notes;
};

typedef struct IdxNote {
    int pos; /* load order position */
    int level;
    char text[480];
} IdxNote;

/* ---- statistics ---------------------------------------------------------------------------------------------------- */

static PortModsStats g_stats;

void port_mods_stats(PortModsStats* out)
{
    *out = g_stats;
}

/* ---- path rules ----------------------------------------------------------------------------------------------------- */

int port_mods_rel_path_ok(const char* rel)
{
    const char* p = rel;
    const char* comp = rel;

    if (rel == NULL || rel[0] == '\0' || rel[0] == '/' || rel[0] == '\\') {
        return 0;
    }
    for (;; p++) {
        unsigned char c = (unsigned char)*p;

        if (c == '/' || c == '\0') {
            size_t n = (size_t)(p - comp);

            if (n == 0) {
                return 0; /* an empty component: "a//b" or a trailing slash */
            }
            if ((n == 1 && comp[0] == '.') || (n == 2 && comp[0] == '.' && comp[1] == '.')) {
                return 0;
            }
            if (comp[n - 1] == '.' || comp[n - 1] == ' ') {
                return 0; /* Windows drops them: ".. " would name ".." */
            }
            if (c == '\0') {
                return 1;
            }
            comp = p + 1;
        } else if (c < 0x20 || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            return 0;
        }
    }
}

/* ---- messages ------------------------------------------------------------------------------------------------------- */

static void mod_msg(PortMod* m, int level, const char* fmt, ...)
{
    char text[480];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    if (level == 2) {
        m->refused++;
    } else if (level == 1) {
        m->warned++;
    }
    if (m->n_msgs < MOD_MSG_MAX) {
        m->msgs[m->n_msgs].level = level;
        copy_str(m->msgs[m->n_msgs].text, sizeof(m->msgs[m->n_msgs].text), text);
        m->n_msgs++;
    }
    if (level >= 1) {
        printf("[mods] %s: %s: %s\n", m->name, level == 2 ? "refused" : "warning", text);
    }
}

/* ---- reading a mod ---------------------------------------------------------------------------------------------------- */

static void trim_in_place(char* s)
{
    char* p = s;
    size_t n;

    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }
    n = strlen(p);
    while (n > 0 && isspace((unsigned char)p[n - 1])) {
        n--;
    }
    memmove(s, p, n);
    s[n] = '\0';
}

/* A `requires` value: mod names separated by commas (several lines add up); a name twice counts once. */
static void add_requires(PortMod* m, const char* value)
{
    const char* p = value;

    while (*p != '\0') {
        const char* end = strchr(p, ',');
        size_t n = end != NULL ? (size_t)(end - p) : strlen(p);
        char name[NAME_MAX_LEN];
        int k, dup = 0;

        if (n >= sizeof(name)) {
            n = sizeof(name) - 1;
        }
        memcpy(name, p, n);
        name[n] = '\0';
        trim_in_place(name);
        n = strlen(name);
        if (n >= 2 && name[0] == '"' && name[n - 1] == '"') {
            name[n - 1] = '\0';
            memmove(name, name + 1, n - 1);
            trim_in_place(name);
        }
        for (k = 0; k < m->n_requires; k++) {
            dup |= ieq(m->requires[k], name);
        }
        if (name[0] != '\0' && !dup) {
            if (m->n_requires < MAX_REQUIRES) {
                copy_str(m->requires[m->n_requires++], NAME_MAX_LEN, name);
            } else {
                mod_msg(m, 1, "mod.ini: requires names more than %d mods: \"%s\" and the rest are not used", MAX_REQUIRES, name);
            }
        }
        if (end == NULL) {
            break;
        }
        p = end + 1;
    }
}

/* mod.ini: "key = value" lines (name, author, version, description, requires), '#' or ';' comments, [sections] ignored. */
static void parse_ini(PortMod* m, const char* path)
{
    size_t size = 0;
    char* data = (char*)SDL_LoadFile(path, &size);
    char* text;
    char* line;
    char* next;

    if (data == NULL) {
        return;
    }
    if (size > 65536) {
        size = 65536;
    }
    text = (char*)xrealloc(NULL, size + 1);
    memcpy(text, data, size);
    text[size] = '\0';
    SDL_free(data);
    if ((unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) {
        memmove(text, text + 3, strlen(text + 3) + 1);
    }
    for (line = text; line != NULL; line = next) {
        char* eq;
        char key[32];
        size_t vlen;

        next = strchr(line, '\n');
        if (next != NULL) {
            *next++ = '\0';
        }
        trim_in_place(line);
        if (line[0] == '\0' || line[0] == '#' || line[0] == ';' || line[0] == '[') {
            continue;
        }
        eq = strchr(line, '=');
        if (eq == NULL) {
            continue;
        }
        *eq = '\0';
        copy_str(key, sizeof(key), line);
        trim_in_place(key);
        trim_in_place(eq + 1);
        vlen = strlen(eq + 1);
        if (vlen >= 2 && eq[1] == '"' && eq[vlen] == '"') {
            eq[vlen] = '\0';
            eq++;
        }
        if (ieq(key, "name")) {
            copy_str(m->title, sizeof(m->title), eq + 1);
        } else if (ieq(key, "author")) {
            copy_str(m->author, sizeof(m->author), eq + 1);
        } else if (ieq(key, "version")) {
            copy_str(m->version, sizeof(m->version), eq + 1);
        } else if (ieq(key, "description")) {
            copy_str(m->description, sizeof(m->description), eq + 1);
        } else if (ieq(key, "requires")) {
            add_requires(m, eq + 1);
        }
    }
    free(text);
}

typedef struct WalkCtx {
    PortMod* mod;
    char root[640];       /* <mod>/files/ with a trailing slash */
    size_t root_len;
    char root_canon[640]; /* the real path of files/ */
    int files;
    int overflow;
} WalkCtx;

static int entry_cmp(const void* a, const void* b)
{
    const ModEntry* x = (const ModEntry*)a;
    const ModEntry* y = (const ModEntry*)b;
    int d = strcmp(x->key, y->key);

    if (d != 0) {
        return d;
    }
    if (x->index != y->index) {
        return x->index < y->index ? -1 : 1;
    }
    return strcmp(x->rel, y->rel);
}

/* ---- movie files ------------------------------------------------------------------------------------------------------
 * The movie player (src/game/thp.c) trusts its file: it carves the three picture planes, 20 frame buffers and 6 audio buffers
 * out of the game arena behind the MoviePlayer at MOVIE_ARENA_OFFSET with sizes from the file's header (thp.c:415-445), reads
 * each frame with the size the previous frame names (thp.c:507-531) and decodes as many audio samples as the frame says
 * (movie_decode_audio). A replacement movie is walked once here, at scan time: one whose buffers would not fit the arena, or whose
 * frames or sample counts would write past those buffers, is refused. Aurora's THPVideoDecode takes the picture size from the
 * frame's own data, which is not checked (docs/mods.md: only install mods you trust). */
#define MODS_GAME_ARENA_SIZE 0xD38000u /* game_arena_reserve (src/game/sys_init.c) */

static uint32_t rd_be32(const uint8_t* p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static int read_at(SDL_IOStream* io, uint64_t off, void* buf, size_t n)
{
    return SDL_SeekIO(io, (Sint64)off, SDL_IO_SEEK_SET) >= 0 && SDL_ReadIO(io, buf, n) == n;
}

static uint64_t round32(uint64_t v)
{
    return (v + 31) & ~(uint64_t)31;
}

int port_mods_check_movie(const char* path, uint64_t size, char* why, size_t why_size)
{
    SDL_IOStream* io = SDL_IOFromFile(path, "rb");
    uint8_t hdr[0x30], comp[0x14], b[8 + 4 * 16];
    uint32_t sizes[16];
    uint32_t max_buf, max_audio, frames, ncomp, width = 0, height = 0, i, k;
    uint64_t off, frame_size, need, room, hdr_len;
    int has_audio = 0;
    int ok = 0;

    why[0] = '\0';
    if (io == NULL) {
        snprintf(why, why_size, "cannot be read");
        return 0;
    }
    if (!read_at(io, 0, hdr, sizeof(hdr)) || memcmp(hdr, "THP\0", 4) != 0 || rd_be32(hdr + 4) != 0x10000) {
        snprintf(why, why_size, "not a THP 1.0 movie (the player stops on it)");
        goto out;
    }
    max_buf = rd_be32(hdr + 0x08);
    max_audio = rd_be32(hdr + 0x0C);
    frames = rd_be32(hdr + 0x14);
    off = rd_be32(hdr + 0x20);
    if (!read_at(io, off, comp, sizeof(comp))) {
        snprintf(why, why_size, "the component table at 0x%llX is past the end", (unsigned long long)off);
        goto out;
    }
    ncomp = rd_be32(comp);
    if (ncomp == 0 || ncomp > 16) {
        snprintf(why, why_size, "%u components (the player holds 1 to 16)", ncomp);
        goto out;
    }
    off += sizeof(comp);
    for (i = 0; i < ncomp; i++) {
        uint8_t info[12];

        if (comp[4 + i] == 0) {
            if (!read_at(io, off, info, 8)) {
                snprintf(why, why_size, "the video information is past the end");
                goto out;
            }
            width = rd_be32(info);
            height = rd_be32(info + 4);
            off += 8;
        } else if (comp[4 + i] == 1) {
            has_audio = 1;
            off += 12;
        } else {
            snprintf(why, why_size, "component %u has the unknown type %u", i, comp[4 + i]);
            goto out;
        }
    }

    /* the buffers the player carves, against the arena behind the player (thp.c:288 and 415-445) */
    need = round32((uint64_t)width * height) + 2 * round32((uint64_t)width * height / 4) + MOVIE_READ_BUFS * round32(max_buf) +
           (has_audio ? MOVIE_AUDIO_BUFS * round32((uint64_t)max_audio * 4) : 0);
    room = MODS_GAME_ARENA_SIZE - MOVIE_ARENA_OFFSET - round32(sizeof(MoviePlayer));
    if (width > 0x10000 || height > 0x10000 || need > room) {
        snprintf(why, why_size, "%ux%u, frames up to %u bytes and %u audio samples need %llu bytes of buffers; the arena has %llu",
                 width, height, max_buf, max_audio, (unsigned long long)need, (unsigned long long)room);
        goto out;
    }

    /* every frame the player reads: its size is named by the previous one, its audio says how many samples it decodes */
    if (frames > size / 8) {
        snprintf(why, why_size, "%u frames do not fit a file of %llu bytes", frames, (unsigned long long)size);
        goto out;
    }
    off = rd_be32(hdr + 0x28);
    frame_size = rd_be32(hdr + 0x18);
    hdr_len = 8 + 4 * (uint64_t)ncomp;
    for (i = 0; i < frames; i++) {
        uint64_t pos;

        if (frame_size < hdr_len || frame_size > max_buf || off + frame_size > size || !read_at(io, off, b, (size_t)hdr_len)) {
            snprintf(why, why_size, "frame %u (0x%llX bytes at 0x%llX) does not fit its buffer of %u bytes or the file", i,
                     (unsigned long long)frame_size, (unsigned long long)off, max_buf);
            goto out;
        }
        for (k = 0; k < ncomp; k++) {
            sizes[k] = rd_be32(b + 8 + 4 * k);
        }
        pos = off + hdr_len;
        for (k = 0; k < ncomp; k++) {
            if (comp[4 + k] == 1 && has_audio) {
                uint8_t ah[8];

                if (pos + 80 > off + frame_size || !read_at(io, pos, ah, sizeof(ah)) || rd_be32(ah + 4) > max_audio) {
                    snprintf(why, why_size, "frame %u: its audio does not fit the frame or has more than %u samples", i, max_audio);
                    goto out;
                }
            }
            pos += sizes[k];
        }
        off += frame_size;
        frame_size = rd_be32(b);
    }
    ok = 1;
out:
    SDL_CloseIO(io);
    return ok;
}

/* A whole file that replaces an archive (Texture/SYSTEM.MRG, Model/BATTLE03.MRG, ...): every model or texture record in it goes through
 * the same checks as a loose record, so a damaged one is found at scan time. Records that start with a zero word are empty slots. Files
 * over 64 MB (MONSTER.MRG is 93 MB) are not read at scan time. Returns 0 and the reason in `why` for the first record that fails. */
static int check_archive_file(const char* full, uint64_t size, const PortArchiveLayout* l, char* why, size_t why_size)
{
    SDL_IOStream* io;
    uint32_t i;
    int ok = 1;

    if (size > (64u << 20) || (l->kind != PORT_REC_HSD && l->kind != PORT_REC_TPL)) {
        return 1;
    }
    io = SDL_IOFromFile(full, "rb");
    if (io == NULL) {
        return 1;
    }
    for (i = 0; i < l->count && ok; i++) {
        uint32_t start, room;
        uint8_t* buf;
        size_t n;
        PortRecordCheck chk;

        if (!port_layout_span(l, i, &start, &room) || room == 0 || start >= size) {
            continue;
        }
        n = (size_t)(size - start < room ? size - start : room);
        buf = (uint8_t*)xrealloc(NULL, n + 16);
        if (SDL_SeekIO(io, (Sint64)start, SDL_IO_SEEK_SET) < 0 || SDL_ReadIO(io, buf, n) != n) {
            free(buf);
            break;
        }
        if (n >= 4 && (buf[0] | buf[1] | buf[2] | buf[3]) == 0) {
            free(buf); /* an empty slot */
            continue;
        }
        if (l->kind == PORT_REC_HSD) {
            port_mods_check_hsd(buf, n, room, &chk);
        } else {
            port_mods_check_tpl(buf, n, room, &chk);
        }
        free(buf);
        if (!chk.ok) {
            snprintf(why, why_size, "record %u of %s: %s", i, l->path, chk.text);
            ok = 0;
        }
    }
    SDL_CloseIO(io);
    return ok;
}

/*
 * Arena values in a terrain or mission script file (port_arena_check.h): a terrain cell whose id is no arena a battle can use (a cell
 * that holds the disc's own value at that place is left alone), an engagement command naming such an arena. 1 = nothing to refuse.
 */
static int check_arena_values(const char* key, const char* full, uint64_t size, char* why, size_t why_size)
{
    PortFileKind kind = port_file_classify(key);
    int terrain = kind == PORT_FILE_MAP_TERRAIN && size == PORT_TERRAIN_SIZE;
    int script = kind == PORT_FILE_MISSION_SCRIPT && size == PORT_LSC_SIZE;
    size_t n = 0;
    uint8_t* bytes;
    int ok = 1;

    if (!terrain && !script) {
        return 1;
    }
    bytes = (uint8_t*)SDL_LoadFile(full, &n);
    if (bytes == NULL || n != (size_t)size) {
        SDL_free(bytes);
        snprintf(why, why_size, "cannot read the file (or it changed while scanning)");
        return 0;
    }
    if (terrain) {
        const uint8_t* disc = NULL;
        int a = atoi(key + 3), b = atoi(key + 11), x = 0, z = 0, id = 0, bad;
        char w[400];

        if (strchr(key, '/') == NULL && a == b) { /* the game reads map<stage>_map_<stage>.dat from the disc's root */
            disc = port_arena_disc_terrain(a);
        }
        bad = port_arena_check_terrain(bytes + PORT_TERRAIN_IDS_OFF, disc, &x, &z, &id, w, sizeof(w));
        if (bad > 0) {
            snprintf(why, why_size,
                     "%d terrain cell%s hold%s an id no battle can use as its arena%s; the first is id %d (0x%02X) at column %d, row %d: %s (a cell's id "
                     "is the arena of a battle fought on it: use an arena that can hold a battle, or 0x63 for a wall)",
                     bad, bad == 1 ? "" : "s", bad == 1 ? "s" : "", disc != NULL ? " where the disc's file has another id" : "", id, id, x, z, w);
            ok = 0;
        }
    } else {
        char w[560];
        int bad = port_arena_check_script(bytes, n, w, sizeof(w));

        if (bad > 0) {
            snprintf(why, why_size, "%d engagement command%s cannot start a battle; the first is %s", bad, bad == 1 ? "" : "s",
                     w);
            ok = 0;
        }
    }
    SDL_free(bytes);
    return ok;
}

static void add_file(WalkCtx* c, const char* full, uint64_t size)
{
    PortMod* m = c->mod;
    const char* rel = full + c->root_len;
    char canon[1024];
    char key[160];
    char parent[160];
    const char* leaf;
    const char* slash;
    const PortArchiveLayout* layout = NULL;
    ModEntry e;

    if (c->files >= MAX_FILES_PER_MOD) {
        if (!c->overflow) {
            c->overflow = 1;
            mod_msg(m, 2, "more than %d files: the rest are ignored", MAX_FILES_PER_MOD);
        }
        return;
    }
    c->files++;
    if (!port_mods_rel_path_ok(rel)) {
        mod_msg(m, 2, "files/%s: the path is not allowed (absolute, \"..\", a colon, a backslash or a special character)", rel);
        return;
    }
    if (!port_fs_canonical(full, canon, sizeof(canon)) || !port_fs_within(c->root_canon, canon)) {
        mod_msg(m, 2, "files/%s: a link that leaves the mod's files folder", rel);
        return;
    }
    if (size > 0x7FFFFFFFull) {
        mod_msg(m, 2, "files/%s: larger than 2 GiB", rel);
        return;
    }
    if (port_path_key(rel, key, sizeof(key)) == 0) {
        mod_msg(m, 2, "files/%s: the path is too long", rel);
        return;
    }
    memset(&e, 0, sizeof(e));
    slash = strrchr(key, '/');
    if (slash != NULL) {
        size_t n = (size_t)(slash - key);

        memcpy(parent, key, n);
        parent[n] = '\0';
        leaf = slash + 1;
        layout = port_layout_find(parent);
    } else {
        parent[0] = '\0';
        leaf = key;
    }

    if (layout != NULL) {
        /* <archive>/<index>.<ext>: one record */
        const char* p = leaf;
        uint32_t index = 0;
        int digits = 0;
        uint32_t start, room;

        while (isdigit((unsigned char)*p) && digits < 7) {
            index = index * 10u + (uint32_t)(*p - '0');
            p++;
            digits++;
        }
        if (digits == 0 || digits >= 7 || (*p != '.' && *p != '\0')) {
            mod_msg(m, 2, "files/%s: a file inside %s is a record and must be named <index>.<ext> (decimal record index)", rel,
                    layout->path);
            return;
        }
        if (!port_layout_span(layout, index, &start, &room)) {
            if (index >= layout->max_count) {
                mod_msg(m, 2, "files/%s: record %u is past the last record the game can address (%u): %s", rel, index,
                        layout->max_count - 1, layout->source);
            } else {
                mod_msg(m, 2, "files/%s: the offset table of %s gives record %u no room (an empty slot)", rel, layout->path, index);
            }
            return;
        }
        if (size > room) {
            mod_msg(m, 2, "files/%s: %llu bytes do not fit record %u of %s, which has room for %u bytes (%s)", rel,
                    (unsigned long long)size, index, layout->path, room, layout->source);
            return;
        }
        if (layout->kind == PORT_REC_HSD || layout->kind == PORT_REC_TPL) {
            /* the inside of the record: the port's own converters run on it as the game's read would deliver it, so a file they cannot
             * convert is refused now instead of failing in the game (port_mods_validate.c) */
            size_t n = 0;
            void* bytes;
            PortRecordCheck chk;

            if (size == 0) {
                mod_msg(m, 2, "files/%s: the file is empty", rel);
                return;
            }
            bytes = SDL_LoadFile(full, &n);
            if (bytes == NULL || n != (size_t)size) {
                SDL_free(bytes);
                mod_msg(m, 2, "files/%s: cannot read the file (or it changed while scanning)", rel);
                return;
            }
            if (layout->kind == PORT_REC_HSD) {
                port_mods_check_hsd((const uint8_t*)bytes, n, room, &chk);
            } else {
                port_mods_check_tpl((const uint8_t*)bytes, n, room, &chk);
            }
            SDL_free(bytes);
            if (!chk.ok) {
                mod_msg(m, 2, "files/%s: refused %s: %s", rel, layout->kind == PORT_REC_HSD ? "model archive" : "texture", chk.text);
                return;
            }
            if (chk.warning) {
                mod_msg(m, 1, "files/%s: %s", rel, chk.text);
            }
        }
        if (index >= layout->count && strcmp(layout->path, "Texture/MINIMAP.MRG") == 0) {
            /* asset_host.c's asset_load reads records 23..28 for the new stages (docs/new-maps.md) */
            mod_msg(m, 0, "files/%s: appends record %u past the %u records of the disc's file: the minimap of stage %u, drawn when the map "
                          "of that stage is played",
                    rel, index, layout->count, index);
        } else if (index >= layout->count) {
            mod_msg(m, 0, "files/%s: appends record %u past the %u records of the disc's file; the game's own range checks may not "
                          "reach it yet",
                    rel, index, layout->count);
        }
        e.layout = layout;
        e.index = index;
        e.start = start;
        e.room = room;
        copy_str(e.key, sizeof(e.key), parent);
    } else {
        const PortFileRule* rule = port_file_rule_find(key);
        char prefix[160];
        size_t pi;

        /* a folder named like an archive holds its records directly; deeper, the path would need a folder where the disc has a file */
        for (pi = 0; key[pi] != '\0'; pi++) {
            if (key[pi] == '/') {
                memcpy(prefix, key, pi);
                prefix[pi] = '\0';
                if (port_layout_find(prefix) != NULL) {
                    mod_msg(m, 2, "files/%s: inside the folder %s, which stands for the archive: its record files go directly in it", rel,
                            prefix);
                    return;
                }
            }
        }
        if (rule != NULL) {
            if (rule->refuse) {
                mod_msg(m, 2, "files/%s: %s", rel, rule->what);
                return;
            }
            if (rule->exact != 0 && size != rule->exact) {
                mod_msg(m, 2, "files/%s: %llu bytes; the game's file is %u bytes and the port converts it by that layout (%s)", rel,
                        (unsigned long long)size, rule->exact, rule->what);
                return;
            }
            if (rule->cap != 0 && size > rule->cap) {
                mod_msg(m, 2, "files/%s: %llu bytes do not fit the game's buffer of %u bytes: %s (%s)", rel, (unsigned long long)size,
                        rule->cap, rule->what, rule->source);
                return;
            }
        } else {
            mod_msg(m, 0, "files/%s: not a file the game reads (yet); it is added to the disc under that name", rel);
        }
        {
            const PortArchiveLayout* whole = port_layout_find(key);
            char why[360];

            if (whole != NULL && !check_archive_file(full, size, whole, why, sizeof(why))) {
                mod_msg(m, 2, "files/%s: refused: %s", rel, why);
                return;
            }
        }
        if (port_glob_match("movie/*.thp", key)) {
            char why[256];

            if (!port_mods_check_movie(full, size, why, sizeof(why))) {
                mod_msg(m, 2, "files/%s: refused movie: %s", rel, why);
                return;
            }
        }
        {
            char why[640];

            port_arena_borrow_reset();
            if (!check_arena_values(key, full, size, why, sizeof(why))) {
                mod_msg(m, 2, "files/%s: %s", rel, why);
                return;
            }
            e.arena_borrow = port_arena_borrow_take(); /* the arenas of required mods it names */
        }
        copy_str(e.key, sizeof(e.key), key);
    }
    e.host = xstrdup(full);
    e.rel = xstrdup(rel);
    e.size = size;
    GROW(m->entries, m->n_entries, m->cap_entries);
    m->entries[m->n_entries++] = e;
    if (e.layout != NULL) {
        m->records++;
    } else {
        m->whole++;
    }
}

static SDL_EnumerationResult SDLCALL walk_cb(void* ud, const char* dirname, const char* fname);

static void walk_dir(WalkCtx* c, const char* dir, int depth)
{
    (void)depth;
    if (!SDL_EnumerateDirectory(dir, walk_cb, c)) {
        mod_msg(c->mod, 1, "cannot read %s: %s", dir, SDL_GetError());
    }
}

static int g_walk_depth;

static SDL_EnumerationResult SDLCALL walk_cb(void* ud, const char* dirname, const char* fname)
{
    WalkCtx* c = (WalkCtx*)ud;
    char full[1024];
    SDL_PathInfo info;
    size_t dn = strlen(dirname);

    if (fname[0] == '.') {
        return SDL_ENUM_CONTINUE; /* .gitkeep, .DS_Store, ... */
    }
    snprintf(full, sizeof(full), "%s%s%s", dirname, (dn > 0 && dirname[dn - 1] != '/' && dirname[dn - 1] != '\\') ? "/" : "", fname);
    {
        char* b;

        for (b = full; *b != '\0'; b++) {
            if (*b == '\\') {
                *b = '/';
            }
        }
    }
    if (strlen(full) <= c->root_len) {
        return SDL_ENUM_CONTINUE;
    }
    if (!SDL_GetPathInfo(full, &info)) {
        return SDL_ENUM_CONTINUE;
    }
    if (info.type == SDL_PATHTYPE_DIRECTORY) {
        char canon[1024];

        if (g_walk_depth >= MAX_DEPTH) {
            mod_msg(c->mod, 2, "%s: folders nested more than %d deep", full + c->root_len, MAX_DEPTH);
            return SDL_ENUM_CONTINUE;
        }
        if (!port_fs_canonical(full, canon, sizeof(canon)) || !port_fs_within(c->root_canon, canon)) {
            mod_msg(c->mod, 2, "files/%s: a link to a folder outside the mod's files folder", full + c->root_len);
            return SDL_ENUM_CONTINUE;
        }
        g_walk_depth++;
        walk_dir(c, full, g_walk_depth);
        g_walk_depth--;
    } else if (info.type == SDL_PATHTYPE_FILE) {
        add_file(c, full, (uint64_t)info.size);
    }
    return SDL_ENUM_CONTINUE;
}

static void data_msg(void* user, int level, const char* text)
{
    mod_msg((PortMod*)user, level, "%s", text);
}

/* `req`: the arenas the mod takes from the mods it requires (port_arena_check.h, `borrowed` marks), or NULL. */
static void scan_mod(PortMod* m, const PortArenaView* req)
{
    WalkCtx c;
    char files[640];
    char mod_canon[640];
    char files_canon[640];
    SDL_PathInfo info;

    m->data = port_moddata_scan(m->path, req, data_msg, m);
    if (m->data != NULL) {
        port_moddata_counts(m->data, &m->data_fields, &m->data_text);
    }
    snprintf(files, sizeof(files), "%s/files", m->path);
    if (!SDL_GetPathInfo(files, &info) || info.type != SDL_PATHTYPE_DIRECTORY) {
        if (m->data == NULL) {
            mod_msg(m, 1, "no files or data folder (%s): the mod has nothing to load", m->path);
        }
        return;
    }
    if (!port_fs_canonical(m->path, mod_canon, sizeof(mod_canon)) || !port_fs_canonical(files, files_canon, sizeof(files_canon))) {
        mod_msg(m, 2, "cannot resolve the files folder");
        return;
    }
    if (!port_fs_within(mod_canon, files_canon)) {
        mod_msg(m, 2, "the files folder is a link that leaves the mod's folder");
        return;
    }
    memset(&c, 0, sizeof(c));
    c.mod = m;
    snprintf(c.root, sizeof(c.root), "%s/", files);
    c.root_len = strlen(c.root);
    copy_str(c.root_canon, sizeof(c.root_canon), files_canon);
    g_walk_depth = 0;
    {
        /* the mod's terrain files and scripts are judged by its own view of the arena table: the disc's with the arenas the mod's
         * data/ folder repairs or adds (port_arena_check.h) */
        PortArenaView disc;
        const PortArenaView* v = port_moddata_judge_view(m->data);

        if (v == NULL) {
            port_arena_view_disc(&disc);
            port_arena_view_borrow(&disc, NULL, req);
            v = &disc;
        }
        memcpy(m->borrowed, v->borrowed, sizeof(m->borrowed));
        port_arena_view_begin(v);
        walk_dir(&c, files, 0);
        port_arena_view_end();
    }
    if (m->n_entries > 1) {
        qsort(m->entries, (size_t)m->n_entries, sizeof(ModEntry), entry_cmp);
    }
}

/* The scan position of the mod a requires line names: the folder name (any case), else the mod.ini name of exactly one mod; -1. */
static int find_required(const PortModScan* s, const char* name)
{
    int i, found = -1, n = 0;

    for (i = 0; i < s->n_mods; i++) {
        if (ieq(s->mods[i].name, name)) {
            return i;
        }
    }
    for (i = 0; i < s->n_mods; i++) {
        if (ieq(s->mods[i].title, name)) {
            found = i;
            n++;
        }
    }
    return n == 1 ? found : -1;
}

/* A usable arena (19 and up) in a mod's own view: one a mod that requires it may name. */
static int view_provides(const PortArenaView* v, int a)
{
    char why[300];

    return a >= PORT_ARENA_NEW_FIRST && v->exists[a] && port_arena_masks_ok(v->like[a], v->masks[a], why, sizeof(why));
}

/*
 * The requires lines of a scan (docs/new-arenas.md, "Arenas of required mods"): before any mod's files are checked, every mod's own
 * arena entries are read; each mod is then scanned with the arenas its required mods define (the first on its line that defines an
 * arena gives it), and a refusal of an arena it cannot name gets a hint: the required mod that is not installed, or the mod that
 * defines the arena when the requires line does not name it.
 */
static void scan_all(PortModScan* s)
{
    PortArenaView* own = (PortArenaView*)xrealloc(NULL, (size_t)s->n_mods * sizeof(PortArenaView));
    uint8_t(*touch)[PORT_ARENA_IDS] = xrealloc(NULL, (size_t)s->n_mods * sizeof(*touch));
    int i, k, a;

    for (i = 0; i < s->n_mods; i++) {
        PortMod* m = &s->mods[i];
        char ini[640];

        snprintf(ini, sizeof(ini), "%s/mod.ini", m->path);
        parse_ini(m, ini);
        if (m->title[0] == '\0') {
            copy_str(m->title, sizeof(m->title), m->name);
        }
    }
    for (i = 0; i < s->n_mods; i++) {
        port_moddata_arena_prepass(s->mods[i].path, &own[i], touch[i]);
    }
    for (i = 0; i < s->n_mods; i++) {
        PortMod* m = &s->mods[i];
        PortArenaView req;
        char missing[400];
        size_t mn = 0;

        port_arena_view_disc(&req);
        missing[0] = '\0';
        for (k = 0; k < m->n_requires; k++) {
            int r = find_required(s, m->requires[k]);

            m->req_scan[k] = r;
            if (r == i) {
                mod_msg(m, 1, "mod.ini: requires names the mod itself (\"%s\"); not used", m->requires[k]);
                m->req_scan[k] = -1;
                continue;
            }
            if (r < 0) {
                mod_msg(m, 1, "requires \"%s\", which is not installed: the mod's entries that name its arenas are refused", m->requires[k]);
                if (mn < sizeof(missing)) {
                    mn += (size_t)snprintf(missing + mn, sizeof(missing) - mn, "%s\"%s\"", mn > 0 ? ", " : "", m->requires[k]);
                }
                continue;
            }
            if (r >= 0 && !ieq(s->mods[r].name, m->requires[k])) {
                copy_str(m->requires[k], NAME_MAX_LEN, s->mods[r].name); /* named by its mod.ini name: keep the folder name */
            }
            for (a = PORT_ARENA_NEW_FIRST; a < PORT_ARENA_IDS; a++) {
                if (!req.borrowed[a] && view_provides(&own[r], a)) {
                    req.exists[a] = 1;
                    req.like[a] = own[r].like[a];
                    memcpy(req.masks[a], own[r].masks[a], sizeof(req.masks[a]));
                    req.borrowed[a] = (uint8_t)(k + 1);
                }
            }
        }
        port_arena_hints_clear();
        for (a = PORT_ARENA_NEW_FIRST; a < PORT_ARENA_IDS; a++) {
            char hint[240];
            size_t hn = 0;
            int j, others = 0;

            hint[0] = '\0';
            if (missing[0] != '\0') {
                hn += (size_t)snprintf(hint, sizeof(hint), "the mod requires %s, which is not installed", missing);
            }
            for (j = 0; j < s->n_mods && others == 0 && !touch[i][a]; j++) { /* an arena the mod has an entry for is its own */
                int named = 0;

                for (k = 0; k < m->n_requires; k++) {
                    named |= m->req_scan[k] == j;
                }
                if (j != i && !named && view_provides(&own[j], a)) {
                    others = 1;
                    if (hn < sizeof(hint)) {
                        snprintf(hint + hn, sizeof(hint) - hn, "%s\"%s\" defines arena %d: add `requires = %s` to this mod's mod.ini to use it", hn > 0 ? "; " : "",
                                 s->mods[j].name, a, s->mods[j].name);
                    }
                }
            }
            port_arena_hint_set(a, hint);
        }
        scan_mod(m, &req);
        port_arena_hints_clear();
    }
    free(own);
    free(touch);
}

static int mod_name_cmp(const void* a, const void* b)
{
    return icmp(((const PortMod*)a)->name, ((const PortMod*)b)->name);
}

typedef struct DirList {
    char names[MAX_MODS][NAME_MAX_LEN];
    int n;
    const char* dir;
    int too_many;
} DirList;

static SDL_EnumerationResult SDLCALL list_cb(void* ud, const char* dirname, const char* fname)
{
    DirList* l = (DirList*)ud;
    char full[1024];
    SDL_PathInfo info;
    size_t dn = strlen(dirname);

    if (fname[0] == '.' || fname[0] == '_') {
        return SDL_ENUM_CONTINUE;
    }
    snprintf(full, sizeof(full), "%s%s%s", dirname, (dn > 0 && dirname[dn - 1] != '/' && dirname[dn - 1] != '\\') ? "/" : "", fname);
    if (!SDL_GetPathInfo(full, &info) || info.type != SDL_PATHTYPE_DIRECTORY) {
        return SDL_ENUM_CONTINUE;
    }
    if (strlen(fname) >= NAME_MAX_LEN) {
        printf("[mods] ignored a folder with a name longer than %d characters: %s\n", NAME_MAX_LEN - 1, fname);
        return SDL_ENUM_CONTINUE;
    }
    if (strchr(fname, '|') != NULL) {
        printf("[mods] ignored \"%s\": a mod folder name cannot contain '|' (the settings use it as a separator)\n", fname);
        return SDL_ENUM_CONTINUE;
    }
    if (l->n >= MAX_MODS) {
        l->too_many = 1;
        return SDL_ENUM_CONTINUE;
    }
    copy_str(l->names[l->n++], NAME_MAX_LEN, fname);
    return SDL_ENUM_CONTINUE;
}

static unsigned g_scan_serial;

PortModScan* port_mods_scan(const char* dir)
{
    PortModScan* s = (PortModScan*)xrealloc(NULL, sizeof(*s));
    DirList* l = (DirList*)xrealloc(NULL, sizeof(*l));
    char* c;
    int i;

    memset(s, 0, sizeof(*s));
    memset(l, 0, sizeof(*l));
    port_arena_snapshot_disc_terrain(); /* the disc's terrain grids, read before any mod's file can stand in for them */
    port_stages_snapshot_disc();        /* the retail stages' terrain and world files, for `vanilla` (port_stages.h) */
    s->serial = ++g_scan_serial;
    copy_str(s->dir, sizeof(s->dir), dir != NULL ? dir : "");
    for (c = s->dir; *c != '\0'; c++) {
        if (*c == '\\') {
            *c = '/';
        }
    }
    {
        size_t n = strlen(s->dir);

        while (n > 1 && s->dir[n - 1] == '/') {
            s->dir[--n] = '\0';
        }
    }
    l->dir = s->dir;
    if (s->dir[0] != '\0') {
        SDL_EnumerateDirectory(s->dir, list_cb, l);
    }
    if (l->too_many) {
        printf("[mods] more than %d mod folders: the rest are ignored\n", MAX_MODS);
    }
    if (l->n > 0) {
        s->mods = (PortMod*)xrealloc(NULL, (size_t)l->n * sizeof(PortMod));
        memset(s->mods, 0, (size_t)l->n * sizeof(PortMod));
        for (i = 0; i < l->n; i++) {
            copy_str(s->mods[i].name, NAME_MAX_LEN, l->names[i]);
            snprintf(s->mods[i].path, sizeof(s->mods[i].path), "%s/%s", s->dir, l->names[i]);
        }
        s->n_mods = l->n;
        qsort(s->mods, (size_t)s->n_mods, sizeof(PortMod), mod_name_cmp);
        scan_all(s);
    }
    free(l);
    return s;
}

void port_mods_scan_free(PortModScan* s)
{
    int i, j;

    if (s == NULL) {
        return;
    }
    for (i = 0; i < s->n_mods; i++) {
        for (j = 0; j < s->mods[i].n_entries; j++) {
            free(s->mods[i].entries[j].host);
            free(s->mods[i].entries[j].rel);
        }
        free(s->mods[i].entries);
        port_moddata_free(s->mods[i].data);
    }
    free(s->mods);
    free(s);
}

/* ---- resolving ---------------------------------------------------------------------------------------------------- */

typedef struct NameList {
    char name[MAX_MODS][NAME_MAX_LEN];
    int n;
} NameList;

/* "a|b|c" -> names, trimmed, without empty ones. */
static void split_names(const char* text, NameList* out)
{
    const char* p = text != NULL ? text : "";

    out->n = 0;
    while (*p != '\0' && out->n < MAX_MODS) {
        const char* end = strchr(p, '|');
        size_t n = end != NULL ? (size_t)(end - p) : strlen(p);

        if (n >= NAME_MAX_LEN) {
            n = NAME_MAX_LEN - 1;
        }
        memcpy(out->name[out->n], p, n);
        out->name[out->n][n] = '\0';
        trim_in_place(out->name[out->n]);
        if (out->name[out->n][0] != '\0') {
            out->n++;
        }
        if (end == NULL) {
            break;
        }
        p = end + 1;
    }
}

static int list_has(const NameList* l, const char* name)
{
    int i;

    for (i = 0; i < l->n; i++) {
        if (ieq(l->name[i], name)) {
            return 1;
        }
    }
    return 0;
}

static void add_conflict(PortModIndex* idx, const char* fmt, ...)
{
    char text[640];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    GROW(idx->conflicts, idx->n_conflicts, idx->cap_conflicts);
    idx->conflicts[idx->n_conflicts++] = xstrdup(text);
}

static void add_note(PortModIndex* idx, int pos, int level, const char* fmt, ...)
{
    IdxNote* n;
    va_list ap;

    GROW(idx->notes, idx->n_notes, idx->cap_notes);
    n = &idx->notes[idx->n_notes++];
    n->pos = pos;
    n->level = level;
    va_start(ap, fmt);
    vsnprintf(n->text, sizeof(n->text), fmt, ap);
    va_end(ap);
    if (level >= 1) {
        printf("[mods] %s: %s: %s\n", idx->mod_name[pos], level == 2 ? "refused" : "warning", n->text);
    }
}

/* "20" or "20, 21": the arenas of a mask. */
static void arena_list(uint64_t arenas, char* out, size_t size)
{
    size_t n = 0;
    int a;

    out[0] = '\0';
    for (a = 0; a < PORT_ARENA_IDS && n < size; a++) {
        if (arenas & ((uint64_t)1 << a)) {
            n += (size_t)snprintf(out + n, size - n, "%s%d", n > 0 ? ", " : "", a);
        }
    }
}

/*
 * The load order with every mod after the mods it requires (docs/mods.md, "Requires"): a depth-first walk over `order` (the
 * settings' order, then alphabetical) that places a mod's required mods before it, in the order of its requires line. A cycle is broken
 * where the walk meets it: the requirement that leads back to a mod already being placed is not used for the order (one line among the
 * conflicts). Disabled mods are ordered too (their place is kept).
 */
typedef struct OrderWalk {
    const PortModScan* scan;
    PortModIndex* idx;
    const int* order;  /* scan positions in the order before this step */
    int* out;
    int n_out;
    unsigned char* state; /* per scan position: 0 not placed, 1 being placed, 2 placed */
    int* stack;
    int depth;
} OrderWalk;

static void order_visit(OrderWalk* w, int j)
{
    const PortMod* m = &w->scan->mods[j];
    int k;

    if (w->state[j] == 2) {
        return;
    }
    w->state[j] = 1;
    w->stack[w->depth++] = j;
    for (k = 0; k < m->n_requires; k++) {
        int r = m->req_scan[k];

        if (r < 0) {
            continue;
        }
        if (w->state[r] == 1) {
            char path[600];
            size_t n = 0;
            int d;

            for (d = 0; d < w->depth && w->stack[d] != r; d++) {
            }
            for (; d < w->depth && n < sizeof(path); d++) {
                n += (size_t)snprintf(path + n, sizeof(path) - n, "\"%s\" -> ", w->scan->mods[w->stack[d]].name);
            }
            if (n < sizeof(path)) {
                snprintf(path + n, sizeof(path) - n, "\"%s\"", w->scan->mods[r].name);
            }
            add_conflict(w->idx, "requires: a cycle (%s): \"%s\" loads before \"%s\", which it requires (the cycle is broken there, by the load order)",
                         path, m->name, w->scan->mods[r].name);
            continue;
        }
        order_visit(w, r);
    }
    w->depth--;
    w->state[j] = 2;
    w->out[w->n_out++] = j;
}

static void order_by_requires(const PortModScan* scan, PortModIndex* idx)
{
    OrderWalk w;
    int i, n = idx->n_mods;

    if (n == 0) {
        return;
    }
    memset(&w, 0, sizeof(w));
    w.scan = scan;
    w.idx = idx;
    w.order = idx->mod_scan;
    w.out = (int*)xrealloc(NULL, (size_t)n * sizeof(int));
    w.state = (unsigned char*)xrealloc(NULL, (size_t)n);
    w.stack = (int*)xrealloc(NULL, (size_t)n * sizeof(int));
    memset(w.state, 0, (size_t)n);
    for (i = 0; i < n; i++) {
        order_visit(&w, idx->mod_scan[i]);
    }
    memcpy(idx->mod_scan, w.out, (size_t)n * sizeof(int));
    free(w.out);
    free(w.state);
    free(w.stack);
}

typedef struct DropCtx {
    PortModIndex* idx;
    int pos;
    const char* req;
} DropCtx;

static void note_dropped_edit(void* user, const char* where, uint64_t arenas)
{
    DropCtx* c = (DropCtx*)user;
    char list[200];

    arena_list(arenas, list, sizeof(list));
    add_note(c->idx, c->pos, 2, "%s: names arena %s, which \"%s\" defines: not loaded (the mod requires \"%s\", which is disabled)", where, list, c->req,
             c->req);
}

static void data_conflict(void* user, const char* line)
{
    add_conflict((PortModIndex*)user, "%s", line);
}

static IdxArchive* find_archive(PortModIndex* idx, const char* key)
{
    int i;

    for (i = 0; i < idx->n_arch; i++) {
        if (strcmp(idx->arch[i].key, key) == 0) {
            return &idx->arch[i];
        }
    }
    return NULL;
}

/*
 * A new monster's own model or picture (mods stage 3) as a file of its own at the path port_monsters_file_path gives
 * ("Model/NEWMON/<id / 100>/<id>.dat", "Texture/NEWMON/<id / 100>/<id>.tpl"; docs/monster-limit.md 5.1, 5.2): no record of
 * Model/MONSTER.MRG or Texture/PICTURE.MRG past the retail ones. The paths are distinct by construction (one id each), so only the files
 * the mods put there themselves (the first `n_before` whole files) are looked at for a clash.
 */
static void add_monster_file(PortModIndex* idx, int n_before, int id, int picture, const char* host, uint64_t size, int mod, const char* key)
{
    char game_path[48], wkey[160];
    IdxWhole* w;
    int k;

    if (host == NULL || !port_monsters_file_path(id, picture, game_path, sizeof(game_path)) || port_path_key(game_path, wkey, sizeof(wkey)) == 0) {
        return;
    }
    for (k = 0; k < n_before; k++) {
        if (strcmp(idx->whole[k].key, wkey) == 0) {
            add_conflict(idx, "%s: new_monster.%s of \"%s\" replaces the file \"%s\" put there", game_path, key, idx->mod_name[mod],
                         idx->mod_name[idx->whole[k].mod]);
            idx->whole[k].key[0] = '\0'; /* never matched again; the overlay takes the later entry of a path */
        }
    }
    GROW(idx->whole, idx->n_whole, idx->cap_whole);
    w = &idx->whole[idx->n_whole++];
    w->mem = NULL;
    copy_str(w->key, sizeof(w->key), wkey);
    w->rel = xstrdup(game_path);
    w->host = xstrdup(host);
    w->size = size;
    w->mod = mod;
    idx->win[mod]++;
}

/*
 * A new mission's script (docs/new-missions.md) as a whole file at the disc path the game's hub and map scene ask for
 * (port_mission_new_script_path: "newmission/y23.lsc" and so on). The disc has no file there, so nothing of the disc is replaced.
 */
static void add_mission_script(PortModIndex* idx, const char* game_path, const char* host, uint64_t size, int mod)
{
    char key[160];
    IdxWhole* w = NULL;
    int k;

    if (host == NULL || port_path_key(game_path, key, sizeof(key)) == 0) {
        return;
    }
    for (k = 0; k < idx->n_whole; k++) {
        if (strcmp(idx->whole[k].key, key) == 0) {
            w = &idx->whole[k];
            break;
        }
    }
    if (w != NULL) {
        add_conflict(idx, "%s: the new mission of \"%s\" replaces the file \"%s\" put there", game_path, idx->mod_name[mod], idx->mod_name[w->mod]);
        idx->win[w->mod]--;
        free(w->rel);
        free(w->host);
        free(w->mem);
    } else {
        GROW(idx->whole, idx->n_whole, idx->cap_whole);
        w = &idx->whole[idx->n_whole++];
    }
    w->mem = NULL;
    copy_str(w->key, sizeof(w->key), key);
    w->rel = xstrdup(game_path);
    w->host = xstrdup(host);
    w->size = size;
    w->mod = mod;
}

/* A mission script of a mod (a new mission's, or a whole-file y01.lsc ... j11.lsc) with the mod's own text ids renumbered
 * (docs/new-missions.md, "Text renumbering"): read into memory when an id changes, else served from its file as before. */
static int is_mission_script_name(const char* rel)
{
    const char* b = strrchr(rel, '/');

    b = b != NULL ? b + 1 : rel;
    return strlen(b) == 7 && strchr("ysjYSJ", b[0]) != NULL && isdigit((unsigned char)b[1]) && isdigit((unsigned char)b[2]) && ieq(b + 3, ".lsc");
}

static void renumber_script_text(PortModIndex* idx, IdxWhole* w)
{
    uint8_t* buf;
    SDL_IOStream* io;
    int changed;

    if (w->size != PORT_LSC_SIZE || w->mem != NULL) {
        return;
    }
    buf = (uint8_t*)xrealloc(NULL, PORT_LSC_SIZE);
    io = SDL_IOFromFile(w->host, "rb");
    if (io == NULL || SDL_ReadIO(io, buf, PORT_LSC_SIZE) != PORT_LSC_SIZE) {
        if (io != NULL) {
            SDL_CloseIO(io);
        }
        free(buf);
        return; /* opened later as a plain file; its open reports the error */
    }
    SDL_CloseIO(io);
    changed = port_dataset_rewrite_script(idx->data, w->mod, buf, PORT_LSC_SIZE);
    if (changed == 0) {
        free(buf);
        return;
    }
    w->mem = buf;
    if (trace_on()) {
        printf("[mods] %s of \"%s\": %d text id(s) renumbered\n", w->rel, idx->mod_name[w->mod], changed);
    }
}

static void note_monster_plan(void* user, const char* line)
{
    add_conflict((PortModIndex*)user, "%s", line);
}

/*
 * The scenery pieces of a new stage (port_stages.h) or a new arena (port_arenas.h) as records of its scene archive (Model/LOCALnn.MRG,
 * Model/BATTLEnn.MRG) at the offsets of its plan (the offset table it gets when the set is installed): a mod's own file, or
 * "disc:<path>" with the piece's place in a disc archive (a reference, read from the disc when the game reads the record). They go on
 * top of a record a mod put there (a conflict line says so).
 */
static void add_scene_records(PortModIndex* idx, const char* game_path, const char* what, const PortStagePiece* piece, const int* piece_mod,
                              const uint32_t* offsets)
{
    char akey[160];
    const PortArchiveLayout* layout;
    IdxArchive* a;
    int i, k;

    layout = port_layout_find(game_path);
    if (layout == NULL || port_path_key(game_path, akey, sizeof(akey)) == 0) {
        return;
    }
    a = find_archive(idx, akey);
    if (a == NULL) {
        GROW(idx->arch, idx->n_arch, idx->cap_arch);
        a = &idx->arch[idx->n_arch++];
        memset(a, 0, sizeof(*a));
        copy_str(a->key, sizeof(a->key), akey);
        a->layout = layout;
    }
    for (k = 0; k < a->n; k++) { /* records a mod put there by file: the scene's own layout replaces the disc's */
        add_conflict(idx, "%s record %u (\"%s\"): %s gives it its own scenery, so this record is not used", layout->path, a->recs[k].index,
                     idx->mod_name[a->recs[k].mod], what);
        idx->win[a->recs[k].mod]--;
        free(a->recs[k].host);
    }
    a->n = 0;
    for (i = 0; i < PORT_STAGE_PIECES; i++) {
        const PortStagePiece* pc = &piece[i];
        IdxRecord* r;
        char host[64];

        if (pc->kind == PORT_PIECE_NONE) {
            continue;
        }
        GROW(a->recs, a->n, a->cap);
        r = &a->recs[a->n++];
        memset(r, 0, sizeof(*r));
        r->index = (uint32_t)i;
        r->start = offsets[i];
        r->room = offsets[i + 1] - offsets[i];
        r->size = pc->size;
        if (pc->kind == PORT_PIECE_DISC) {
            snprintf(host, sizeof(host), "disc:%s", pc->disc_path);
            r->host = xstrdup(host);
            r->disc_off = pc->disc_off;
        } else {
            r->host = xstrdup(pc->host);
        }
        r->mod = piece_mod[i];
        idx->win[r->mod]++;
    }
}

static void add_stage_records(PortModIndex* idx, const PortNewStagePlan* p)
{
    char game_path[32], what[40];

    snprintf(game_path, sizeof(game_path), "Model/LOCAL%02d.MRG", p->id);
    snprintf(what, sizeof(what), "new_stage.%d", p->id);
    add_scene_records(idx, game_path, what, p->piece, p->piece_mod, p->offsets);
}

static IdxWhole* find_whole(PortModIndex* idx, const char* game_path)
{
    char key[160];
    int k;

    if (port_path_key(game_path, key, sizeof(key)) == 0) {
        return NULL;
    }
    for (k = idx->n_whole - 1; k >= 0; k--) { /* the later entry of a path is the one served */
        if (strcmp(idx->whole[k].key, key) == 0) {
            return &idx->whole[k];
        }
    }
    return NULL;
}

static IdxWhole* add_whole_mem(PortModIndex* idx, const char* game_path, const char* what, uint8_t* mem, uint64_t size, int mod)
{
    IdxWhole* w;

    GROW(idx->whole, idx->n_whole, idx->cap_whole);
    w = &idx->whole[idx->n_whole++];
    memset(w, 0, sizeof(*w));
    port_path_key(game_path, w->key, sizeof(w->key));
    w->rel = xstrdup(game_path);
    w->host = xstrdup(what);
    w->size = size;
    w->mem = mem;
    w->mod = mod;
    return w;
}

/*
 * A new stage started from a retail one (`vanilla`, docs/vanilla-ground.md) and a terrain patch: the stage's terrain, world file and
 * minimap served by reference to the retail stage's, unless a mod gives its own file. The terrain is the retail stage's (or the mod's own
 * file) with the patch on top, in memory; the world file the retail stage's bytes; the minimap a "disc:" record of Texture/MINIMAP.MRG
 * (the retail record), which no longer shows the terrain once cells are patched (a line says so).
 */
static void add_vanilla_files(PortModIndex* idx, const PortNewStagePlan* p)
{
    char path[48], what[96];
    IdxWhole* w;
    const uint8_t* base = NULL;
    uint8_t* own = NULL;
    uint8_t* mem;
    int written;

    if (p->vanilla < 0 && p->n_cells == 0 && p->n_heights == 0) {
        return;
    }
    snprintf(path, sizeof(path), "map%03d_map_%03d.dat", p->id, p->id);
    w = find_whole(idx, path);
    if (w != NULL) {
        size_t n = 0;

        if (w->mem != NULL && w->size == PORT_TERRAIN_SIZE) {
            base = w->mem;
        } else {
            own = (uint8_t*)SDL_LoadFile(w->host, &n);
            if (own != NULL && n == PORT_TERRAIN_SIZE) {
                base = own;
            }
        }
    } else if (p->vanilla >= 0) {
        base = port_stages_disc_terrain(p->vanilla);
    }
    if (base == NULL) {
        if (p->n_cells || p->n_heights) {
            add_note(idx, p->patch_mod, 2, "new_stage.%d: the terrain patch has no terrain to go on (no vanilla stage, no files/%s of the mod); it is not applied",
                     p->id, path);
        }
        SDL_free(own);
    } else {
        mem = (uint8_t*)xrealloc(NULL, PORT_TERRAIN_SIZE);
        memcpy(mem, base, PORT_TERRAIN_SIZE);
        SDL_free(own);
        written = port_stages_patch_terrain(mem, p);
        if (w != NULL) {
            free(w->mem);
            w->mem = mem; /* the mod's own terrain with the patch */
            w->size = PORT_TERRAIN_SIZE;
        } else {
            snprintf(what, sizeof(what), "(stage %d's terrain by reference%s)", p->vanilla, p->n_cells || p->n_heights ? ", patched" : "");
            add_whole_mem(idx, path, what, mem, PORT_TERRAIN_SIZE, p->mod_pos);
        }
        if (p->n_cells || p->n_heights) {
            printf("[mods] new_stage.%d (\"%s\"): terrain patch: %d cell rectangle(s) and %d height rectangle(s), %d cells and grid points written\n", p->id,
                   p->mod_name, p->n_cells, p->n_heights, written);
        }
    }
    if (p->vanilla < 0) {
        return;
    }
    snprintf(path, sizeof(path), "MAP%03dW.DAT", p->id);
    if (find_whole(idx, path) == NULL) {
        uint32_t n = 0;
        const uint8_t* wb = port_stages_disc_world(p->vanilla, &n);

        if (wb != NULL) {
            mem = (uint8_t*)xrealloc(NULL, n);
            memcpy(mem, wb, n);
            snprintf(what, sizeof(what), "(stage %d's world file by reference)", p->vanilla);
            add_whole_mem(idx, path, what, mem, n, p->mod_pos);
        }
    }
    {
        const char* mm = "Texture/MINIMAP.MRG";
        char akey[160];
        IdxArchive* a;
        const PortArchiveLayout* layout = port_layout_find(mm);
        int k, have = 0;

        if (layout == NULL || port_path_key(mm, akey, sizeof(akey)) == 0) {
            return;
        }
        a = find_archive(idx, akey);
        for (k = 0; a != NULL && k < a->n; k++) {
            have |= a->recs[k].index == (uint32_t)p->id;
        }
        if (have) {
            return; /* the mod's own minimap */
        }
        if (p->n_cells) {
            add_note(idx, p->patch_mod, 1,
                     "new_stage.%d: the minimap is stage %d's and does not show the %d changed cell rectangle(s); give the stage its own "
                     "(files/Texture/MINIMAP.MRG/%03d.tpl)",
                     p->id, p->vanilla, p->n_cells, p->id);
        }
        if (a == NULL) {
            GROW(idx->arch, idx->n_arch, idx->cap_arch);
            a = &idx->arch[idx->n_arch++];
            memset(a, 0, sizeof(*a));
            copy_str(a->key, sizeof(a->key), akey);
            a->layout = layout;
        }
        GROW(a->recs, a->n, a->cap);
        {
            IdxRecord* r = &a->recs[a->n++];
            char host[64];

            memset(r, 0, sizeof(*r));
            r->index = (uint32_t)p->id;
            r->start = (uint32_t)p->id * 0x1240u;
            r->room = 0x1240u;
            r->size = 0x1240u;
            snprintf(host, sizeof(host), "disc:%s", mm);
            r->host = xstrdup(host);
            r->disc_off = (uint32_t)p->vanilla * 0x1240u;
            r->mod = p->mod_pos;
            idx->win[r->mod]++;
        }
    }
}

static void add_arena_records(PortModIndex* idx, const PortNewArenaPlan* p)
{
    char game_path[32], what[40], key[160];
    int k;

    snprintf(game_path, sizeof(game_path), "Model/BATTLE%02d.MRG", p->id);
    snprintf(what, sizeof(what), "new_arena.%d", p->id);
    add_scene_records(idx, game_path, what, p->piece, p->piece_mod, p->offsets);
    if (p->id < PORT_ARENA_DISC_COUNT || port_path_key(game_path, key, sizeof(key)) == 0) {
        return; /* BATTLE00-19.MRG are on the disc (19 empty) */
    }
    for (k = 0; k < idx->n_whole; k++) {
        if (strcmp(idx->whole[k].key, key) == 0) {
            return; /* a mod put a whole file there: its records go on top of it */
        }
    }
    /* the disc has no Model/BATTLE20.MRG and up: a 32-byte file of zeros stands in for it, so that the game's read opens a file whose
     * length the records extend (model_scene_load_done takes a read under 0x20 bytes as failed) */
    GROW(idx->whole, idx->n_whole, idx->cap_whole);
    {
        IdxWhole* w = &idx->whole[idx->n_whole++];

        memset(w, 0, sizeof(*w));
        copy_str(w->key, sizeof(w->key), key);
        w->rel = xstrdup(game_path);
        w->host = xstrdup("(the new arena's archive)");
        w->size = 32;
        w->mem = (uint8_t*)xrealloc(NULL, 32);
        memset(w->mem, 0, 32);
        w->mod = p->mod_pos;
    }
}

/* ---- props (port_props.h, docs/props.md) ------------------------------------------------------------------------------- */

static void note_props(void* user, int pos, int level, const char* line)
{
    PortModIndex* idx = (PortModIndex*)user;

    if (pos < 0) {
        add_conflict(idx, "%s", line);
    } else {
        add_note(idx, pos, level, "%s", line);
    }
}

/* A disc piece of a retail place as a piece (empty when the disc's piece is). */
static void disc_piece(PortPropsPiece* pc, int battle, int id, int j)
{
    char ref[32], why[200];

    memset(pc, 0, sizeof(*pc));
    pc->mod = -1;
    snprintf(ref, sizeof(ref), "%s:%d:%d", battle ? "battle" : "local", id, j);
    if (port_stages_parse_ref(ref, pc->disc_path, sizeof(pc->disc_path), &pc->disc_off, &pc->size, why, sizeof(why))) {
        pc->kind = PORT_PIECE_DISC;
    }
}

static void plan_piece(PortPropsPiece* pc, const PortStagePiece* sp, int mod)
{
    memset(pc, 0, sizeof(*pc));
    pc->kind = sp->kind;
    pc->host = sp->host;
    memcpy(pc->disc_path, sp->disc_path, sizeof(pc->disc_path));
    pc->disc_off = sp->disc_off;
    pc->size = sp->size;
    pc->mod = mod;
}

/*
 * The props of the set: planned (each group's combined model built once), then each place laid out again with its groups in free
 * placements. The place's archive is then served whole from records: its pieces as references or files at the new offsets, the groups as
 * "props:<model id>" records that the loader builds when the game reads them.
 */
static void add_props_records(PortModIndex* idx)
{
    PortPropsPlan* p = port_props_plan(idx->data, note_props, idx);
    int i, j, k;

    port_dataset_set_props(idx->data, p);
    for (i = 0; i < port_props_place_count(p); i++) {
        PortPropsPiece base[PORT_STAGE_PIECES], out[PORT_STAGE_PIECES];
        uint32_t offsets[PORT_STAGE_PIECES + 1];
        char game_path[32], akey[160];
        int battle, id, like, found = 0, planned = 0, owner = -1;
        IdxArchive* a;
        const PortArchiveLayout* layout;

        port_props_place_at(p, i, &battle, &id);
        like = id;
        snprintf(game_path, sizeof(game_path), "Model/%s%02d.MRG", battle ? "BATTLE" : "LOCAL", id);
        if (battle && id >= PORT_ARENA_NEW_FIRST) {
            for (k = 0; k < port_dataset_arena_count(idx->data); k++) {
                const PortNewArenaPlan* ap = port_dataset_arena(idx->data, k);

                if (ap->id == id) {
                    for (j = 0; j < PORT_STAGE_PIECES; j++) {
                        plan_piece(&base[j], &ap->piece[j], ap->piece_mod[j]);
                    }
                    like = ap->like;
                    found = planned = 1;
                }
            }
        } else if (!battle && id >= PORT_STAGE_NEW_FIRST) {
            for (k = 0; k < port_dataset_stage_count(idx->data); k++) {
                const PortNewStagePlan* sp = port_dataset_stage(idx->data, k);

                if (sp->id == id) {
                    for (j = 0; j < PORT_STAGE_PIECES; j++) {
                        plan_piece(&base[j], &sp->piece[j], sp->piece_mod[j]);
                    }
                    found = planned = 1;
                }
            }
        }
        if (!found && ((battle && id < PORT_ARENA_NEW_FIRST) || (!battle && id <= PORT_STAGE_DONOR_LAST))) {
            for (j = 0; j < PORT_STAGE_PIECES; j++) {
                disc_piece(&base[j], battle, id, j);
            }
            found = 1;
        }
        if (!found) {
            add_conflict(idx, "props.%s.%d: no installed mod defines %s %d ([new_%s.%d]); its props are left out", battle ? "arena" : "stage", id,
                         battle ? "arena" : "stage", id, battle ? "arena" : "stage", id);
            continue;
        }
        layout = port_layout_find(game_path);
        if (layout == NULL || port_path_key(game_path, akey, sizeof(akey)) == 0) {
            continue;
        }
        a = find_archive(idx, akey);
        if (a != NULL && !planned) {
            /* a retail place: the records mods put into its archive by file are its pieces */
            for (k = 0; k < a->n; k++) {
                const IdxRecord* r = &a->recs[k];

                if (r->index < PORT_STAGE_PIECES) {
                    PortPropsPiece* pc = &base[r->index];

                    memset(pc, 0, sizeof(*pc));
                    pc->kind = strncmp(r->host, "disc:", 5) == 0 ? PORT_PIECE_DISC : PORT_PIECE_FILE;
                    if (pc->kind == PORT_PIECE_DISC) {
                        snprintf(pc->disc_path, sizeof(pc->disc_path), "%s", r->host + 5);
                        pc->disc_off = r->disc_off;
                    } else {
                        pc->host = r->host;
                    }
                    pc->size = (uint32_t)r->size;
                    pc->mod = r->mod;
                }
            }
        }
        if (!port_props_layout(p, i, like, base, out, offsets, note_props, idx)) {
            continue;
        }
        if (a == NULL) {
            GROW(idx->arch, idx->n_arch, idx->cap_arch);
            a = &idx->arch[idx->n_arch++];
            memset(a, 0, sizeof(*a));
            copy_str(a->key, sizeof(a->key), akey);
            a->layout = layout;
        }
        /* the old records become pieces of the new layout (their host strings are copied before they are freed) */
        {
            IdxRecord* old = a->recs;
            int n_old = a->n;
            IdxRecord* recs = NULL;
            int n = 0, cap = 0;

            for (j = 0; j < PORT_STAGE_PIECES; j++) {
                const PortPropsPiece* pc = &out[j];
                IdxRecord* r;
                char host[64];

                if (pc->kind == PORT_PIECE_NONE) {
                    continue;
                }
                GROW(recs, n, cap);
                r = &recs[n++];
                memset(r, 0, sizeof(*r));
                r->index = (uint32_t)j;
                r->start = offsets[j];
                r->room = offsets[j + 1] - offsets[j];
                r->size = pc->size;
                if (pc->kind == PORT_PIECE_PROPS) {
                    snprintf(host, sizeof(host), "props:%d", pc->model_id);
                    r->host = xstrdup(host);
                    owner = owner < 0 ? pc->mod : owner;
                    idx->win[pc->mod]++;
                } else if (pc->kind == PORT_PIECE_DISC) {
                    snprintf(host, sizeof(host), "disc:%s", pc->disc_path);
                    r->host = xstrdup(host);
                    r->disc_off = pc->disc_off;
                } else {
                    r->host = xstrdup(pc->host);
                }
                r->mod = pc->mod;
            }
            for (j = 0; j < n; j++) {
                if (recs[j].mod < 0) {
                    recs[j].mod = owner; /* a disc piece moved by the layout: listed under the props' mod */
                }
            }
            for (k = 0; k < n_old; k++) {
                free(old[k].host);
            }
            free(old);
            a->recs = recs;
            a->n = n;
            a->cap = cap;
        }
    }
}

/*
 * A new stage is played, so its terrain is held to the strict rule of port_arena_check.h: the file a mod gives it (already refused at the
 * scan where it differs from the disc's and is unusable), or the disc's own (stage 25's debug grid holds ids up to 235). A grid that still
 * has unusable ids gets a line among the conflicts: the stage needs a terrain of its own.
 */
static void check_stage_terrain(PortModIndex* idx, const PortNewStagePlan* p)
{
    char key[40], why[400];
    const uint8_t* ids = NULL;
    uint8_t* bytes = NULL;
    const char* from = "the disc's";
    int k, x = 0, z = 0, id = 0, bad;

    snprintf(key, sizeof(key), "map%03d_map_%03d.dat", p->id, p->id);
    for (k = 0; k < idx->n_whole; k++) {
        if (strcmp(idx->whole[k].key, key) == 0) {
            size_t n = 0;

            if (idx->whole[k].mem != NULL) { /* a terrain served from memory (a retail stage's by reference, a patched one) */
                n = (size_t)idx->whole[k].size;
                bytes = (uint8_t*)SDL_malloc(n ? n : 1);
                if (bytes != NULL) {
                    memcpy(bytes, idx->whole[k].mem, n);
                }
            } else {
                bytes = (uint8_t*)SDL_LoadFile(idx->whole[k].host, &n);
            }
            if (bytes == NULL || n != PORT_TERRAIN_SIZE) {
                SDL_free(bytes);
                return;
            }
            ids = bytes + PORT_TERRAIN_IDS_OFF;
            from = idx->mod_name[idx->whole[k].mod];
            break;
        }
    }
    if (ids == NULL) {
        ids = port_arena_disc_terrain(p->id);
    }
    if (ids != NULL) {
        bad = port_arena_check_terrain(ids, NULL, &x, &z, &id, why, sizeof(why));
        if (bad > 0) {
            add_conflict(idx,
                         "new_stage.%d (\"%s\"): %d cell%s of the terrain %s (%s) hold%s an id no battle can use, the first id %d at column %d, row %d: "
                         "%s; give the stage a terrain of its own (files/%s)",
                         p->id, p->mod_name, bad, bad == 1 ? "" : "s", key, from, bad == 1 ? "s" : "", id, x, z, why, key);
        }
    }
    SDL_free(bytes);
}

/* ---- enemy routes: what the plan needs to know of the set (port_enemy_routes.h) ---- */

typedef struct RouteEnv {
    PortModIndex* idx;
    uint8_t* grid[64];   /* terrain files read from mods, by stage (freed after the plan) */
    int grid_tried[64];
} RouteEnv;

static void route_note(void* user, int mod_pos, int level, const char* text)
{
    RouteEnv* r = (RouteEnv*)user;

    add_note(r->idx, mod_pos, level, "%s", text);
}

static const uint8_t* route_terrain(void* user, int stage)
{
    RouteEnv* r = (RouteEnv*)user;
    char key[40];
    int k;

    if (stage < 0 || stage >= 64) {
        return NULL;
    }
    if (!r->grid_tried[stage]) {
        r->grid_tried[stage] = 1;
        snprintf(key, sizeof(key), "map%03d_map_%03d.dat", stage, stage);
        for (k = 0; k < r->idx->n_whole; k++) {
            if (strcmp(r->idx->whole[k].key, key) == 0) {
                size_t n = 0;
                uint8_t* bytes = NULL;

                if (r->idx->whole[k].mem != NULL) { /* served from memory (docs/vanilla-ground.md) */
                    n = (size_t)r->idx->whole[k].size;
                    bytes = (uint8_t*)SDL_malloc(n ? n : 1);
                    if (bytes != NULL) {
                        memcpy(bytes, r->idx->whole[k].mem, n);
                    }
                } else {
                    bytes = (uint8_t*)SDL_LoadFile(r->idx->whole[k].host, &n);
                }

                if (bytes != NULL && n == PORT_TERRAIN_SIZE) {
                    r->grid[stage] = bytes;
                } else {
                    SDL_free(bytes);
                }
                break;
            }
        }
    }
    if (r->grid[stage] != NULL) {
        return r->grid[stage] + PORT_TERRAIN_IDS_OFF;
    }
    return port_arena_disc_terrain(stage);
}

/* A mission's table member after the set's edits, else the disc's (retail missions) or a new mission's blank (stage 0, no enemy). */
static int route_mission_value(const PortModIndex* idx, int story, int mission, const char* member, int field)
{
    char key[80];
    int64_t v;
    const MissionDef* disc = (const MissionDef*)port_doldata_table(PDT_MISSION);
    int s, first = 0;

    snprintf(key, sizeof(key), "mission.%d.%d.%s", story, mission, member);
    if (port_dataset_find_int(idx->data, key, &v)) {
        return (int)v;
    }
    if (mission >= port_missions_retail_count(story) || disc == NULL) {
        return field < 0 ? 0 : 0xFF;
    }
    for (s = 0; s < story; s++) {
        first += port_missions_retail_count(s);
    }
    return field < 0 ? disc[first + mission].stage : disc[first + mission].enemy[field].marshal;
}

static int route_stage(void* user, int story, int mission)
{
    return route_mission_value(((RouteEnv*)user)->idx, story, mission, "stage", -1);
}

static int route_marshal(void* user, int story, int mission, int unit)
{
    char member[32];

    snprintf(member, sizeof(member), "enemy.%d.marshal", unit);
    return route_mission_value(((RouteEnv*)user)->idx, story, mission, member, unit);
}

static void plan_routes(PortModIndex* idx, const int* new_missions)
{
    RouteEnv* r = (RouteEnv*)xrealloc(NULL, sizeof(*r));
    PortRoutePlanEnv env;
    int s, k;

    memset(r, 0, sizeof(*r));
    memset(&env, 0, sizeof(env));
    r->idx = idx;
    env.user = r;
    env.note = route_note;
    env.terrain = route_terrain;
    env.mission_stage = route_stage;
    env.enemy_marshal = route_marshal;
    for (s = 0; s < PORT_STORIES && s < 3; s++) {
        env.new_missions[s] = new_missions[s];
        for (k = 0; k < new_missions[s] && k < 16; k++) {
            env.new_keys[s][k] = port_dataset_mission_key(idx->data, s, k);
        }
    }
    idx->routes = port_routes_plan(idx->data, &env);
    for (k = 0; k < 64; k++) {
        SDL_free(r->grid[k]);
    }
    free(r);
}

static int rec_cmp(const void* a, const void* b)
{
    const IdxRecord* x = (const IdxRecord*)a;
    const IdxRecord* y = (const IdxRecord*)b;

    return x->start < y->start ? -1 : x->start > y->start;
}

PortModIndex* port_mods_resolve(const PortModScan* scan, const char* order, const char* disabled, int enabled)
{
    PortModIndex* idx = (PortModIndex*)xrealloc(NULL, sizeof(*idx));
    NameList* ord = (NameList*)xrealloc(NULL, sizeof(*ord));
    NameList* dis = (NameList*)xrealloc(NULL, sizeof(*dis));
    unsigned char taken[MAX_MODS] = { 0 };
    uint64_t* drop;
    int new_missions[PORT_STORIES] = { 0 };
    int pos = 0;
    int i, j, k;

    memset(idx, 0, sizeof(*idx));
    idx->enabled = enabled != 0;
    idx->scan_serial = scan != NULL ? scan->serial : 0;
    idx->n_mods = scan != NULL ? scan->n_mods : 0;
    idx->mod_name = xrealloc(NULL, (size_t)(idx->n_mods + 1) * sizeof(*idx->mod_name));
    idx->mod_live = xrealloc(NULL, (size_t)(idx->n_mods + 1) * sizeof(*idx->mod_live));
    idx->mod_enabled = xrealloc(NULL, (size_t)(idx->n_mods + 1));
    idx->mod_scan = xrealloc(NULL, (size_t)(idx->n_mods + 1) * sizeof(int));
    idx->win = xrealloc(NULL, (size_t)(idx->n_mods + 1) * sizeof(int));
    memset(idx->win, 0, (size_t)(idx->n_mods + 1) * sizeof(int));
    split_names(order, ord);
    split_names(disabled, dis);

    /* load order: the names of `order` that exist, then the others alphabetically (the scan is sorted) */
    for (i = 0; i < ord->n; i++) {
        for (j = 0; j < idx->n_mods; j++) {
            if (!taken[j] && ieq(scan->mods[j].name, ord->name[i])) {
                taken[j] = 1;
                idx->mod_scan[pos++] = j;
                break;
            }
        }
    }
    for (j = 0; j < idx->n_mods; j++) {
        if (!taken[j]) {
            idx->mod_scan[pos++] = j;
        }
    }
    order_by_requires(scan, idx); /* every mod after the mods it requires */
    for (i = 0; i < idx->n_mods; i++) {
        const PortMod* m = &scan->mods[idx->mod_scan[i]];

        copy_str(idx->mod_name[i], NAME_MAX_LEN, m->name);
        memset(&idx->mod_live[i], 0, sizeof(idx->mod_live[i]));
        copy_str(idx->mod_live[i].name, sizeof(idx->mod_live[i].name), m->name);
        copy_str(idx->mod_live[i].title, sizeof(idx->mod_live[i].title), m->title);
        copy_str(idx->mod_live[i].version, sizeof(idx->mod_live[i].version), m->version);
        copy_str(idx->mod_live[i].path, sizeof(idx->mod_live[i].path), m->path);
        idx->mod_enabled[i] = (unsigned char)(enabled && !list_has(dis, m->name));
        idx->refused += m->refused;
    }
    free(ord);
    free(dis);
    /* a required mod that is disabled: the entries that name its arenas are left out (each with a line on the mod) */
    drop = (uint64_t*)xrealloc(NULL, (size_t)(idx->n_mods + 1) * sizeof(uint64_t));
    memset(drop, 0, (size_t)(idx->n_mods + 1) * sizeof(uint64_t));
    for (i = 0; i < idx->n_mods; i++) {
        const PortMod* m = &scan->mods[idx->mod_scan[i]];
        int r, a, p;

        if (!idx->mod_enabled[i]) {
            continue;
        }
        for (k = 0; k < m->n_requires; k++) {
            uint64_t arenas = 0;
            int n_drop = 0;
            DropCtx dc;

            if ((r = m->req_scan[k]) < 0) {
                continue; /* not installed: the scan refused what names its arenas */
            }
            for (p = 0; p < idx->n_mods && idx->mod_scan[p] != r; p++) {
            }
            if (p < idx->n_mods && idx->mod_enabled[p]) {
                if (p > i) {
                    add_note(idx, i, 0, "loads before \"%s\", which it requires: a cycle of requires lines (see the conflicts)", m->requires[k]);
                }
                continue;
            }
            for (a = PORT_ARENA_NEW_FIRST; a < PORT_ARENA_IDS; a++) {
                if (m->borrowed[a] == k + 1) {
                    arenas |= (uint64_t)1 << a;
                }
            }
            for (j = 0; j < m->n_entries; j++) {
                n_drop += (m->entries[j].arena_borrow & arenas) != 0;
            }
            dc.idx = idx;
            dc.pos = i;
            dc.req = m->requires[k];
            n_drop += port_moddata_borrowing(m->data, arenas, NULL, NULL);
            add_note(idx, i, 1, "requires \"%s\", which is disabled: %d entr%s that name its arenas %s not loaded", m->requires[k], n_drop,
                     n_drop == 1 ? "y" : "ies", n_drop == 1 ? "is" : "are");
            for (j = 0; j < m->n_entries; j++) {
                if (m->entries[j].arena_borrow & arenas) {
                    char list[200];

                    arena_list(m->entries[j].arena_borrow & arenas, list, sizeof(list));
                    add_note(idx, i, 2, "files/%s: names arena %s, which \"%s\" defines: not loaded (the mod requires \"%s\", which is disabled)",
                             m->entries[j].rel, list, m->requires[k], m->requires[k]);
                }
            }
            port_moddata_borrowing(m->data, arenas, note_dropped_edit, &dc);
            idx->refused += n_drop;
            drop[i] |= arenas;
        }
    }

    for (i = 0; i < idx->n_mods; i++) {
        const PortMod* m = &scan->mods[idx->mod_scan[i]];

        if (!idx->mod_enabled[i]) {
            continue;
        }
        for (j = 0; j < m->n_entries; j++) {
            const ModEntry* e = &m->entries[j];

            if ((e->arena_borrow & drop[i]) != 0) {
                continue; /* it names an arena of a required mod that is disabled */
            }
            if (e->layout == NULL) {
                /* a whole file: replaces what an earlier mod gave, and the records an earlier mod put into it */
                IdxWhole* w = NULL;
                IdxArchive* a;

                for (k = 0; k < idx->n_whole; k++) {
                    if (strcmp(idx->whole[k].key, e->key) == 0) {
                        w = &idx->whole[k];
                        break;
                    }
                }
                if (w != NULL) {
                    if (w->mod == i) {
                        add_conflict(idx, "%s: \"%s\" has two files of that name; the last in alphabetical order is used", e->rel,
                                     idx->mod_name[i]);
                    } else {
                        add_conflict(idx, "%s: \"%s\" replaces \"%s\"", e->rel, idx->mod_name[i], idx->mod_name[w->mod]);
                    }
                    idx->win[w->mod]--;
                    free(w->rel);
                    free(w->host);
                    free(w->mem);
                } else {
                    GROW(idx->whole, idx->n_whole, idx->cap_whole);
                    w = &idx->whole[idx->n_whole++];
                }
                w->mem = NULL;
                copy_str(w->key, sizeof(w->key), e->key);
                w->rel = xstrdup(e->rel);
                w->host = xstrdup(e->host);
                w->size = e->size;
                w->mod = i;
                idx->win[i]++;
                a = find_archive(idx, e->key);
                if (a != NULL && a->n > 0) {
                    add_conflict(idx, "%s: \"%s\" replaces the whole file, so %d record(s) of earlier mods in it are not used", e->rel,
                                 idx->mod_name[i], a->n);
                    for (k = 0; k < a->n; k++) {
                        idx->win[a->recs[k].mod]--;
                        free(a->recs[k].host);
                    }
                    a->n = 0;
                }
            } else {
                IdxArchive* a = find_archive(idx, e->key);
                IdxRecord* r = NULL;

                if (a == NULL) {
                    GROW(idx->arch, idx->n_arch, idx->cap_arch);
                    a = &idx->arch[idx->n_arch++];
                    memset(a, 0, sizeof(*a));
                    copy_str(a->key, sizeof(a->key), e->key);
                    a->layout = e->layout;
                }
                for (k = 0; k < a->n; k++) {
                    if (a->recs[k].index == e->index) {
                        r = &a->recs[k];
                        break;
                    }
                }
                if (r != NULL && r->mod == i) {
                    add_conflict(idx, "%s record %u: \"%s\" has more than one file for it; the last in alphabetical order is used",
                                 e->layout->path, e->index, idx->mod_name[i]);
                    idx->win[r->mod]--;
                    free(r->host);
                } else if (r != NULL) {
                    add_conflict(idx, "%s record %u: \"%s\" replaces \"%s\"", e->layout->path, e->index, idx->mod_name[i],
                                 idx->mod_name[r->mod]);
                    idx->win[r->mod]--;
                    free(r->host);
                } else {
                    GROW(a->recs, a->n, a->cap);
                    r = &a->recs[a->n++];
                }
                r->index = e->index;
                r->start = e->start;
                r->room = e->room;
                r->size = e->size;
                r->host = xstrdup(e->host);
                r->mod = i;
                idx->win[i]++;
            }
        }
    }
    /* data edits (stage 2): merged in load order, a later mod replaces an earlier one's edit of the same member or message */
    idx->data = port_dataset_new();
    for (i = 0; i < idx->n_mods; i++) {
        const PortMod* m = &scan->mods[idx->mod_scan[i]];

        if (idx->mod_enabled[i] && m->data != NULL) {
            port_dataset_add_mod_ex(idx->data, m->data, idx->mod_name[i], i, drop[i], data_conflict, idx);
        }
    }
    free(drop);
    for (i = 0; i < idx->n_mods; i++) {
        idx->win[i] += port_dataset_wins(idx->data, i);
    }
    /* new monsters (stage 3): their ids, and their own model and picture files as files of their own */
    port_dataset_plan_monsters(idx->data, note_monster_plan, idx);
    k = idx->n_whole;
    for (i = 0; i < port_dataset_monster_count(idx->data); i++) {
        const PortNewMonPlan* p = port_dataset_monster(idx->data, i);

        if (p->model != NULL) {
            add_monster_file(idx, k, p->id, 0, p->model, p->model_size, p->mod_pos, p->key);
        }
        if (p->picture != NULL) {
            add_monster_file(idx, k, p->id, 1, p->picture, p->picture_size, p->mod_pos, p->key);
        }
    }
    /* new missions: their scripts as files at the paths the game's hub and map scene ask for (port_missions.h) */
    for (i = 0; i < PORT_STORIES; i++) {
        int n = port_dataset_plan_missions(idx->data, i, note_monster_plan, idx);

        new_missions[i] = n;
        for (j = 0; j < n; j++) {
            const char* host = NULL;
            uint64_t size = 0;
            int mod_pos = 0;
            char path[40];

            if (port_dataset_mission_script(idx->data, i, j, &host, &size, &mod_pos)) {
                port_mission_new_script_path(i, port_missions_retail_count(i) + j, path, sizeof(path));
                add_mission_script(idx, path, host, size, mod_pos);
            }
        }
    }
    /* the mods' own text ids in their mission scripts (new missions and whole-file y01.lsc ...), now that every mod has its block */
    for (i = 0; i < idx->n_whole; i++) {
        if (is_mission_script_name(idx->whole[i].rel)) {
            renumber_script_text(idx, &idx->whole[i]);
        }
    }
    /* new stages (port_stages.h): their scenery pieces as records of their Model/LOCALnn.MRG */
    port_dataset_plan_stages(idx->data, note_monster_plan, idx);
    {
        /* a new stage's terrain is judged by the arenas the set's mods make usable (arena 19 repaired, new arenas), not by the table
         * of the set installed before */
        PortArenaView disc;
        const PortArenaView* v = port_dataset_arena_view(idx->data);

        if (v == NULL) {
            port_arena_view_disc(&disc);
            v = &disc;
        }
        port_arena_view_begin(v);
        for (i = 0; i < port_dataset_stage_count(idx->data); i++) {
            add_stage_records(idx, port_dataset_stage(idx->data, i));
            add_vanilla_files(idx, port_dataset_stage(idx->data, i)); /* `vanilla` and terrain patches (docs/vanilla-ground.md) */
            check_stage_terrain(idx, port_dataset_stage(idx->data, i));
        }
        port_arena_view_end();
    }
    /* new arenas (port_arenas.h): their scenery pieces as records of their Model/BATTLEnn.MRG */
    port_dataset_plan_arenas(idx->data, note_monster_plan, idx);
    for (i = 0; i < port_dataset_arena_count(idx->data); i++) {
        add_arena_records(idx, port_dataset_arena(idx->data, i));
    }
    /* props (port_props.h): every place with groups laid out again, after the new places' own records */
    add_props_records(idx);
    /* enemy routes (port_enemy_routes.h): checked against the missions, units and terrain the set will play */
    plan_routes(idx, new_missions);
    /* drop archives that ended with no record, sort the others, find the length they need */
    for (i = 0, k = 0; i < idx->n_arch; i++) {
        IdxArchive* a = &idx->arch[i];

        if (a->n == 0) {
            free(a->recs);
            continue;
        }
        qsort(a->recs, (size_t)a->n, sizeof(IdxRecord), rec_cmp);
        a->virt_len = 0;
        for (j = 0; j < a->n; j++) {
            uint32_t end = a->recs[j].start + a->recs[j].room;

            if (end > a->virt_len) {
                a->virt_len = end;
            }
        }
        if (k != i) {
            idx->arch[k] = *a;
        }
        k++;
    }
    idx->n_arch = k;
    return idx;
}

void port_mods_index_free(PortModIndex* idx)
{
    int i, j;

    if (idx == NULL || idx->installed) {
        return; /* an installed index may still be used by an open overlay file: it is kept */
    }
    for (i = 0; i < idx->n_whole; i++) {
        free(idx->whole[i].rel);
        free(idx->whole[i].host);
        free(idx->whole[i].mem);
    }
    for (i = 0; i < idx->n_arch; i++) {
        for (j = 0; j < idx->arch[i].n; j++) {
            free(idx->arch[i].recs[j].host);
        }
        free(idx->arch[i].recs);
    }
    for (i = 0; i < idx->n_conflicts; i++) {
        free(idx->conflicts[i]);
    }
    free(idx->conflicts);
    free(idx->notes);
    port_dataset_free(idx->data);
    port_routes_plan_free(idx->routes);
    free(idx->whole);
    free(idx->arch);
    free(idx->mod_name);
    free(idx->mod_live);
    free(idx->mod_enabled);
    free(idx->mod_scan);
    free(idx->win);
    free(idx);
}

void port_mods_index_info(const PortModIndex* idx, PortModIndexInfo* out)
{
    int i, active = 0, records = 0;

    memset(out, 0, sizeof(*out));
    if (idx == NULL) {
        return;
    }
    for (i = 0; i < idx->n_mods; i++) {
        active += idx->mod_enabled[i] ? 1 : 0;
    }
    for (i = 0; i < idx->n_arch; i++) {
        records += idx->arch[i].n;
    }
    port_dataset_counts(idx->data, &out->data_edits, &out->text_edits);
    out->mods = idx->n_mods;
    out->active_mods = active;
    out->whole_files = idx->n_whole;
    out->records = records;
    out->conflicts = idx->n_conflicts;
    out->refused = idx->refused;
}

int port_mods_index_enabled_list(const PortModIndex* idx, PortModLive* out, int max)
{
    int i, n = 0;

    for (i = 0; idx != NULL && idx->enabled && i < idx->n_mods; i++) {
        if (idx->mod_enabled[i]) {
            if (out != NULL && n < max) {
                out[n] = idx->mod_live[i];
            }
            n++;
        }
    }
    return n;
}

int port_mods_index_position(const PortModIndex* idx, const char* name)
{
    int i;

    for (i = 0; idx != NULL && i < idx->n_mods; i++) {
        if (ieq(idx->mod_name[i], name)) {
            return i;
        }
    }
    return -1;
}

int port_mods_index_note_count(const PortModIndex* idx, int position)
{
    int i, n = 0;

    for (i = 0; idx != NULL && i < idx->n_notes; i++) {
        n += idx->notes[i].pos == position;
    }
    return n;
}

int port_mods_index_note(const PortModIndex* idx, int position, int note, int* level, char* out, size_t size)
{
    int i;

    for (i = 0; idx != NULL && i < idx->n_notes; i++) {
        if (idx->notes[i].pos == position && note-- == 0) {
            if (level != NULL) {
                *level = idx->notes[i].level;
            }
            snprintf(out, size, "%s", idx->notes[i].text);
            return 1;
        }
    }
    return 0;
}

int port_mods_index_conflict(const PortModIndex* idx, int i, char* out, size_t size)
{
    if (idx == NULL || i < 0 || i >= idx->n_conflicts) {
        return 0;
    }
    snprintf(out, size, "%s", idx->conflicts[i]);
    return 1;
}

/* ---- the live set -------------------------------------------------------------------------------------------------- */

static PortModIndex* g_live;
static PortModIndex* g_retired[64];

int port_mods_live_list(PortModLive* out, int max)
{
    return port_mods_index_enabled_list(g_live, out, max);
}
static int g_retired_count;
static int g_callbacks_set;
static int g_overlay_has_files;

int port_mods_active(void)
{
    return g_live != NULL && (g_live->n_whole > 0 || g_live->n_arch > 0);
}

int64_t port_mods_live_whole_size(const char* game_path)
{
    char key[160];
    int i;

    if (g_live == NULL || port_path_key(game_path, key, sizeof(key)) == 0) {
        return -1;
    }
    for (i = 0; i < g_live->n_whole; i++) {
        if (strcmp(g_live->whole[i].key, key) == 0) {
            return (int64_t)g_live->whole[i].size;
        }
    }
    return -1;
}

int64_t port_mods_live_whole_read(const char* game_path, void* buf, size_t max)
{
    char key[160];
    int i;

    if (g_live == NULL || port_path_key(game_path, key, sizeof(key)) == 0) {
        return -1;
    }
    for (i = g_live->n_whole - 1; i >= 0; i--) { /* the later entry of a path wins, as in the overlay */
        const IdxWhole* w = &g_live->whole[i];

        if (strcmp(w->key, key) == 0) {
            size_t n = (size_t)w->size < max ? (size_t)w->size : max;
            SDL_IOStream* io;

            if (w->mem != NULL) {
                memcpy(buf, w->mem, n);
                return (int64_t)n;
            }
            io = SDL_IOFromFile(w->host, "rb");
            if (io == NULL) {
                return -1;
            }
            n = SDL_ReadIO(io, buf, n);
            SDL_CloseIO(io);
            return (int64_t)n;
        }
    }
    return -1;
}

const char* port_mods_live_record_mod(const char* game_path, uint32_t record)
{
    char key[160];
    IdxArchive* a;
    int i;

    if (g_live == NULL || port_path_key(game_path, key, sizeof(key)) == 0) {
        return NULL;
    }
    a = find_archive(g_live, key);
    if (a == NULL) {
        return NULL;
    }
    for (i = 0; i < a->n; i++) {
        if (a->recs[i].index == record) {
            return g_live->mod_name[a->recs[i].mod];
        }
    }
    return NULL;
}

int32_t port_mods_virtual_length(const char* game_path, int32_t real_length)
{
    char key[160];
    IdxArchive* a;

    if (g_live == NULL || g_live->n_arch == 0 || port_path_key(game_path, key, sizeof(key)) == 0) {
        return real_length;
    }
    a = find_archive(g_live, key);
    if (a != NULL && (int64_t)a->virt_len > (int64_t)real_length) {
        __atomic_fetch_add(&g_stats.extended_opens, 1u, __ATOMIC_RELAXED);
        if (trace_on()) {
            printf("[mods] %s: length %d -> %u (records past the end of the disc's file)\n", a->layout->path, (int)real_length,
                   (unsigned)a->virt_len);
        }
        return (int32_t)a->virt_len;
    }
    return real_length;
}

/* Reads bytes of a disc file for a "disc:" record (a new stage's scenery reference): the game's read of the record is served from the
 * file the reference names. Main thread, inside the loader's read (dvd_host.c), like the loose files. */
static uint64_t read_disc(const char* path, uint64_t off, uint8_t* dst, uint64_t n)
{
    DVDFileInfo fi;
    uint8_t* tmp;
    uint64_t got = 0;
    s32 r;

    if (!DVDOpen(path, &fi)) {
        return 0;
    }
    if (off < fi.length) {
        if (n > fi.length - off) {
            n = fi.length - off;
        }
        tmp = (uint8_t*)malloc((size_t)n + 32);
        if (tmp != NULL) {
            r = DVDReadPrio(&fi, tmp, (s32)n, (s32)off, 2);
            if (r > 0) {
                got = (uint64_t)r < n ? (uint64_t)r : n;
                memcpy(dst, tmp, (size_t)got);
            }
            free(tmp);
        }
    }
    DVDClose(&fi);
    return got;
}

/* Copies n bytes of a record from the loose file (zero past its end) to dst. */
static void copy_loose(const IdxRecord* r, uint64_t rel, uint8_t* dst, uint64_t n)
{
    uint64_t avail = rel < r->size ? r->size - rel : 0;
    uint64_t take = n < avail ? n : avail;
    uint64_t got = 0;

    if (take > 0 && strncmp(r->host, "props:", 6) == 0) {
        got = port_props_record_read(atoi(r->host + 6), rel, dst, take); /* a prop group's combined model, built when it is read */
    } else if (take > 0 && strncmp(r->host, "disc:", 5) == 0) {
        got = read_disc(r->host + 5, r->disc_off + rel, dst, take);
        if (got < take) {
            static int warned_disc;

            if (warned_disc++ < 8) {
                fprintf(stderr, "[mods] cannot read %s (offset %llu) for a scenery reference\n", r->host + 5, (unsigned long long)(r->disc_off + rel));
            }
        }
    } else if (take > 0) {
        SDL_IOStream* io = SDL_IOFromFile(r->host, "rb");

        if (io != NULL) {
            if (SDL_SeekIO(io, (Sint64)rel, SDL_IO_SEEK_SET) >= 0) {
                got = SDL_ReadIO(io, dst, (size_t)take);
            }
            SDL_CloseIO(io);
        }
        if (got < take) {
            static int warned;

            if (warned++ < 8) {
                fprintf(stderr, "[mods] cannot read %s (offset %llu): %s\n", r->host, (unsigned long long)rel, SDL_GetError());
            }
        }
    }
    if (got < n) {
        memset(dst + got, 0, (size_t)(n - got));
    }
}

int port_mods_patch_read(const char* game_path, int32_t offset, void* buf, int32_t length)
{
    PortModIndex* idx = g_live;
    char key[160];
    IdxArchive* a;
    uint64_t rd0, rd1;
    int touched = 0;
    int i;

    if (idx == NULL || idx->n_arch == 0 || length <= 0 || offset < 0 || buf == NULL) {
        return 0;
    }
    if (port_path_key(game_path, key, sizeof(key)) == 0) {
        return 0;
    }
    a = find_archive(idx, key);
    if (a == NULL) {
        return 0;
    }
    rd0 = (uint64_t)offset;
    rd1 = rd0 + (uint64_t)length;
    for (i = 0; i < a->n; i++) {
        const IdxRecord* r = &a->recs[i];
        uint64_t r0 = r->start;
        uint64_t r1 = r0 + r->room;
        uint64_t lo, hi;

        if (r1 <= rd0 || r0 >= rd1) {
            continue;
        }
        lo = r0 > rd0 ? r0 : rd0;
        hi = r1 < rd1 ? r1 : rd1;
        copy_loose(r, lo - r0, (uint8_t*)buf + (lo - rd0), hi - lo);
        touched++;
        __atomic_fetch_add(&g_stats.record_patches, 1u, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_stats.record_bytes, (uint32_t)(hi - lo), __ATOMIC_RELAXED);
        if (trace_on()) {
            printf("[mods] %s record %u <- %s (%s): bytes 0x%llX..0x%llX of the file\n", a->layout->path, r->index,
                   idx->mod_name[r->mod], r->host, (unsigned long long)lo, (unsigned long long)hi);
        }
    }
    return touched;
}

/* ---- Aurora overlay callbacks (called from Aurora's DVD thread) -------------------------------------------------- */

typedef struct OvHandle {
    SDL_IOStream* io;
} OvHandle;

static void* ov_open(void* userdata)
{
    const IdxWhole* w = (const IdxWhole*)userdata;
    /* an installed index is never freed (port_mods_index_free), so its bytes outlive the handle */
    SDL_IOStream* io = w->mem != NULL ? SDL_IOFromConstMem(w->mem, (size_t)w->size) : SDL_IOFromFile(w->host, "rb");
    OvHandle* h;

    if (io == NULL) {
        fprintf(stderr, "[mods] cannot open %s: %s\n", w->host, SDL_GetError());
        return NULL;
    }
    h = (OvHandle*)calloc(1, sizeof(*h));
    if (h == NULL) {
        SDL_CloseIO(io);
        return NULL;
    }
    h->io = io;
    __atomic_fetch_add(&g_stats.whole_opens, 1u, __ATOMIC_RELAXED);
    if (trace_on()) {
        printf("[mods] opened %s (%llu bytes) <- %s\n", w->rel, (unsigned long long)w->size, w->host);
    }
    return h;
}

static void ov_close(void* handle)
{
    OvHandle* h = (OvHandle*)handle;

    if (h != NULL) {
        SDL_CloseIO(h->io);
        free(h);
    }
}

static int64_t ov_read(void* handle, uint8_t* buf, size_t len)
{
    OvHandle* h = (OvHandle*)handle;
    size_t n = SDL_ReadIO(h->io, buf, len);

    if (n == 0 && len > 0 && SDL_GetIOStatus(h->io) == SDL_IO_STATUS_ERROR) {
        return -1;
    }
    return (int64_t)n;
}

static int64_t ov_seek(void* handle, int64_t offset, int32_t whence)
{
    OvHandle* h = (OvHandle*)handle;

    return (int64_t)SDL_SeekIO(h->io, (Sint64)offset, (SDL_IOWhence)whence);
}

static void register_callbacks(void)
{
    static const AuroraOverlayCallbacks k = { ov_open, ov_close, ov_read, ov_seek };

    if (!g_callbacks_set) {
        aurora_dvd_overlay_callbacks(&k);
        g_callbacks_set = 1;
    }
}

void port_mods_install(PortModIndex* idx)
{
    int n = idx != NULL ? idx->n_whole : 0;
    int i;

    port_arena_snapshot_disc_terrain(); /* once, before the first overlay (a no-op after the first scan) */
    port_stages_snapshot_disc();
    register_callbacks();
    if (n > 0 || g_overlay_has_files) {
        AuroraOverlayFile* files = (AuroraOverlayFile*)xrealloc(NULL, (size_t)(n > 0 ? n : 1) * sizeof(*files));
        char** names = (char**)xrealloc(NULL, (size_t)(n > 0 ? n : 1) * sizeof(*names));

        for (i = 0; i < n; i++) {
            size_t len = strlen(idx->whole[i].rel) + 2;

            names[i] = (char*)xrealloc(NULL, len);
            snprintf(names[i], len, "/%s", idx->whole[i].rel);
            files[i].fileName = names[i];
            files[i].userData = &idx->whole[i];
            files[i].size = (size_t)idx->whole[i].size;
        }
        aurora_dvd_overlay_files(files, (size_t)n, NULL); /* Aurora keeps its own copy of the names */
        for (i = 0; i < n; i++) {
            free(names[i]);
        }
        free(names);
        free(files);
        g_overlay_has_files = n > 0;
    }
    if (g_live != NULL && g_live != idx && g_retired_count < (int)(sizeof(g_retired) / sizeof(g_retired[0]))) {
        g_retired[g_retired_count++] = g_live;
    }
    g_live = idx;
    if (idx != NULL) {
        idx->installed = 1;
    }
    port_dataset_install(idx != NULL ? idx->data : NULL); /* the tables and the text bank: originals plus the data edits */
    port_routes_install(idx != NULL ? idx->routes : NULL); /* enemy routes, from the next mission start */
}

/* ---- settings and start-up ----------------------------------------------------------------------------------------- */

static const PortSettingDef k_mod_settings[] = {
    { "mods.enabled", PORT_SETTING_BOOL, "Mods", "Load mods", 1, 0, NULL, 0, 0, 0, 0, NULL,
      "load the mods of the mods folder; off, the game runs exactly as on the disc (--no-mods or PORT_MODS=0 turn it off for one "
      "run)" },
    { "mods.dir", PORT_SETTING_STRING, "Mods", "Mods folder", 0, 0, "", 0, 0, 0, 0, NULL,
      "empty = a 'mods' folder next to the executable (--mods-dir, PORT_MODS_DIR). Read when the game starts",
      PORT_SETTING_RESTART },
    { "mods.order", PORT_SETTING_STRING, "Mods", "Load order", 0, 0, "", 0, 0, 0, 0, NULL,
      "mod folder names separated by '|', first = loaded first; a mod later in the list wins where two change the same file. Mods "
      "that are not listed follow in alphabetical order" },
    { "mods.disabled", PORT_SETTING_STRING, "Mods", "Disabled mods", 0, 0, "", 0, 0, 0, 0, NULL,
      "mod folder names separated by '|' that are installed but not loaded" },
};

void port_mods_define_settings(void)
{
    size_t i;

    for (i = 0; i < sizeof(k_mod_settings) / sizeof(k_mod_settings[0]); i++) {
        port_settings_define(&k_mod_settings[i]);
    }
}

static const char* mods_dir(void)
{
    static char dir[520];
    const char* s = port_settings_get_string("mods.dir");
    char* c;

    if (s != NULL && s[0] != '\0') {
        copy_str(dir, sizeof(dir), s);
    } else {
        /* next to the executable, or in the per-user folder when the executable's folder is read-only (port_paths.h, release
         * blocker R7) */
        const char* base = port_paths_base();

        snprintf(dir, sizeof(dir), "%smods", base[0] != '\0' ? base : "./");
    }
    for (c = dir; *c != '\0'; c++) {
        if (*c == '\\') {
            *c = '/';
        }
    }
    return dir;
}

const char* port_mods_ui_dir(void)
{
    return mods_dir();
}

static PortModScan* g_scan;      /* what the menu shows */
static PortModIndex* g_ui;       /* the settings as they stand, resolved (conflicts, winners) */
static unsigned g_ui_generation; /* settings generation and scan g_ui was built for */
static unsigned g_ui_serial;
static char g_installed_sig[2048];
static int g_installed_valid;
static PortModIndexInfo g_installed_info;
static unsigned g_apply_count;

static void index_signature(const PortModIndex* idx, char* out, size_t size)
{
    size_t n = 0;
    int i;

    n += (size_t)snprintf(out + n, size - n, "%d/%u:", idx->enabled, idx->scan_serial);
    for (i = 0; i < idx->n_mods && n + 1 < size; i++) {
        n += (size_t)snprintf(out + n, size - n, "%s=%d;", idx->mod_name[i], idx->mod_enabled[i]);
    }
}

static void log_summary(const PortModIndex* idx, const char* dir)
{
    PortModIndexInfo info;
    int i;

    port_mods_index_info(idx, &info);
    if (info.mods == 0) {
        printf("[mods] no mods in %s\n", dir);
        return;
    }
    printf("[mods] %d mod(s) in %s: %d enabled; %d whole-file override(s), %d record override(s), %d data edit(s), %d text edit(s), %d conflict(s), %d refused\n",
           info.mods, dir, info.active_mods, info.whole_files, info.records, info.data_edits, info.text_edits, info.conflicts, info.refused);
    for (i = 0; i < idx->n_conflicts; i++) {
        printf("[mods] conflict: %s\n", idx->conflicts[i]);
    }
    for (i = 0; i < idx->n_mods; i++) {
        printf("[mods]   %d. %s%s\n", i + 1, idx->mod_name[i], idx->mod_enabled[i] ? "" : " (disabled)");
    }
}

static void ensure_scan(void)
{
    if (g_scan == NULL) {
        g_scan = port_mods_scan(mods_dir());
    }
}

/* Installs the mods the settings name. With `why` (the Mods tab's Apply now), refuses instead when a game is in a mission index that the
 * new set would give another mission (port_missions_apply_ok): returns 0 and the reason. */
static int apply_settings(char* why, size_t why_size)
{
    PortModIndex* idx;

    ensure_scan();
    idx = port_mods_resolve(g_scan, port_settings_get_string("mods.order"), port_settings_get_string("mods.disabled"),
                            port_settings_get_int("mods.enabled"));
    if (why != NULL) {
        int n[PORT_STORIES], st;
        uint64_t keys[PORT_STORIES][PORT_NEW_MISSION_MAX];

        for (st = 0; st < PORT_STORIES; st++) {
            n[st] = port_dataset_mission_keys(idx->data, st, keys[st]);
        }
        if (!port_missions_apply_ok(n, (const uint64_t(*)[PORT_NEW_MISSION_MAX])keys, why, why_size)) {
            printf("[mods] %s\n", why);
            port_mods_index_free(idx);
            return 0;
        }
    }
    port_mods_install(idx);
    index_signature(idx, g_installed_sig, sizeof(g_installed_sig));
    g_installed_valid = 1;
    g_apply_count++;
    port_mods_index_info(idx, &g_installed_info);
    log_summary(idx, g_scan->dir);
    return 1;
}

void port_mods_init(int selftest)
{
    port_debug(PORT_DBG_TRACE_MODS); /* the first read of a switch reads the environment: do it on this thread */
    port_data_tables_init();        /* the writable copies of the game's tables and text bank, before anything reads them */
    register_callbacks();
    if (selftest) {
        printf("[mods] self test run: the mods folder is not read\n");
        return;
    }
    if (!port_settings_get_int("mods.enabled")) {
        printf("[mods] off (--no-mods, PORT_MODS=0 or mods.enabled): the game runs as on the disc\n");
        return;
    }
    apply_settings(NULL, 0);
}

void port_mods_shutdown(void)
{
    /* The live set stays installed: the process is ending and an open overlay file may still use it. */
    port_mods_scan_free(g_scan);
    g_scan = NULL;
    port_mods_index_free(g_ui);
    g_ui = NULL;
}

/* ---- the menu's view ------------------------------------------------------------------------------------------------ */

static void ui_sync(void)
{
    unsigned gen = port_settings_generation();

    ensure_scan();
    if (g_ui == NULL || g_ui_generation != gen || g_ui_serial != g_scan->serial) {
        port_mods_index_free(g_ui);
        g_ui = port_mods_resolve(g_scan, port_settings_get_string("mods.order"), port_settings_get_string("mods.disabled"), 1);
        g_ui_generation = gen;
        g_ui_serial = g_scan->serial;
    }
}

int port_mods_ui_count(void)
{
    ui_sync();
    return g_ui->n_mods;
}

static void fill_ui(const PortMod* m, PortModUi* out)
{
    memset(out, 0, sizeof(*out));
    copy_str(out->name, sizeof(out->name), m->name);
    copy_str(out->title, sizeof(out->title), m->title);
    copy_str(out->author, sizeof(out->author), m->author);
    copy_str(out->version, sizeof(out->version), m->version);
    copy_str(out->description, sizeof(out->description), m->description);
    copy_str(out->path, sizeof(out->path), m->path);
    out->enabled = 1;
    out->whole_files = m->whole;
    out->records = m->records;
    out->data_edits = m->data_fields;
    out->text_edits = m->data_text;
    out->refused = m->refused;
    out->warnings = m->warned;
    out->messages = m->n_msgs;
    {
        size_t n = 0;
        int k;

        for (k = 0; k < m->n_requires && n < sizeof(out->requires_line); k++) {
            n += (size_t)snprintf(out->requires_line + n, sizeof(out->requires_line) - n, "%s%s%s", n > 0 ? ", " : "", m->requires[k],
                                  m->req_scan[k] < 0 ? " (not installed)" : "");
        }
    }
}

int port_mods_scan_count(const PortModScan* scan)
{
    return scan != NULL ? scan->n_mods : 0;
}

int port_mods_scan_get(const PortModScan* scan, int position, PortModUi* out)
{
    if (scan == NULL || position < 0 || position >= scan->n_mods) {
        return 0;
    }
    fill_ui(&scan->mods[position], out);
    return 1;
}

int port_mods_scan_message(const PortModScan* scan, int position, int message, int* level, char* out, size_t size)
{
    const PortMod* m;

    if (scan == NULL || position < 0 || position >= scan->n_mods) {
        return 0;
    }
    m = &scan->mods[position];
    if (message < 0 || message >= m->n_msgs) {
        return 0;
    }
    if (level != NULL) {
        *level = m->msgs[message].level;
    }
    snprintf(out, size, "%s", m->msgs[message].text);
    return 1;
}

int port_mods_ui_get(int position, PortModUi* out)
{
    ui_sync();
    if (position < 0 || position >= g_ui->n_mods) {
        return 0;
    }
    fill_ui(&g_scan->mods[g_ui->mod_scan[position]], out);
    out->enabled = g_ui->mod_enabled[position];
    out->winning = g_ui->win[position];
    {
        /* the resolve's lines on the mod (a required mod that is disabled) follow its scan messages */
        int i, level;
        char text[8];

        for (i = 0; port_mods_index_note(g_ui, position, i, &level, text, sizeof(text)); i++) {
            out->messages++;
            out->refused += level == 2;
            out->warnings += level == 1;
        }
    }
    return 1;
}

int port_mods_ui_message(int position, int message, int* level, char* out, size_t size)
{
    ui_sync();
    if (position < 0 || position >= g_ui->n_mods) {
        return 0;
    }
    if (port_mods_scan_message(g_scan, g_ui->mod_scan[position], message, level, out, size)) {
        return 1;
    }
    return port_mods_index_note(g_ui, position, message - g_scan->mods[g_ui->mod_scan[position]].n_msgs, level, out, size);
}

static void join_names(char (*names)[NAME_MAX_LEN], const unsigned char* include, int n, char* out, size_t size)
{
    size_t len = 0;
    int i;

    out[0] = '\0';
    for (i = 0; i < n; i++) {
        size_t need;

        if (include != NULL && !include[i]) {
            continue;
        }
        need = strlen(names[i]) + (len > 0 ? 1 : 0);
        if (len + need + 1 > size) {
            fprintf(stderr, "[mods] too many mods for one setting value (%zu characters at most)\n", size - 1);
            break;
        }
        len += (size_t)snprintf(out + len, size - len, "%s%s", len > 0 ? "|" : "", names[i]);
    }
}

#define SETTING_TEXT_MAX 1024

void port_mods_ui_set_enabled(int position, int enabled)
{
    char text[SETTING_TEXT_MAX];
    unsigned char* off;
    int i;

    ui_sync();
    if (position < 0 || position >= g_ui->n_mods) {
        return;
    }
    off = (unsigned char*)xrealloc(NULL, (size_t)g_ui->n_mods + 1);
    for (i = 0; i < g_ui->n_mods; i++) {
        off[i] = (unsigned char)(!g_ui->mod_enabled[i]);
    }
    off[position] = (unsigned char)(!enabled);
    join_names(g_ui->mod_name, off, g_ui->n_mods, text, sizeof(text));
    free(off);
    port_settings_set_string("mods.disabled", text);
}

void port_mods_ui_move(int position, int delta)
{
    char text[SETTING_TEXT_MAX];
    char (*names)[NAME_MAX_LEN];
    int target = position + delta;
    int n;

    ui_sync();
    n = g_ui->n_mods;
    if (position < 0 || position >= n || target < 0 || target >= n || target == position) {
        return;
    }
    names = xrealloc(NULL, (size_t)n * sizeof(*names));
    memcpy(names, g_ui->mod_name, (size_t)n * sizeof(*names));
    {
        char tmp[NAME_MAX_LEN];

        memcpy(tmp, names[position], sizeof(tmp));
        memcpy(names[position], names[target], sizeof(tmp));
        memcpy(names[target], tmp, sizeof(tmp));
    }
    join_names(names, NULL, n, text, sizeof(text));
    free(names);
    port_settings_set_string("mods.order", text);
}

void port_mods_ui_reset_order(void)
{
    port_settings_set_string("mods.order", "");
}

int port_mods_ui_conflict(int i, char* out, size_t size)
{
    ui_sync();
    return port_mods_index_conflict(g_ui, i, out, size);
}

int port_mods_ui_pending(void)
{
    static unsigned cached_gen;
    static unsigned cached_serial;
    static unsigned cached_apply = ~0u;
    static int cached;
    char sig[2048];
    PortModIndex* probe;

    ui_sync();
    if (cached_apply == g_apply_count && cached_gen == g_ui_generation && cached_serial == g_ui_serial) {
        return cached;
    }
    cached_apply = g_apply_count;
    cached_gen = g_ui_generation;
    cached_serial = g_ui_serial;
    if (!g_installed_valid) {
        /* nothing installed yet: pending when the settings ask for mods and there are some */
        cached = port_settings_get_int("mods.enabled") && g_ui->n_mods > 0;
        return cached;
    }
    probe = port_mods_resolve(g_scan, port_settings_get_string("mods.order"), port_settings_get_string("mods.disabled"),
                              port_settings_get_int("mods.enabled"));
    index_signature(probe, sig, sizeof(sig));
    cached = strcmp(sig, g_installed_sig) != 0;
    port_mods_index_free(probe);
    return cached;
}

int port_mods_ui_installed(PortModIndexInfo* out)
{
    if (!g_installed_valid) {
        return 0;
    }
    *out = g_installed_info;
    return 1;
}

int port_mods_ui_apply(char* why, size_t why_size)
{
    char tmp[300];

    if (why == NULL) {
        why = tmp;
        why_size = sizeof(tmp);
    }
    why[0] = '\0';
    return apply_settings(why, why_size);
}

void port_mods_ui_rescan(void)
{
    port_mods_scan_free(g_scan);
    g_scan = port_mods_scan(mods_dir());
    printf("[mods] rescanned %s: %d mod(s)\n", g_scan->dir, g_scan->n_mods);
}

int port_mods_ui_forced_off(void)
{
    return port_settings_overridden("mods.enabled") && !port_settings_get_int("mods.enabled");
}

int port_mods_ui_open_folder(void)
{
    const char* dir = mods_dir();
    char canon[1024];
    char url[2200];
    size_t n = 0;
    const char* p;

    SDL_CreateDirectory(dir);
    if (!port_fs_canonical(dir, canon, sizeof(canon))) {
        copy_str(canon, sizeof(canon), dir);
    }
    n += (size_t)snprintf(url, sizeof(url), "file://%s", canon[0] == '/' ? "" : "/");
    for (p = canon; *p != '\0' && n + 4 < sizeof(url); p++) {
        unsigned char c = (unsigned char)*p;

        if (isalnum(c) || c == '/' || c == ':' || c == '-' || c == '_' || c == '.' || c == '~') {
            url[n++] = (char)c;
        } else {
            n += (size_t)snprintf(url + n, sizeof(url) - n, "%%%02X", c);
        }
    }
    url[n] = '\0';
    if (trace_on()) {
        printf("[mods] opening %s\n", url);
    }
    return SDL_OpenURL(url) ? 1 : 0;
}
