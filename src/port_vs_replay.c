/*
 * Replays of online versus matches (port_vs_replay.h, docs/versus-online.md "Replays").
 *
 * Ticks: a replay counts the ticks from lockstep tick 0 on, through the lockstep and on past its end while a forfeit's battle runs out
 * locally (the recorder's own count, equal to the lockstep's tick while that runs). A session record or a forfeit noted at the top of
 * a loop pass (the lobby's port_vso_frame) belongs to "before tick t"; a round start to tick t itself (port_vso_tick, inside the tick,
 * before the round loop). The playback does each at the same point of its own loop pass.
 *
 * Pads are kept in side order ([0] side 0, the host; [1] side 1). In the lockstep that is the port order on both PCs; after it, the
 * guest's own controller (port 0) drives side 1 (port_vs_battle_pad_port), so the guest's recorder swaps them. The playback has no
 * lockstep and local side 0, so side s reads port s and the pads go in in side order.
 */
#include "port_vs_replay.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL3/SDL_filesystem.h>

#include <game/battle.h>
#include <game/game.h>

#include "port_cheats.h"
#include "port_fastfwd.h"
#include "port_loop.h"
#include "port_menu.h"
#include "port_mods_fs.h"
#include "port_paths.h"
#include "port_relaunch.h"
#include "port_screenshot.h"
#include "port_settings.h"
#include "port_state_hash.h"
#include "port_vs_online.h"

#if __has_include("port_version.h")
#include "port_version.h"
#endif
#ifndef PORT_VERSION_STRING
#define PORT_VERSION_STRING "unknown"
#endif

#define VSR_HEADER 16
#define VSR_MAX_FILE (256u << 20)
#define VSR_RECENT 16
#define VSR_PENDING 8

/* ---- CRC-32 (zlib's: reflected 0xEDB88320) -------------------------------------------------------------------------------------- */

uint32_t port_vsr_crc32(uint32_t crc, const void* data, size_t n)
{
    static uint32_t table[256];
    static int made;
    const uint8_t* p = (const uint8_t*)data;

    if (!made) {
        uint32_t i;

        for (i = 0; i < 256; i++) {
            uint32_t c = i;
            int k;

            for (k = 0; k < 8; k++) {
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }
            table[i] = c;
        }
        made = 1;
    }
    crc = ~crc;
    while (n-- > 0) {
        crc = table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    }
    return ~crc;
}

/* ---- a growing byte buffer ------------------------------------------------------------------------------------------------------ */

typedef struct Buf {
    uint8_t* p;
    size_t n, cap;
} Buf;

static void b_need(Buf* b, size_t more)
{
    if (b->n + more > b->cap) {
        size_t cap = b->cap != 0 ? b->cap : 256;
        uint8_t* q;

        while (cap < b->n + more) {
            cap *= 2;
        }
        q = (uint8_t*)realloc(b->p, cap);
        if (q == NULL) {
            abort(); /* a few KB at most */
        }
        b->p = q;
        b->cap = cap;
    }
}

static void b_bytes(Buf* b, const void* d, size_t n)
{
    b_need(b, n);
    memcpy(b->p + b->n, d, n);
    b->n += n;
}

static void b_u8(Buf* b, uint32_t v)
{
    uint8_t x = (uint8_t)v;

    b_bytes(b, &x, 1);
}

static void b_u16(Buf* b, uint32_t v)
{
    uint8_t x[2] = { (uint8_t)v, (uint8_t)(v >> 8) };

    b_bytes(b, x, 2);
}

static void b_u32(Buf* b, uint32_t v)
{
    uint8_t x[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };

    b_bytes(b, x, 4);
}

static void b_u64(Buf* b, uint64_t v)
{
    b_u32(b, (uint32_t)v);
    b_u32(b, (uint32_t)(v >> 32));
}

static void b_str8(Buf* b, const char* s)
{
    size_t n = s != NULL ? strlen(s) : 0;

    if (n > 255) {
        n = 255;
    }
    b_u8(b, (uint32_t)n);
    b_bytes(b, s, n);
}

static void b_pad(Buf* b, const PortNetPad* pad)
{
    uint8_t x[12];

    x[0] = (uint8_t)pad->button;
    x[1] = (uint8_t)(pad->button >> 8);
    x[2] = (uint8_t)pad->stick_x;
    x[3] = (uint8_t)pad->stick_y;
    x[4] = (uint8_t)pad->sub_x;
    x[5] = (uint8_t)pad->sub_y;
    x[6] = pad->trig_l;
    x[7] = pad->trig_r;
    x[8] = pad->analog_a;
    x[9] = pad->analog_b;
    x[10] = (uint8_t)pad->err;
    x[11] = pad->clamp;
    b_bytes(b, x, 12);
}

static void b_free(Buf* b)
{
    free(b->p);
    b->p = NULL;
    b->n = b->cap = 0;
}

/* ---- reading ---------------------------------------------------------------------------------------------------------------------- */

typedef struct Rd {
    const uint8_t* p;
    size_t n, at;
    int bad;
} Rd;

static uint32_t r_u8(Rd* r)
{
    if (r->at + 1 > r->n) {
        r->bad = 1;
        return 0;
    }
    return r->p[r->at++];
}

static uint32_t r_u16(Rd* r)
{
    uint32_t v;

    if (r->at + 2 > r->n) {
        r->bad = 1;
        return 0;
    }
    v = (uint32_t)r->p[r->at] | (uint32_t)r->p[r->at + 1] << 8;
    r->at += 2;
    return v;
}

static uint32_t r_u32(Rd* r)
{
    uint32_t v;

    if (r->at + 4 > r->n) {
        r->bad = 1;
        return 0;
    }
    v = (uint32_t)r->p[r->at] | (uint32_t)r->p[r->at + 1] << 8 | (uint32_t)r->p[r->at + 2] << 16 | (uint32_t)r->p[r->at + 3] << 24;
    r->at += 4;
    return v;
}

static uint64_t r_u64(Rd* r)
{
    uint64_t lo = r_u32(r);

    return lo | (uint64_t)r_u32(r) << 32;
}

static void r_str8(Rd* r, char* out, size_t size)
{
    size_t n = r_u8(r);

    if (r->bad || r->at + n > r->n) {
        r->bad = 1;
        out[0] = '\0';
        return;
    }
    if (size > 0) {
        size_t k = n < size - 1 ? n : size - 1;

        memcpy(out, r->p + r->at, k);
        out[k] = '\0';
    }
    r->at += n;
}

static char* r_strdup8(Rd* r)
{
    char tmp[256];
    char* s;

    r_str8(r, tmp, sizeof(tmp));
    if (r->bad) {
        return NULL;
    }
    s = (char*)malloc(strlen(tmp) + 1);
    if (s != NULL) {
        memcpy(s, tmp, strlen(tmp) + 1);
    }
    return s;
}

static void r_pad(Rd* r, PortNetPad* pad)
{
    if (r->at + 12 > r->n) {
        r->bad = 1;
        memset(pad, 0, sizeof(*pad));
        return;
    }
    {
        const uint8_t* x = r->p + r->at;

        pad->button = (uint16_t)(x[0] | x[1] << 8);
        pad->stick_x = (int8_t)x[2];
        pad->stick_y = (int8_t)x[3];
        pad->sub_x = (int8_t)x[4];
        pad->sub_y = (int8_t)x[5];
        pad->trig_l = x[6];
        pad->trig_r = x[7];
        pad->analog_a = x[8];
        pad->analog_b = x[9];
        pad->err = (int8_t)x[10];
        pad->clamp = x[11];
    }
    r->at += 12;
}

static void say(char* err, int errlen, const char* fmt, ...)
{
    va_list ap;

    if (err == NULL || errlen <= 0) {
        return;
    }
    va_start(ap, fmt);
    vsnprintf(err, (size_t)errlen, fmt, ap);
    va_end(ap);
}

void port_vsr_free(PortVsrFile* f)
{
    int i;

    for (i = 0; i < f->events; i++) {
        free(f->ev[i].text);
    }
    free(f->ev);
    free(f->run);
    free(f->hash);
    free(f->manifest);
    memset(f, 0, sizeof(*f));
}

#define GROW(arr, n, cap, T)                                                                                                           \
    do {                                                                                                                               \
        if ((n) >= (cap)) {                                                                                                            \
            int c_ = (cap) != 0 ? (cap) * 2 : 64;                                                                                      \
            T* q_ = (T*)realloc((arr), (size_t)c_ * sizeof(T));                                                                        \
            if (q_ == NULL) {                                                                                                          \
                say(err, errlen, "out of memory");                                                                                     \
                goto fail;                                                                                                             \
            }                                                                                                                          \
            (arr) = q_;                                                                                                                \
            (cap) = c_;                                                                                                                \
        }                                                                                                                              \
    } while (0)

int port_vsr_parse(const uint8_t* data, size_t size, PortVsrFile* out, char* err, int errlen)
{
    size_t at;
    int run_cap = 0, hash_cap = 0, ev_cap = 0;
    int have_info = 0;

    memset(out, 0, sizeof(*out));
    if (size < VSR_HEADER || memcmp(data, PORT_VSR_MAGIC, 8) != 0) {
        say(err, errlen, "This is not a replay file.");
        return 0;
    }
    {
        uint32_t version = (uint32_t)data[8] | (uint32_t)data[9] << 8;
        uint32_t header = (uint32_t)data[10] | (uint32_t)data[11] << 8;

        if (version != PORT_VSR_FORMAT) {
            say(err, errlen, "This replay is in format %u; this program reads format %d. It was made by %s version of the game.",
                (unsigned)version, PORT_VSR_FORMAT, version > PORT_VSR_FORMAT ? "a newer" : "an older");
            return 0;
        }
        if (header < VSR_HEADER || header > size) {
            say(err, errlen, "The replay file is damaged (its header).");
            return 0;
        }
        at = header;
    }
    while (at < size) {
        uint32_t type, len, crc;
        Rd r;

        if (at + 3 > size) {
            out->truncated = 1;
            break;
        }
        type = data[at];
        len = (uint32_t)data[at + 1] | (uint32_t)data[at + 2] << 8;
        if (at + 3 + len + 4 > size) {
            out->truncated = 1; /* a crash in the middle of the last record */
            break;
        }
        crc = (uint32_t)data[at + 3 + len] | (uint32_t)data[at + 4 + len] << 8 | (uint32_t)data[at + 5 + len] << 16 |
              (uint32_t)data[at + 6 + len] << 24;
        if (port_vsr_crc32(0, data + at, 3 + (size_t)len) != crc) {
            say(err, errlen, "The replay file is damaged (a record at byte %u does not match its check).", (unsigned)at);
            goto fail;
        }
        r.p = data + at + 3;
        r.n = len;
        r.at = 0;
        r.bad = 0;
        at += 3 + (size_t)len + 4;
        switch (type) {
        case PORT_VSR_INFO:
            out->side = (int)r_u8(&r);
            out->delay = (int)r_u8(&r);
            out->protocol = (int)r_u16(&r);
            out->boot_frame = r_u32(&r);
            out->start_time = (int64_t)r_u64(&r);
            r_str8(&r, out->build, sizeof(out->build));
            r_str8(&r, out->name[0], sizeof(out->name[0]));
            r_str8(&r, out->name[1], sizeof(out->name[1]));
            have_info = 1;
            break;
        case PORT_VSR_MANIFEST:
            free(out->manifest);
            out->manifest = (char*)malloc((size_t)len + 1);
            if (out->manifest == NULL) {
                say(err, errlen, "out of memory");
                goto fail;
            }
            memcpy(out->manifest, r.p, len);
            out->manifest[len] = '\0';
            out->manifest_len = len;
            break;
        case PORT_VSR_PADS: {
            PortVsrRun* run;

            GROW(out->run, out->runs, run_cap, PortVsrRun);
            run = &out->run[out->runs];
            run->first = r_u32(&r);
            run->count = r_u16(&r);
            r_pad(&r, &run->pad[0]);
            r_pad(&r, &run->pad[1]);
            if (!r.bad && (run->first != out->ticks || run->count == 0)) {
                say(err, errlen, "The replay file is damaged (the inputs jump from tick %u to tick %u).", (unsigned)out->ticks,
                    (unsigned)run->first);
                goto fail;
            }
            if (!r.bad) {
                out->ticks += run->count;
                out->runs++;
            }
            break;
        }
        case PORT_VSR_HASH: {
            PortVsrHash* h;

            GROW(out->hash, out->hashes, hash_cap, PortVsrHash);
            h = &out->hash[out->hashes];
            h->tick = r_u32(&r);
            h->hash = r_u64(&r);
            h->logic = r_u64(&r);
            h->hsd_rand = r_u32(&r);
            h->c_rand = r_u32(&r);
            h->scene = (int32_t)r_u32(&r);
            h->lockstep = (uint8_t)r_u8(&r);
            if (!r.bad) {
                out->hashes++;
            }
            break;
        }
        case PORT_VSR_STAGE:
        case PORT_VSR_ROUND:
        case PORT_VSR_RESULT:
        case PORT_VSR_FORFEIT:
        case PORT_VSR_NETEND:
        case PORT_VSR_DESYNC:
        case PORT_VSR_HOOKS:
        case PORT_VSR_SERIES: {
            PortVsrEvent* e;

            GROW(out->ev, out->events, ev_cap, PortVsrEvent);
            e = &out->ev[out->events];
            memset(e, 0, sizeof(*e));
            e->type = (uint8_t)type;
            e->tick = r_u32(&r);
            if (type == PORT_VSR_STAGE) {
                e->stage = (uint16_t)r_u16(&r);
                e->new_series = (uint8_t)r_u8(&r);
                e->seed = r_u32(&r);
                e->may = (uint8_t)r_u8(&r);
                if (e->new_series) {
                    uint32_t n = r_u16(&r);

                    if (!r.bad && r.at + n <= r.n) {
                        e->text = (char*)malloc((size_t)n + 1);
                        if (e->text != NULL) {
                            memcpy(e->text, r.p + r.at, n);
                            e->text[n] = '\0';
                        }
                        r.at += n;
                    } else {
                        r.bad = 1;
                    }
                } else {
                    int p;

                    for (p = 0; p < 2; p++) {
                        if (e->may & (1u << p)) {
                            char line[256];
                            char why[160];

                            r_str8(&r, line, sizeof(line));
                            if (!r.bad && !port_vs_team_parse(line, &e->team[p], why, (int)sizeof(why))) {
                                say(err, errlen, "The replay file is damaged (a team: %s).", why);
                                goto fail;
                            }
                        }
                    }
                }
            } else if (type == PORT_VSR_ROUND) {
                e->stage = (uint16_t)r_u16(&r);
            } else if (type == PORT_VSR_RESULT) {
                e->stage = (uint16_t)r_u16(&r);
                e->result.winner = (int8_t)r_u8(&r);
                e->result.how = (uint8_t)r_u8(&r);
                e->result.counted = (uint8_t)r_u8(&r);
                e->result.arena = (uint8_t)r_u8(&r);
                e->result.score[0] = r_u32(&r);
                e->result.score[1] = r_u32(&r);
                e->hash = r_u64(&r);
                out->rounds++;
            } else if (type == PORT_VSR_FORFEIT) {
                e->player = (uint8_t)r_u8(&r);
                e->why = (uint8_t)r_u8(&r);
            } else if (type == PORT_VSR_HOOKS) {
                e->stage = (uint16_t)r_u16(&r);
                e->why = (uint8_t)r_u8(&r);    /* battle_skip_results_hook's answer */
                e->player = (uint8_t)r_u8(&r); /* the hook was set */
            } else if (type == PORT_VSR_NETEND) {
                e->why = (uint8_t)r_u8(&r);
                e->text = r_strdup8(&r);
            } else if (type == PORT_VSR_DESYNC) {
                e->hash = r_u64(&r);
                e->hash2 = r_u64(&r);
                e->text = r_strdup8(&r);
            } else {
                e->outcome = (uint8_t)r_u8(&r);
                e->winner = (int8_t)r_u8(&r);
                e->forfeit = (int8_t)r_u8(&r);
                e->wins[0] = (uint8_t)r_u8(&r);
                e->wins[1] = (uint8_t)r_u8(&r);
                e->why = (uint8_t)r_u8(&r);
                e->text = r_strdup8(&r);
                if (e->text != NULL) {
                    snprintf(out->series_line, sizeof(out->series_line), "%s", e->text);
                }
            }
            if (!r.bad) {
                out->events++;
            } else {
                free(e->text);
            }
            break;
        }
        case PORT_VSR_END:
            out->end_ticks = r_u32(&r);
            r_str8(&r, out->end_why, sizeof(out->end_why));
            out->ended = 1;
            break;
        default:
            break; /* a record this program does not know (the same format version): skipped */
        }
        if (r.bad) {
            say(err, errlen, "The replay file is damaged (a record of type %u is too short).", (unsigned)type);
            goto fail;
        }
    }
    if (!have_info) {
        say(err, errlen, "The replay file is damaged (it has no description).");
        goto fail;
    }
    return 1;
fail:
    port_vsr_free(out);
    return 0;
}

int port_vsr_load(const char* path, PortVsrFile* out, char* err, int errlen)
{
    FILE* f = port_fopen_utf8(path, "rb");
    uint8_t* data;
    long size;
    int ok;

    memset(out, 0, sizeof(*out));
    if (f == NULL) {
        say(err, errlen, "The replay file %s could not be opened.", path);
        return 0;
    }
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0 || (unsigned long)size > VSR_MAX_FILE) {
        fclose(f);
        say(err, errlen, "The replay file is too big to be one.");
        return 0;
    }
    data = (uint8_t*)malloc((size_t)size + 1);
    if (data == NULL || fread(data, 1, (size_t)size, f) != (size_t)size) {
        free(data);
        fclose(f);
        say(err, errlen, "The replay file %s could not be read.", path);
        return 0;
    }
    fclose(f);
    ok = port_vsr_parse(data, (size_t)size, out, err, errlen);
    free(data);
    return ok;
}

/* ---- paths ---------------------------------------------------------------------------------------------------------------------- */

static char g_dir[600];

const char* port_vs_replay_dir(void)
{
    if (g_dir[0] == '\0') {
        snprintf(g_dir, sizeof(g_dir), "%sreplays", port_paths_files_root()); /* the game's folder, or the per-user folder (port_paths.h) */
    }
    return g_dir;
}

static void saved_dir(char* out, size_t size)
{
    snprintf(out, size, "%s/saved", port_vs_replay_dir());
}

static const char* base_name(const char* path)
{
    const char* a = strrchr(path, '/');
    const char* b = strrchr(path, '\\');

    if (b != NULL && (a == NULL || b > a)) {
        a = b;
    }
    return a != NULL ? a + 1 : path;
}

/* "<path without .fkreplay>.desync.txt" */
static void report_path_of(const char* replay, char* out, size_t size)
{
    size_t n = strlen(replay);
    size_t e = strlen(PORT_VSR_EXT);

    if (n > e && strcmp(replay + n - e, PORT_VSR_EXT) == 0) {
        n -= e;
    }
    snprintf(out, size, "%.*s.desync.txt", (int)n, replay);
}

static int file_exists(const char* path)
{
    SDL_PathInfo info;

    return SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_FILE;
}

static void file_part(char* out, size_t size, const char* name)
{
    size_t n = 0;

    for (; *name != '\0' && n + 1 < size; name++) {
        unsigned char c = (unsigned char)*name;

        out[n++] = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-' || c == '_' || c == ' ' || c >= 0x80
                       ? (char)c
                       : '_';
    }
    out[n] = '\0';
    if (n == 0) {
        snprintf(out, size, "Player");
    }
}

static void date_text(int64_t when, char* out, size_t size, int for_file)
{
    time_t t = (time_t)when;
    struct tm tmv;

#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    if (for_file) {
        strftime(out, size, "%Y-%m-%d %H-%M-%S", &tmv);
    } else {
        strftime(out, size, "%Y-%m-%d %H:%M", &tmv);
    }
}

/* ---- the list ------------------------------------------------------------------------------------------------------------------- */

typedef struct NameList {
    char (*name)[200];
    int n, cap;
} NameList;

static SDL_EnumerationResult SDLCALL list_cb(void* ud, const char* dirname, const char* fname)
{
    NameList* l = (NameList*)ud;
    size_t n = strlen(fname);
    size_t e = strlen(PORT_VSR_EXT);

    (void)dirname;
    if (n <= e || strcmp(fname + n - e, PORT_VSR_EXT) != 0 || n >= sizeof(l->name[0])) {
        return SDL_ENUM_CONTINUE;
    }
    if (l->n >= l->cap) {
        int cap = l->cap != 0 ? l->cap * 2 : 32;
        char(*q)[200] = (char(*)[200])realloc(l->name, (size_t)cap * sizeof(l->name[0]));

        if (q == NULL) {
            return SDL_ENUM_FAILURE;
        }
        l->name = q;
        l->cap = cap;
    }
    snprintf(l->name[l->n++], sizeof(l->name[0]), "%s", fname);
    return SDL_ENUM_CONTINUE;
}

static int name_cmp(const void* a, const void* b)
{
    return strcmp((const char*)a, (const char*)b);
}

static void list_dir(const char* dir, NameList* l)
{
    memset(l, 0, sizeof(*l));
    SDL_EnumerateDirectory(dir, list_cb, l);
    if (l->n > 1) {
        qsort(l->name, (size_t)l->n, sizeof(l->name[0]), name_cmp);
    }
}

/* ---- state ---------------------------------------------------------------------------------------------------------------------- */

typedef struct Pending {
    uint8_t* p;
    size_t n;
} Pending;

static struct {
    int mode; /* 0 off, 1 record, 2 play */

    /* recording */
    int lobby_noted;
    int my_side;
    char* manifest;
    size_t manifest_len;
    char names[2][PORT_VS_NAME_MAX];
    Pending pending[VSR_PENDING]; /* the STAGE payloads before the lockstep */
    int pending_n;
    FILE* f;
    int open, closed;
    char path[600];
    int saved;
    char report[600];
    uint32_t t;
    int in_tick;
    int cur_set;
    PortNetPad cur[2], last[2];
    PortVsrRun run;
    int run_on;
    PortVsrHash recent[VSR_RECENT];
    int netend_noted;
    int last_core_phase;
    int64_t start_time;
    int records;
    int hooks_noted;  /* this battle's HOOKS record is written */

    /* playback */
    char play_path[600];
    PortVsrFile file;
    int loaded;
    int phase; /* PortVsrPhase */
    char text[400];
    int ok;
    uint32_t pt;
    int ri, hi, ei, xi; /* the pad run, the next hash, the next event, the next result */
    int hash_checks;
    int rounds_ok;
    int round;
    int diff;           /* a hash differed */
    uint32_t diff_tick;
    uint64_t diff_rec, diff_mine;
    PortVsrHash diff_rec_parts, diff_mine_parts;
    int result_diff;
    char result_text[200];
    int quit_at_end;
    int quit, exit_code;
    char shots[400];
    int shot_n;
    int shot_battle_done;
    int shot_end_done;
    uint64_t shot_at_frame;
    int hooks_checked; /* this battle's hook answer compared with the recording's */
    int hk;            /* the next HOOKS event */
    int hook_overridden;
    s32 (*hook_saved)(void);
    int start_frame; /* test: the playback starts no earlier than this boot frame (PORT_REPLAY_START_FRAME) */
    int ff;          /* test: fast forward held for the whole playback (PORT_REPLAY_FF) */
    int locks_held;
} g;

static const PortSettingDef k_settings[] = {
    { "versus.replays_kept", PORT_SETTING_INT, "Versus", "Replays kept", PORT_VSR_KEPT_DEFAULT, 0, NULL, 1, 500, 0, 0, NULL,
      "online versus matches are recorded; this many recent replays are kept (saved ones are never deleted)" },
};

void port_vs_replay_define_settings(void)
{
    size_t i;

    for (i = 0; i < sizeof(k_settings) / sizeof(k_settings[0]); i++) {
        port_settings_define(&k_settings[i]);
    }
}

int port_vs_replay_active(void)
{
    return (g.mode == 1 && g.open && !g.closed) || g.mode == 2;
}

/* ---- recording: the file -------------------------------------------------------------------------------------------------------- */

static void rec_write(int type, const Buf* b)
{
    uint8_t h[3];
    uint8_t c[4];
    uint32_t crc;

    if (g.f == NULL || b->n > 0xFFFF) {
        return;
    }
    h[0] = (uint8_t)type;
    h[1] = (uint8_t)b->n;
    h[2] = (uint8_t)(b->n >> 8);
    crc = port_vsr_crc32(0, h, 3);
    crc = port_vsr_crc32(crc, b->p, b->n);
    c[0] = (uint8_t)crc;
    c[1] = (uint8_t)(crc >> 8);
    c[2] = (uint8_t)(crc >> 16);
    c[3] = (uint8_t)(crc >> 24);
    fwrite(h, 1, 3, g.f);
    if (b->n > 0) {
        fwrite(b->p, 1, b->n, g.f);
    }
    fwrite(c, 1, 4, g.f);
    g.records++;
}

static void rec_flush(void)
{
    if (g.f != NULL) {
        fflush(g.f);
    }
}

static void rec_emit_run(void)
{
    Buf b = { 0 };

    if (!g.run_on || g.run.count == 0) {
        return;
    }
    b_u32(&b, g.run.first);
    b_u16(&b, g.run.count);
    b_pad(&b, &g.run.pad[0]);
    b_pad(&b, &g.run.pad[1]);
    rec_write(PORT_VSR_PADS, &b);
    b_free(&b);
    g.run_on = 0;
}

static void rec_event_write(int type, Buf* b)
{
    rec_write(type, b);
    rec_flush();
}

static void rotate(void)
{
    NameList l;
    int keep = port_settings_get_int("versus.replays_kept");
    int i;

    if (keep < 1) {
        keep = 1;
    }
    list_dir(port_vs_replay_dir(), &l);
    for (i = 0; i + keep < l.n; i++) {
        char p[800];
        char rp[800];

        snprintf(p, sizeof(p), "%s/%s", port_vs_replay_dir(), l.name[i]);
        if (strcmp(p, g.path) == 0) {
            continue;
        }
        report_path_of(p, rp, sizeof(rp));
        if (SDL_RemovePath(p)) {
            printf("[replay] deleted the old replay %s (versus.replays_kept = %d)\n", l.name[i], keep);
        }
        if (file_exists(rp)) {
            SDL_RemovePath(rp);
        }
    }
    free(l.name);
}

static void rec_open(void)
{
    char date[40], n0[64], n1[64];
    Buf b = { 0 };
    PortNetStatus ns;
    int i;
    uint8_t head[VSR_HEADER];

    g.open = 1; /* tried once: a failure leaves this session without a replay */
    if (!SDL_CreateDirectory(port_vs_replay_dir())) {
        printf("[replay] the folder %s could not be made: no replay of this session\n", port_vs_replay_dir());
        return;
    }
    g.start_time = (int64_t)time(NULL);
    date_text(g.start_time, date, sizeof(date), 1);
    file_part(n0, sizeof(n0), g.names[0]);
    file_part(n1, sizeof(n1), g.names[1]);
    snprintf(g.path, sizeof(g.path), "%s/%s %s vs %s%s", port_vs_replay_dir(), date, n0, n1, PORT_VSR_EXT);
    for (i = 2; file_exists(g.path) && i < 100; i++) {
        snprintf(g.path, sizeof(g.path), "%s/%s %s vs %s (%d)%s", port_vs_replay_dir(), date, n0, n1, i, PORT_VSR_EXT);
    }
    g.f = port_fopen_utf8(g.path, "wb");
    if (g.f == NULL) {
        printf("[replay] %s could not be written: no replay of this session\n", g.path);
        return;
    }
    memset(head, 0, sizeof(head));
    memcpy(head, PORT_VSR_MAGIC, 8);
    head[8] = (uint8_t)PORT_VSR_FORMAT;
    head[9] = (uint8_t)(PORT_VSR_FORMAT >> 8);
    head[10] = VSR_HEADER;
    fwrite(head, 1, sizeof(head), g.f);
    port_net_get_status(&ns);
    b_u8(&b, (uint32_t)g.my_side);
    b_u8(&b, (uint32_t)ns.delay);
    b_u16(&b, PORT_NET_PROTOCOL_VERSION);
    b_u32(&b, (uint32_t)g_port_game_frame);
    b_u64(&b, (uint64_t)g.start_time);
    b_str8(&b, PORT_VERSION_STRING);
    b_str8(&b, g.names[0]);
    b_str8(&b, g.names[1]);
    rec_write(PORT_VSR_INFO, &b);
    b_free(&b);
    if (g.manifest != NULL) {
        b_bytes(&b, g.manifest, g.manifest_len);
        rec_write(PORT_VSR_MANIFEST, &b);
        b_free(&b);
    }
    for (i = 0; i < g.pending_n; i++) {
        Buf s = { g.pending[i].p, g.pending[i].n, g.pending[i].n };

        rec_write(PORT_VSR_STAGE, &s);
        free(g.pending[i].p);
        g.pending[i].p = NULL;
    }
    g.pending_n = 0;
    rec_flush();
    g.t = 0;
    g.cur_set = 0;
    memset(g.last, 0, sizeof(g.last));
    g.run_on = 0;
    g.netend_noted = 0;
    g.last_core_phase = -1;
    printf("[replay] recording %s (from lockstep tick 0, boot frame %d)\n", g.path, g_port_game_frame);
    rotate();
}

/* The lockstep has started: the replay opens on its first tick. */
static int rec_ready(void)
{
    if (g.mode != 1 || g.closed) {
        return 0;
    }
    if (!g.open && port_net_lockstep_active()) {
        rec_open();
    }
    return g.f != NULL;
}

static void close_file(const char* why)
{
    Buf b = { 0 };

    if (g.f == NULL) {
        return;
    }
    rec_emit_run();
    b_u32(&b, g.t);
    b_str8(&b, why);
    rec_write(PORT_VSR_END, &b);
    b_free(&b);
    fclose(g.f);
    g.f = NULL;
    printf("[replay] replay written: %s (%u ticks, %d records; %s)\n", g.path, (unsigned)g.t, g.records, why);
}

void port_vs_replay_stop(const char* why)
{
    if (g.mode != 1 || g.closed) {
        return;
    }
    if (g.f != NULL) {
        close_file(why != NULL ? why : "the session ended");
    }
    if (g.open) {
        g.closed = 1;
    }
}

static uint32_t note_tick(void)
{
    return g.in_tick ? g.t + 1 : g.t; /* noted inside a tick: it acts from the next one */
}

void port_vs_replay_note_lobby(int my_side, const PortManifest* mine)
{
    size_t n = 0;
    char* text;

    if (g.mode == 2) {
        return;
    }
    g.mode = 1;
    g.my_side = my_side == 1 ? 1 : 0;
    g.lobby_noted = 1;
    free(g.manifest);
    g.manifest = NULL;
    g.manifest_len = 0;
    text = mine != NULL ? port_manifest_serialize(mine, 0, &n) : NULL;
    if (text != NULL && n <= 0xFFFF) {
        g.manifest = text;
        g.manifest_len = n;
    } else {
        free(text);
    }
}

void port_vs_replay_note_stage(int stage, int new_series, const PortVsSession* s, const PortVsTeam team[2], const int may[2], uint32_t seed)
{
    Buf b = { 0 };
    int p;
    unsigned mask = 0;

    if (g.mode != 1 || g.closed) {
        return;
    }
    if (new_series && s != NULL) {
        char text[PORT_VS_TEXT_MAX];
        PortVsSession c = *s;

        /* the playback watches both menus: hide_menu is draw only, and "remote" plays like "human" (both read their pad port) */
        for (p = 0; p < 2; p++) {
            c.player[p].hide_menu = 0;
            if (c.player[p].controller == PORT_VS_REMOTE) {
                c.player[p].controller = PORT_VS_HUMAN;
            }
            snprintf(g.names[p], sizeof(g.names[p]), "%s", s->player[p].name);
        }
        if (port_vs_session_write(&c, text, (int)sizeof(text)) <= 0) {
            printf("[replay] stage %d: the session record could not be written; no replay of this session\n", stage);
            port_vs_replay_stop("the session record could not be written");
            g.closed = 1;
            return;
        }
        b_u32(&b, note_tick());
        b_u16(&b, (uint32_t)stage);
        b_u8(&b, 1);
        b_u32(&b, seed);
        b_u8(&b, 0);
        b_u16(&b, (uint32_t)strlen(text));
        b_bytes(&b, text, strlen(text));
    } else {
        for (p = 0; p < 2; p++) {
            if (may != NULL && may[p]) {
                mask |= 1u << p;
            }
        }
        b_u32(&b, note_tick());
        b_u16(&b, (uint32_t)stage);
        b_u8(&b, 0);
        b_u32(&b, seed);
        b_u8(&b, mask);
        for (p = 0; p < 2; p++) {
            if (mask & (1u << p)) {
                char line[200];

                port_vs_team_write(&team[p], line, (int)sizeof(line));
                b_str8(&b, line);
            }
        }
    }
    if (rec_ready()) {
        rec_event_write(PORT_VSR_STAGE, &b);
        b_free(&b);
    } else if (!g.open) {
        if (new_series) {
            int i;

            for (i = 0; i < g.pending_n; i++) {
                free(g.pending[i].p);
            }
            g.pending_n = 0; /* a new series replaces what was set up before the lockstep */
        }
        if (g.pending_n < VSR_PENDING) {
            g.pending[g.pending_n].p = b.p;
            g.pending[g.pending_n].n = b.n;
            g.pending_n++;
        } else {
            b_free(&b);
        }
    } else {
        b_free(&b);
    }
}

void port_vs_replay_note_round(uint32_t tick, int round)
{
    Buf b = { 0 };

    if (!rec_ready()) {
        return;
    }
    if (tick != g.t) {
        printf("[replay] note: round %d starts on lockstep tick %u, the replay is at tick %u\n", round, (unsigned)tick, (unsigned)g.t);
    }
    b_u32(&b, g.t);
    b_u16(&b, (uint32_t)round);
    rec_event_write(PORT_VSR_ROUND, &b);
    b_free(&b);
}

void port_vs_replay_note_forfeit(int player, int why)
{
    Buf b = { 0 };

    if (g.mode != 1 || g.f == NULL || g.closed) {
        return;
    }
    b_u32(&b, note_tick());
    b_u8(&b, (uint32_t)player);
    b_u8(&b, (uint32_t)why);
    rec_event_write(PORT_VSR_FORFEIT, &b);
    b_free(&b);
}

void port_vs_replay_note_result(int round, const PortVsRoundResult* r, uint64_t hash)
{
    Buf b = { 0 };

    if (g.mode != 1 || g.f == NULL || g.closed) {
        return;
    }
    b_u32(&b, g.t);
    b_u16(&b, (uint32_t)round);
    b_u8(&b, (uint32_t)(uint8_t)r->winner);
    b_u8(&b, r->how);
    b_u8(&b, r->counted);
    b_u8(&b, r->arena);
    b_u32(&b, r->score[0]);
    b_u32(&b, r->score[1]);
    b_u64(&b, hash);
    rec_event_write(PORT_VSR_RESULT, &b);
    b_free(&b);
}

static const PortVsrHash* recent_hash(uint32_t tick)
{
    int i;

    for (i = 0; i < VSR_RECENT; i++) {
        if (g.recent[i].tick == tick && (g.recent[i].hash != 0 || g.recent[i].logic != 0)) {
            return &g.recent[i];
        }
    }
    return NULL;
}

static void parts_line(FILE* f, const char* who, const PortVsrHash* h)
{
    fprintf(f, "%s: hash %016llX = logic %016llX, HSD_Rand %08X, rand %08X, scene %d\n", who, (unsigned long long)h->hash,
            (unsigned long long)h->logic, (unsigned)h->hsd_rand, (unsigned)h->c_rand, (int)h->scene);
}

void port_vs_replay_note_desync(uint32_t tick, uint64_t mine, uint64_t theirs)
{
    Buf b = { 0 };
    const PortVsrHash* h = recent_hash(tick);
    char tmp[700];
    FILE* f;

    if (g.mode != 1 || g.f == NULL || g.closed) {
        return;
    }
    if (mine == 0 && h != NULL) {
        mine = h->hash;
    }
    report_path_of(g.path, g.report, sizeof(g.report));
    b_u32(&b, tick);
    b_u64(&b, mine);
    b_u64(&b, theirs);
    b_str8(&b, base_name(g.report));
    rec_emit_run();
    rec_event_write(PORT_VSR_DESYNC, &b);
    b_free(&b);
    /* the report: the summary, then the network layer's last 10 s of both pads and hashes */
    snprintf(tmp, sizeof(tmp), "%s.net", g.report);
    port_net_write_report(tmp);
    f = port_fopen_utf8(g.report, "w");
    if (f == NULL) {
        printf("[replay] the desync report %s could not be written\n", g.report);
        g.report[0] = '\0';
        return;
    }
    fprintf(f, "Falsebound Kingdom online versus: desync report\n");
    fprintf(f, "replay: %s\n", base_name(g.path));
    fprintf(f, "build %s; this side: %s (%s), the other: %s\n\n", PORT_VERSION_STRING, g.names[g.my_side], g.my_side ? "guest" : "host",
            g.names[g.my_side ^ 1]);
    fprintf(f, "The games went out of step at tick %u.\n", (unsigned)tick);
    if (theirs != 0) {
        fprintf(f, "this side's state hash  %016llX\nthe other side's        %016llX\n", (unsigned long long)mine, (unsigned long long)theirs);
    } else {
        fprintf(f, "The other game found the difference (it sent its goodbye with the tick); this side's state hash %016llX.\n",
                (unsigned long long)mine);
    }
    if (h != NULL) {
        parts_line(f, "this side's parts", h);
    }
    {
        /* the last tick both agreed on: the hash before it in this side's list */
        const PortVsrHash* before = tick >= PORT_NET_HASH_INTERVAL ? recent_hash(tick - PORT_NET_HASH_INTERVAL) : NULL;

        if (before != NULL) {
            fprintf(f, "the check before it (tick %u) was equal on both\n", (unsigned)before->tick);
        }
    }
    fprintf(f, "\nThe other side's parts are in its own report, or in a playback of its replay (--replay <its file>).\n\n");
    {
        FILE* n = port_fopen_utf8(tmp, "r");

        if (n != NULL) {
            char line[512];

            while (fgets(line, sizeof(line), n) != NULL) {
                fputs(line, f);
            }
            fclose(n);
            SDL_RemovePath(tmp);
        }
    }
    fclose(f);
    printf("[replay] desync report written: %s\n", g.report);
}

static void series_text(const PortVsStatus* st, char* out, size_t size)
{
    const PortVsSeries* s = st->series;
    const char* n0 = st->session != NULL ? st->session->player[0].name : "player 1";
    const char* n1 = st->session != NULL ? st->session->player[1].name : "player 2";
    const char* n[2] = { n0, n1 };

    if (s == NULL) {
        snprintf(out, size, "not finished");
    } else if (s->outcome == PORT_VS_WON && s->winner >= 0) {
        snprintf(out, size, "%s wins %d-%d", n[s->winner], s->wins[s->winner], s->wins[s->winner ^ 1]);
    } else if (s->outcome == PORT_VS_FORFEIT && s->winner >= 0 && s->forfeit >= 0) {
        snprintf(out, size, "%s wins: %s %s", n[s->winner], n[s->forfeit], port_vs_gone_text(port_vs_forfeit_reason()));
    } else if (s->outcome == PORT_VS_DRAWN) {
        snprintf(out, size, "Drawn %d-%d", s->wins[0], s->wins[1]);
    } else {
        snprintf(out, size, "not finished");
    }
}

static void rec_frame(void)
{
    PortVsStatus st;

    if (g.mode != 1 || g.f == NULL || g.closed) {
        return;
    }
    if (!port_net_lockstep_active()) {
        if (!g.netend_noted) {
            PortNetStatus ns;
            Buf b = { 0 };

            port_net_get_status(&ns);
            b_u32(&b, g.t);
            b_u8(&b, (uint32_t)ns.end);
            b_str8(&b, ns.error);
            rec_emit_run();
            rec_event_write(PORT_VSR_NETEND, &b);
            b_free(&b);
            g.netend_noted = 1;
            printf("[replay] the lockstep ended at tick %u (%s)\n", (unsigned)g.t, ns.error);
        }
        port_vs_status(&st);
        if (st.phase != PORT_VS_BATTLE && st.phase != PORT_VS_STARTING) {
            port_vs_replay_stop("the lockstep ended");
        }
    }
}

/* ---- playback ------------------------------------------------------------------------------------------------------------------- */

static void play_shot(const char* tag)
{
    char path[600];

    if (g.shots[0] == '\0') {
        return;
    }
    snprintf(path, sizeof(path), "%s/replay_%02d_%s.png", g.shots, ++g.shot_n, tag);
    if (port_screenshot_png(path)) {
        printf("[replay] screenshot %s\n", path);
    }
}

static void finish(void)
{
    char line[400];

    if (g.phase == PORT_VSR_DONE) {
        return;
    }
    g.phase = PORT_VSR_DONE;
    g.ok = !g.diff && !g.result_diff && g.rounds_ok == g.file.rounds;
    if (g.diff) {
        snprintf(line, sizeof(line), "The replay differs at tick %u: recorded %016llX, this playback %016llX.", (unsigned)g.diff_tick,
                 (unsigned long long)g.diff_rec, (unsigned long long)g.diff_mine);
    } else if (g.result_diff) {
        snprintf(line, sizeof(line), "%s", g.result_text);
    } else if (g.rounds_ok != g.file.rounds) {
        snprintf(line, sizeof(line), "The replay has %d round results; this playback reached %d.", g.file.rounds, g.rounds_ok);
    } else {
        snprintf(line, sizeof(line), "replay OK: %d rounds, %d hash checks equal", g.rounds_ok, g.hash_checks);
    }
    if (!g.file.ended || g.file.truncated) {
        snprintf(g.text, sizeof(g.text), "%s (the recording stops early, at tick %u)", line, (unsigned)g.file.ticks);
    } else {
        snprintf(g.text, sizeof(g.text), "%s", line);
    }
    printf("[replay] %s\n", g.text);
    if (g.diff) {
        printf("[replay]   recorded: logic %016llX, HSD_Rand %08X, rand %08X, scene %d\n", (unsigned long long)g.diff_rec_parts.logic,
               (unsigned)g.diff_rec_parts.hsd_rand, (unsigned)g.diff_rec_parts.c_rand, (int)g.diff_rec_parts.scene);
        printf("[replay]   playback: logic %016llX, HSD_Rand %08X, rand %08X, scene %d\n", (unsigned long long)g.diff_mine_parts.logic,
               (unsigned)g.diff_mine_parts.hsd_rand, (unsigned)g.diff_mine_parts.c_rand, (int)g.diff_mine_parts.scene);
    }
    port_ff_test_force(-1);
    port_menu_open_tab("versus");
    g.shot_at_frame = (uint64_t)g_port_game_frame + 20;
    if (g.quit_at_end && g.shots[0] == '\0') {
        g.quit = 1;
        g.exit_code = g.ok ? 0 : 4;
    }
}

static void refuse(const char* fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(g.text, sizeof(g.text), fmt, ap);
    va_end(ap);
    g.phase = PORT_VSR_REFUSED;
    printf("[replay] refused: %s\n", g.text);
    port_menu_open_tab("versus");
    g.shot_at_frame = (uint64_t)g_port_game_frame + 30;
    if (g.quit_at_end && g.shots[0] == '\0') {
        g.quit = 1;
        g.exit_code = 2;
    }
}

static void obs_round_over(int round, const PortVsRoundResult* r)
{
    PortStateHash h;
    uint64_t hash;

    port_state_hash_get(&h);
    hash = h.logic ^ ((uint64_t)h.hsd_rand << 32 | h.c_rand); /* the lobby's result hash (port_vs_online.c, obs_round_over) */
    while (g.xi < g.file.events && g.file.ev[g.xi].type != PORT_VSR_RESULT) {
        g.xi++;
    }
    if (g.xi >= g.file.events) {
        if (!g.result_diff) {
            g.result_diff = 1;
            snprintf(g.result_text, sizeof(g.result_text), "Round %d ended in this playback, but the replay has no result for it.", round);
        }
        return;
    }
    {
        const PortVsrEvent* e = &g.file.ev[g.xi++];

        if (e->result.winner == r->winner && e->result.how == r->how && e->result.counted == r->counted &&
            e->result.score[0] == r->score[0] && e->result.score[1] == r->score[1] && e->hash == hash) {
            g.rounds_ok++;
            printf("[replay] round %d: the same result as recorded (winner %d, %u-%u) and state hash %016llX\n", round, r->winner,
                   (unsigned)r->score[0], (unsigned)r->score[1], (unsigned long long)hash);
        } else if (!g.result_diff) {
            g.result_diff = 1;
            snprintf(g.result_text, sizeof(g.result_text),
                     "Round %d's result differs: recorded winner %d, %u-%u, hash %016llX; this playback winner %d, %u-%u, hash %016llX.", round,
                     e->result.winner, (unsigned)e->result.score[0], (unsigned)e->result.score[1], (unsigned long long)e->hash, r->winner,
                     (unsigned)r->score[0], (unsigned)r->score[1], (unsigned long long)hash);
            printf("[replay] %s\n", g.result_text);
        }
    }
}

static int obs_series_over(void)
{
    return 0;
}

static const PortVsObserver k_observer = { NULL, obs_round_over, obs_series_over };

static int g_cli;
static int g_cli_quit;
static const char* g_cli_shots;

int port_vs_replay_parse_arg(int argc, char** argv, int* i)
{
    if (strcmp(argv[*i], "--replay") == 0) {
        if (*i + 1 >= argc) {
            fprintf(stderr, "--replay needs a file\n");
            return -1;
        }
        snprintf(g.play_path, sizeof(g.play_path), "%s", argv[++*i]);
        g_cli = 1;
        return 1;
    }
    if (strcmp(argv[*i], "--replay-quit") == 0) {
        g_cli_quit = 1;
        return 1;
    }
    if (strcmp(argv[*i], "--replay-shots") == 0) {
        if (*i + 1 >= argc) {
            fprintf(stderr, "--replay-shots needs a folder\n");
            return -1;
        }
        g_cli_shots = argv[++*i];
        return 1;
    }
    return 0;
}

int port_vs_replay_cli_active(void)
{
    return g_cli;
}

int port_vs_replay_begin_process(char* err, int errlen)
{
    PortVsSession s;
    char why[400];
    const char* env;

    if (!g_cli) {
        return 1;
    }
    g.mode = 2;
    g.quit_at_end = g_cli_quit;
    if (g_cli_shots != NULL) {
        snprintf(g.shots, sizeof(g.shots), "%s", g_cli_shots);
        SDL_CreateDirectory(g.shots);
    }
    env = getenv("PORT_REPLAY_START_FRAME");
    g.start_frame = env != NULL ? atoi(env) : 0;
    env = getenv("PORT_REPLAY_FF");
    g.ff = env != NULL && atoi(env) != 0;
    /* the boot of the session process (port_vso_begin_process): a placeholder the replay's first record replaces */
    port_vs_session_default(&s);
    if (!port_vs_team_parse("1@30; 1@30, 8@30, 3@30", &s.player[0].team, err, errlen) ||
        !port_vs_team_parse("2@30; 4@30, 5@30, 6@30", &s.player[1].team, err, errlen)) {
        return 0;
    }
    s.player[0].controller = PORT_VS_COMPUTER;
    s.player[1].controller = PORT_VS_COMPUTER;
    if (!port_vs_begin(&s, 0, err, errlen)) {
        return 0;
    }
    port_vs_set_observer(&k_observer);
    port_vs_set_local_side(0); /* watched from the host's side; side s reads port s */
    port_cheats_lock("off while a replay plays");
    g.locks_held = 1;
    printf("[replay] playback of %s\n", g.play_path);
    if (!port_vsr_load(g.play_path, &g.file, why, (int)sizeof(why))) {
        refuse("%s", why);
        return 1;
    }
    g.loaded = 1;
    printf("[replay] %s vs %s, recorded by the %s, build %s; %u ticks, %d round results, %d hash checks%s\n", g.file.name[0],
           g.file.name[1], g.file.side ? "guest" : "host", g.file.build, (unsigned)g.file.ticks, g.file.rounds, g.file.hashes,
           g.file.ended ? "" : " (no end record: the recording stopped early)");
    if (strcmp(g.file.build, PORT_VERSION_STRING) != 0) {
        refuse("This replay was recorded with another build of the game (%s); this is build %s. A replay plays back only on the build that "
               "recorded it.",
               g.file.build, PORT_VERSION_STRING);
        return 1;
    }
    if (g.file.manifest == NULL) {
        refuse("The replay file has no game check, so it cannot be checked against this game.");
        return 1;
    }
    g.phase = PORT_VSR_CHECKING;
    port_manifest_local_begin();
    return 1;
}

int port_vs_replay_playing(void)
{
    return g.mode == 2;
}

int port_vs_replay_quit_requested(void)
{
    return g.quit;
}

int port_vs_replay_exit_code(void)
{
    return g.exit_code;
}

static void apply_stage(const PortVsrEvent* e)
{
    char err[300];
    int p;

    if (e->new_series) {
        PortVsSession s;

        if (e->text == NULL || !port_vs_session_parse(e->text, &s, err, (int)sizeof(err)) || !port_vs_restart(&s, err, (int)sizeof(err))) {
            printf("[replay] stage %d could not be applied: %s\n", e->stage, err);
            return;
        }
    } else {
        for (p = 0; p < 2; p++) {
            if ((e->may & (1u << p)) && !port_vs_set_team(p, &e->team[p], err, (int)sizeof(err))) {
                printf("[replay] stage %d: player %d's team change was refused: %s\n", e->stage, p + 1, err);
            }
        }
        port_vs_set_round_seed(e->seed);
    }
    printf("[replay] stage %d applied before tick %u: seed %08X\n", e->stage, (unsigned)g.pt, (unsigned)e->seed);
}

/* The events up to this tick: `in_tick` 0 at the top of the pass (session records, forfeits), 1 inside the tick (round starts). */
static void walk(int in_tick)
{
    while (g.ei < g.file.events) {
        const PortVsrEvent* e = &g.file.ev[g.ei];

        if (e->tick > g.pt) {
            break;
        }
        if (e->type == PORT_VSR_ROUND) {
            if (!in_tick) {
                break;
            }
            if (port_vs_request_round()) {
                g.round = e->stage;
                printf("[replay] round %d starts at tick %u%s\n", e->stage, (unsigned)g.pt, e->tick != g.pt ? " (late)" : "");
            } else {
                printf("[replay] tick %u: round %d could not start (the versus core is not ready)\n", (unsigned)g.pt, e->stage);
            }
        } else if (e->type == PORT_VSR_STAGE || e->type == PORT_VSR_FORFEIT) {
            if (in_tick) {
                break;
            }
            if (e->type == PORT_VSR_STAGE) {
                apply_stage(e);
            } else {
                printf("[replay] tick %u: player %d forfeits (%s)\n", (unsigned)g.pt, e->player + 1, port_vs_gone_text(e->why));
                port_vs_forfeit_why(e->player, e->why);
            }
        }
        g.ei++;
    }
}

static void play_frame(void)
{
    PortVsStatus st;

    if (g.phase == PORT_VSR_CHECKING) {
        const PortManifest* mine = NULL;
        float progress = 0.0f;
        char msg[300];
        int r = port_manifest_local_poll(&mine, &progress, msg, sizeof(msg));

        if (r < 0) {
            refuse("This game's check could not be made: %s", msg);
        } else if (r > 0) {
            PortManifest theirs;
            PortManifestDiff* diff = (PortManifestDiff*)calloc(1, sizeof(PortManifestDiff));
            char why[200];

            memset(&theirs, 0, sizeof(theirs));
            if (diff == NULL) {
                refuse("out of memory");
            } else if (!port_manifest_parse(g.file.manifest, g.file.manifest_len, &theirs, why, sizeof(why))) {
                refuse("The replay's game check is damaged: %s", why);
            } else {
                port_manifest_compare(mine, &theirs, "the replay", diff);
                if (!diff->same) {
                    int i;

                    for (i = 0; i < diff->n; i++) {
                        printf("[replay]   %s: %s\n", port_manifest_area_name(diff->line[i].area), diff->line[i].text);
                    }
                    refuse("This replay was recorded with another game: %s A replay plays back only with the same program, disc, mods and "
                           "settings.",
                           diff->n > 0 ? diff->line[0].text : "");
                } else {
                    printf("[replay] the game check: the same game as the recording\n");
                    g.phase = PORT_VSR_WAITING;
                }
            }
            port_manifest_free(&theirs);
            free(diff);
        }
    }
    if (g.phase == PORT_VSR_WAITING) {
        port_vs_status(&st);
        if (st.phase == PORT_VS_READY && st.can_start && g_port_game_frame >= g.start_frame) {
            g.phase = PORT_VSR_PLAYING;
            g.pt = 0;
            printf("[replay] playing from boot frame %d (the recording's tick 0 was at its frame %u)\n", g_port_game_frame,
                   (unsigned)g.file.boot_frame);
            if (g.ff) {
                port_ff_test_force(1);
            }
        }
    }
    if (g.phase == PORT_VSR_PLAYING) {
        walk(0);
    }
    if (g.shot_at_frame != 0 && (uint64_t)g_port_game_frame >= g.shot_at_frame) {
        g.shot_at_frame = 0;
        if (g.phase == PORT_VSR_REFUSED) {
            play_shot("refused");
        } else if (g.phase == PORT_VSR_DONE) {
            play_shot("end");
        }
        if (g.quit_at_end) {
            g.quit = 1;
            g.exit_code = g.phase == PORT_VSR_REFUSED ? 2 : g.ok ? 0 : 4;
        }
    }
}

void port_vs_replay_frame(void)
{
    if (g.mode == 1) {
        rec_frame();
    } else if (g.mode == 2) {
        play_frame();
    }
}

static s32 replay_skip_results(void)
{
    return 1;
}

/* A playback answers battle_skip_results_hook as the recorded session did (its HOOKS record): normally the same build gives the same
 * answer by itself; if not (the hook depends on something only the session process had), the playback's answer is put in for this
 * battle and the hook given back after it. */
static void play_hooks(void)
{
    if (g_sys.cur_scene != SCENE_BATTLE) {
        g.hooks_checked = 0;
        if (g.hook_overridden) {
            if (battle_skip_results_hook == replay_skip_results || battle_skip_results_hook == NULL) {
                battle_skip_results_hook = g.hook_saved;
            }
            g.hook_overridden = 0;
        }
        return;
    }
    if (g.hooks_checked) {
        return;
    }
    g.hooks_checked = 1;
    while (g.hk < g.file.events && g.file.ev[g.hk].type != PORT_VSR_HOOKS) {
        g.hk++;
    }
    if (g.hk >= g.file.events) {
        return; /* recorded before the hook existed: nothing set it then */
    }
    {
        const PortVsrEvent* e = &g.file.ev[g.hk++];
        int live = battle_skip_results_hook != NULL && battle_skip_results_hook() != 0;

        if (live != (e->why != 0)) {
            g.hook_saved = battle_skip_results_hook;
            battle_skip_results_hook = e->why ? replay_skip_results : NULL;
            g.hook_overridden = 1;
            printf("[replay] round %d: battle_skip_results_hook answers %d as recorded (this playback's own answer was %d)\n", e->stage,
                   e->why != 0, live);
        } else {
            printf("[replay] round %d: battle_skip_results_hook answers %d, as recorded\n", e->stage, live);
        }
    }
}

void port_vs_replay_tick(void)
{
    if (g.mode == 1) {
        rec_ready();
        g.in_tick = 1;
    } else if (g.mode == 2 && g.phase == PORT_VSR_PLAYING) {
        walk(1);
        play_hooks();
    }
}

static int pad_same(const PortNetPad* a, const PortNetPad* b)
{
    return a->button == b->button && a->stick_x == b->stick_x && a->stick_y == b->stick_y && a->sub_x == b->sub_x && a->sub_y == b->sub_y &&
           a->trig_l == b->trig_l && a->trig_r == b->trig_r && a->analog_a == b->analog_a && a->analog_b == b->analog_b &&
           a->err == b->err && a->clamp == b->clamp;
}

static void hash_now(PortVsrHash* h, uint32_t tick)
{
    PortStateHash s;

    port_state_hash_get(&s);
    h->tick = tick;
    h->hash = port_vso_state_hash();
    h->logic = s.logic;
    h->hsd_rand = s.hsd_rand;
    h->c_rand = s.c_rand;
    h->scene = g_sys.cur_scene;
    h->lockstep = (uint8_t)port_net_lockstep_active();
}

static void rec_tick_end(void)
{
    const PortNetPad* pads;

    if (g.mode != 1 || g.f == NULL || g.closed) {
        g.in_tick = 0;
        return;
    }
    if (port_net_lockstep_active()) {
        PortNetStatus ns;

        port_net_get_status(&ns);
        if (ns.tick != g.t) {
            printf("[replay] note: the replay's tick %u is not the lockstep's %u\n", (unsigned)g.t, (unsigned)ns.tick);
        }
    }
    pads = g.cur_set ? g.cur : g.last; /* a tick without a read: the pads do not matter; the last ones compress best */
    if (g.run_on && pad_same(&pads[0], &g.run.pad[0]) && pad_same(&pads[1], &g.run.pad[1]) && g.run.count < 0xFFFF) {
        g.run.count++;
    } else {
        rec_emit_run();
        g.run.first = g.t;
        g.run.count = 1;
        g.run.pad[0] = pads[0];
        g.run.pad[1] = pads[1];
        g.run_on = 1;
    }
    g.last[0] = pads[0];
    g.last[1] = pads[1];
    g.cur_set = 0;
    if ((g.t + 1) % PORT_NET_HASH_INTERVAL == 0) {
        PortVsrHash* h = &g.recent[(g.t / PORT_NET_HASH_INTERVAL) % VSR_RECENT];
        Buf b = { 0 };

        hash_now(h, g.t);
        rec_emit_run();
        b_u32(&b, h->tick);
        b_u64(&b, h->hash);
        b_u64(&b, h->logic);
        b_u32(&b, h->hsd_rand);
        b_u32(&b, h->c_rand);
        b_u32(&b, (uint32_t)h->scene);
        b_u8(&b, h->lockstep);
        rec_write(PORT_VSR_HASH, &b);
        b_free(&b);
        rec_flush();
    }
    {
        PortVsStatus st;

        port_vs_status(&st);
        if (g_sys.cur_scene == SCENE_BATTLE && !g.hooks_noted) {
            /* battle_skip_results_hook (lane OV6's) changes the battle's end (no experience windows, no level-up rolls): the playback
             * must answer it as this session did */
            Buf b = { 0 };
            int set = battle_skip_results_hook != NULL;

            b_u32(&b, g.t);
            b_u16(&b, st.round);
            b_u8(&b, set && battle_skip_results_hook() != 0);
            b_u8(&b, (uint32_t)set);
            rec_event_write(PORT_VSR_HOOKS, &b);
            b_free(&b);
            g.hooks_noted = 1;
        } else if (g_sys.cur_scene != SCENE_BATTLE) {
            g.hooks_noted = 0;
        }
        if (st.phase == PORT_VS_OVER && g.last_core_phase != PORT_VS_OVER) {
            Buf b = { 0 };
            char line[120];

            series_text(&st, line, sizeof(line));
            b_u32(&b, g.t);
            b_u8(&b, st.series != NULL ? st.series->outcome : 0);
            b_u8(&b, (uint32_t)(uint8_t)(st.series != NULL ? st.series->winner : -1));
            b_u8(&b, (uint32_t)(uint8_t)(st.series != NULL ? st.series->forfeit : -1));
            b_u8(&b, st.series != NULL ? st.series->wins[0] : 0);
            b_u8(&b, st.series != NULL ? st.series->wins[1] : 0);
            b_u8(&b, (uint32_t)port_vs_forfeit_reason());
            b_str8(&b, line);
            rec_event_write(PORT_VSR_SERIES, &b);
            b_free(&b);
        }
        g.last_core_phase = st.phase;
    }
    g.t++;
    g.in_tick = 0;
}

static void play_tick_end(void)
{
    if (g.phase != PORT_VSR_PLAYING) {
        return;
    }
    while (g.hi < g.file.hashes && g.file.hash[g.hi].tick < g.pt) {
        g.hi++;
    }
    if (g.hi < g.file.hashes && g.file.hash[g.hi].tick == g.pt) {
        const PortVsrHash* rec = &g.file.hash[g.hi++];
        PortVsrHash mine;

        hash_now(&mine, g.pt);
        if (mine.hash == rec->hash) {
            if (!g.diff) {
                g.hash_checks++;
            }
        } else if (!g.diff) {
            g.diff = 1;
            g.diff_tick = g.pt;
            g.diff_rec = rec->hash;
            g.diff_mine = mine.hash;
            g.diff_rec_parts = *rec;
            g.diff_mine_parts = mine;
            printf("[replay] tick %u: the state hash differs: recorded %016llX, this playback %016llX\n", (unsigned)g.pt,
                   (unsigned long long)rec->hash, (unsigned long long)mine.hash);
            if (g.quit_at_end) {
                finish();
                return;
            }
        }
    }
    if (g.shots[0] != '\0' && !g.shot_battle_done && g_sys.cur_scene == SCENE_BATTLE && g.round >= 1) {
        static uint32_t battle_from;

        if (battle_from == 0) {
            battle_from = g.pt;
        } else if (g.pt - battle_from == 600) {
            port_menu_set_open(0);
            play_shot("battle");
            g.shot_battle_done = 1;
        }
    }
    g.pt++;
    if (g.pt >= g.file.ticks) {
        finish();
    }
}

void port_vs_replay_tick_end(void)
{
    if (g.mode == 1) {
        rec_tick_end();
    } else if (g.mode == 2) {
        play_tick_end();
    }
}

void port_vs_replay_note_lockstep_pads(const PortNetPad pads[2])
{
    if (!rec_ready() || g.cur_set) {
        return;
    }
    g.cur[0] = pads[0];
    g.cur[1] = pads[1];
    g.cur_set = 1;
}

int port_vs_replay_pads(PortNetPad pads[2])
{
    if (g.mode == 1) {
        if (g.f != NULL && !g.closed && !g.cur_set) {
            /* after the lockstep: this PC's own pads, in side order (the guest's controller drives side 1) */
            g.cur[0] = g.my_side == 1 ? pads[1] : pads[0];
            g.cur[1] = g.my_side == 1 ? pads[0] : pads[1];
            g.cur_set = 1;
        }
        return 0;
    }
    if (g.mode != 2) {
        return 0;
    }
    if (g.phase == PORT_VSR_PLAYING && g.pt < g.file.ticks) {
        while (g.ri < g.file.runs && g.pt >= g.file.run[g.ri].first + g.file.run[g.ri].count) {
            g.ri++;
        }
        if (g.ri < g.file.runs && g.pt >= g.file.run[g.ri].first) {
            pads[0] = g.file.run[g.ri].pad[0];
            pads[1] = g.file.run[g.ri].pad[1];
            return 1;
        }
    }
    /* before tick 0 and after the end: neutral pads (the viewer's own controller does not reach the game) */
    {
        int i;

        for (i = 0; i < 2; i++) {
            int8_t err = pads[i].err;
            uint8_t clamp = pads[i].clamp;

            memset(&pads[i], 0, sizeof(pads[i]));
            pads[i].err = err;
            pads[i].clamp = clamp;
        }
    }
    return 1;
}

void port_vs_replay_shutdown(void)
{
    port_vs_replay_stop("the program was closed");
    if (g.locks_held) {
        port_cheats_unlock();
        g.locks_held = 0;
    }
    port_ff_test_force(-1);
    if (g.loaded) {
        port_vsr_free(&g.file);
        g.loaded = 0;
    }
    free(g.manifest);
    g.manifest = NULL;
}

/* ---- the tab -------------------------------------------------------------------------------------------------------------------- */

void port_vs_replay_view(PortVsrView* v)
{
    memset(v, 0, sizeof(*v));
    if (g.mode == 1) {
        v->phase = g.f != NULL ? PORT_VSR_RECORDING : g.closed && g.path[0] != '\0' ? PORT_VSR_RECORDED : PORT_VSR_OFF;
        snprintf(v->path, sizeof(v->path), "%s", g.path);
        snprintf(v->report, sizeof(v->report), "%s", g.report);
        v->saved = g.saved;
        snprintf(v->names[0], sizeof(v->names[0]), "%s", g.names[0]);
        snprintf(v->names[1], sizeof(v->names[1]), "%s", g.names[1]);
        if (g.start_time != 0) {
            date_text(g.start_time, v->date, sizeof(v->date), 0);
        }
        v->tick = g.t;
        return;
    }
    if (g.mode != 2) {
        return;
    }
    v->phase = g.phase;
    snprintf(v->path, sizeof(v->path), "%s", g.play_path);
    snprintf(v->text, sizeof(v->text), "%s", g.text);
    v->ok = g.ok;
    if (g.loaded) {
        snprintf(v->names[0], sizeof(v->names[0]), "%s", g.file.name[0]);
        snprintf(v->names[1], sizeof(v->names[1]), "%s", g.file.name[1]);
        date_text(g.file.start_time, v->date, sizeof(v->date), 0);
        v->ticks = g.file.ticks;
        v->rounds = g.file.rounds;
    }
    v->tick = g.pt;
    v->hash_checks = g.hash_checks;
    v->rounds_ok = g.rounds_ok;
    v->round = g.round;
}

static int move_file(const char* from, const char* to)
{
    return SDL_RenamePath(from, to);
}

int port_vs_replay_save(char* err, int errlen)
{
    char dir[640], to[800], rto[800];
    int reopen;

    if (g.mode != 1 || g.path[0] == '\0') {
        say(err, errlen, "There is no replay of this session.");
        return 0;
    }
    if (g.saved) {
        return 1;
    }
    saved_dir(dir, sizeof(dir));
    if (!SDL_CreateDirectory(dir)) {
        say(err, errlen, "The folder %s could not be made.", dir);
        return 0;
    }
    snprintf(to, sizeof(to), "%s/%s", dir, base_name(g.path));
    reopen = g.f != NULL;
    if (reopen) {
        rec_emit_run(); /* the pads so far: a run left open goes on in the moved file */
        fclose(g.f);
        g.f = NULL;
    }
    if (!move_file(g.path, to)) {
        say(err, errlen, "The replay could not be moved to %s.", dir);
        if (reopen) {
            g.f = port_fopen_utf8(g.path, "ab");
        }
        return 0;
    }
    if (g.report[0] != '\0') {
        report_path_of(to, rto, sizeof(rto));
        if (move_file(g.report, rto)) {
            snprintf(g.report, sizeof(g.report), "%s", rto);
        }
    }
    snprintf(g.path, sizeof(g.path), "%s", to);
    g.saved = 1;
    if (reopen) {
        g.f = port_fopen_utf8(g.path, "ab");
        if (g.f == NULL) {
            printf("[replay] the saved replay could not be reopened: the recording stops here\n");
            g.closed = 1;
        }
    }
    printf("[replay] replay saved: %s\n", g.path);
    return 1;
}

static int entry_cmp(const void* a, const void* b)
{
    const PortVsrEntry* x = (const PortVsrEntry*)a;
    const PortVsrEntry* y = (const PortVsrEntry*)b;

    return strcmp(y->file, x->file); /* names start with the date: newest first */
}

static void list_into(const char* dir, int saved, PortVsrEntry* out, int max, int* n)
{
    NameList l;
    int i;

    list_dir(dir, &l);
    for (i = 0; i < l.n && *n < max; i++) {
        PortVsrEntry* e = &out[*n];
        PortVsrFile f;
        char err[300];
        SDL_PathInfo info;

        memset(e, 0, sizeof(*e));
        snprintf(e->path, sizeof(e->path), "%s/%s", dir, l.name[i]);
        snprintf(e->file, sizeof(e->file), "%s", l.name[i]);
        e->saved = saved;
        if (SDL_GetPathInfo(e->path, &info)) {
            e->bytes = (long long)info.size;
        }
        if (!port_vsr_load(e->path, &f, err, (int)sizeof(err))) {
            e->damaged = 1;
            snprintf(e->result, sizeof(e->result), "%s", err);
        } else {
            snprintf(e->names[0], sizeof(e->names[0]), "%s", f.name[0]);
            snprintf(e->names[1], sizeof(e->names[1]), "%s", f.name[1]);
            date_text(f.start_time, e->date, sizeof(e->date), 0);
            snprintf(e->build, sizeof(e->build), "%s", f.build);
            e->same_build = strcmp(f.build, PORT_VERSION_STRING) == 0;
            int k;
            const PortVsrEvent* desync = NULL;

            for (k = 0; k < f.events; k++) {
                if (f.ev[k].type == PORT_VSR_DESYNC) {
                    desync = &f.ev[k];
                }
            }
            if (f.series_line[0] != '\0') {
                snprintf(e->result, sizeof(e->result), "%s", f.series_line);
            } else if (desync != NULL) {
                snprintf(e->result, sizeof(e->result), "out of step at tick %u (desync report)", (unsigned)desync->tick);
            } else if (f.ended) {
                snprintf(e->result, sizeof(e->result), "not finished (%s)", f.end_why);
            } else {
                snprintf(e->result, sizeof(e->result), "not finished (the recording stopped)");
            }
            port_vsr_free(&f);
        }
        (*n)++;
    }
    free(l.name);
}

int port_vs_replay_list(PortVsrEntry* out, int max)
{
    char dir[640];
    int n = 0;

    saved_dir(dir, sizeof(dir));
    list_into(dir, 1, out, max, &n);
    list_into(port_vs_replay_dir(), 0, out, max, &n);
    if (n > 1) {
        qsort(out, (size_t)n, sizeof(out[0]), entry_cmp);
    }
    return n;
}

int port_vs_replay_delete(const char* path)
{
    char rp[800];

    if (g.mode == 1 && g.f != NULL && strcmp(path, g.path) == 0) {
        return 0; /* the replay being recorded */
    }
    report_path_of(path, rp, sizeof(rp));
    if (!SDL_RemovePath(path)) {
        return 0;
    }
    if (file_exists(rp)) {
        SDL_RemovePath(rp);
    }
    printf("[replay] deleted %s\n", path);
    return 1;
}

void port_vs_replay_watch(const char* path)
{
    port_relaunch_set_replay(path);
    port_relaunch_request(PORT_RELAUNCH_REPLAY);
    g.quit = 1;
    printf("[replay] watching %s: the program starts again\n", path);
}

void port_vs_replay_back_to_game(void)
{
    port_relaunch_request(PORT_RELAUNCH_NORMAL);
    g.quit = 1;
}

/* ---- self test -------------------------------------------------------------------------------------------------------------------- */

static void st_record(Buf* f, int type, const Buf* b)
{
    uint8_t h[3] = { (uint8_t)type, (uint8_t)b->n, (uint8_t)(b->n >> 8) };
    uint32_t crc = port_vsr_crc32(port_vsr_crc32(0, h, 3), b->p, b->n);

    b_bytes(f, h, 3);
    b_bytes(f, b->p, b->n);
    b_u32(f, crc);
}

static void st_file(Buf* f, int version)
{
    uint8_t head[VSR_HEADER];
    Buf b = { 0 };
    PortNetPad a, c;
    int i;

    memset(head, 0, sizeof(head));
    memcpy(head, PORT_VSR_MAGIC, 8);
    head[8] = (uint8_t)version;
    head[10] = VSR_HEADER;
    b_bytes(f, head, sizeof(head));
    b_u8(&b, 1);
    b_u8(&b, 3);
    b_u16(&b, 2);
    b_u32(&b, 1234);
    b_u64(&b, 1762000000ull);
    b_str8(&b, "testbuild");
    b_str8(&b, "Alice");
    b_str8(&b, "Bob");
    st_record(f, PORT_VSR_INFO, &b);
    b.n = 0;
    b_bytes(&b, "manifest text", 13);
    st_record(f, PORT_VSR_MANIFEST, &b);
    b.n = 0;
    b_u32(&b, 0);
    b_u16(&b, 1);
    b_u8(&b, 0);
    b_u32(&b, 0xABCD1234u);
    b_u8(&b, 2);
    b_str8(&b, "2@30; 4@30, 5@30+9, 6@30");
    st_record(f, PORT_VSR_STAGE, &b);
    b.n = 0;
    b_u32(&b, 0);
    b_u16(&b, 1);
    st_record(f, PORT_VSR_ROUND, &b);
    memset(&a, 0, sizeof(a));
    c = a;
    c.button = 0x100;
    c.stick_x = -5;
    c.err = -1;
    c.clamp = 2;
    for (i = 0; i < 3; i++) {
        b.n = 0;
        b_u32(&b, (uint32_t)(i * 30));
        b_u16(&b, 30);
        b_pad(&b, i == 1 ? &c : &a);
        b_pad(&b, &a);
        st_record(f, PORT_VSR_PADS, &b);
        b.n = 0;
        b_u32(&b, (uint32_t)(i * 30 + 29));
        b_u64(&b, 0x1111222233334444ull + (uint64_t)i);
        b_u64(&b, 0x55ull);
        b_u32(&b, 6);
        b_u32(&b, 7);
        b_u32(&b, 3);
        b_u8(&b, 1);
        st_record(f, PORT_VSR_HASH, &b);
    }
    b.n = 0;
    b_u32(&b, 80);
    b_u16(&b, 1);
    b_u8(&b, 1);
    b_u8(&b, PORT_VS_HOW_SCORE);
    b_u8(&b, 1);
    b_u8(&b, 3);
    b_u32(&b, 4528);
    b_u32(&b, 6022);
    b_u64(&b, 0xB8E47EB1EF390AEDull);
    st_record(f, PORT_VSR_RESULT, &b);
    b.n = 0;
    b_u32(&b, 85);
    b_u8(&b, 1);
    b_u8(&b, 1);
    b_u8(&b, 0);
    b_u8(&b, 0);
    b_u8(&b, 1);
    b_u8(&b, 0);
    b_str8(&b, "Bob wins 1-0");
    st_record(f, PORT_VSR_SERIES, &b);
    b.n = 0;
    b_u8(&b, 0x77); /* a record type this program does not know: skipped */
    st_record(f, 0x7F, &b);
    b.n = 0;
    b_u32(&b, 90);
    b_str8(&b, "the lockstep ended");
    st_record(f, PORT_VSR_END, &b);
    b_free(&b);
}

int port_selftest_vs_replay(void)
{
    int failures = 0;
    Buf f = { 0 };
    PortVsrFile r;
    char err[300];
    int ok;

#define RCHECK(c, what)                                                                                                                \
    do {                                                                                                                               \
        int ok_ = (c);                                                                                                                 \
        printf("[selftest] %s %s\n", ok_ ? "PASS" : "FAIL", what);                                                                     \
        failures += !ok_;                                                                                                              \
    } while (0)

    RCHECK(port_vsr_crc32(0, "123456789", 9) == 0xCBF43926u, "replay: CRC-32 is zlib's (\"123456789\" = CBF43926)");
    st_file(&f, PORT_VSR_FORMAT);
    ok = port_vsr_parse(f.p, f.n, &r, err, (int)sizeof(err));
    RCHECK(ok && r.side == 1 && r.delay == 3 && r.boot_frame == 1234 && strcmp(r.build, "testbuild") == 0 && strcmp(r.name[0], "Alice") == 0 &&
               strcmp(r.name[1], "Bob") == 0 && r.manifest_len == 13,
           "replay: the description and the game check read back");
    RCHECK(ok && r.runs == 3 && r.ticks == 90 && r.run[1].first == 30 && r.run[1].pad[0].button == 0x100 && r.run[1].pad[0].stick_x == -5 &&
               r.run[1].pad[0].err == -1 && r.run[1].pad[0].clamp == 2 && r.hashes == 3 && r.hash[2].tick == 89 &&
               r.hash[2].hash == 0x1111222233334446ull,
           "replay: the pad runs and the hashes read back (90 ticks in 3 runs, every field of a pad)");
    RCHECK(ok && r.events == 4 && r.ev[0].type == PORT_VSR_STAGE && !r.ev[0].new_series && r.ev[0].may == 2 &&
               r.ev[0].team[1].monster[2].id == 6 && r.ev[0].seed == 0xABCD1234u && r.ev[1].type == PORT_VSR_ROUND && r.rounds == 1 &&
               r.ev[2].result.score[1] == 6022 && r.ev[2].hash == 0xB8E47EB1EF390AEDull && strcmp(r.series_line, "Bob wins 1-0") == 0 &&
               r.ended && r.end_ticks == 90 && !r.truncated,
           "replay: the stage, round, result, series and end records read back; an unknown record is skipped");
    if (ok) {
        port_vsr_free(&r);
    }
    {
        /* a crash: the file stops inside its last record */
        ok = port_vsr_parse(f.p, f.n - 5, &r, err, (int)sizeof(err));
        RCHECK(ok && r.truncated && !r.ended && r.ticks == 90, "replay: a file cut inside its last record plays up to there (truncated)");
        if (ok) {
            port_vsr_free(&r);
        }
    }
    {
        uint8_t* bad = (uint8_t*)malloc(f.n);

        memcpy(bad, f.p, f.n);
        bad[VSR_HEADER + 10] ^= 0x40; /* a byte inside the first record */
        ok = port_vsr_parse(bad, f.n, &r, err, (int)sizeof(err));
        RCHECK(!ok && strstr(err, "damaged") != NULL, "replay: a changed byte fails the record's check (damaged)");
        memcpy(bad, f.p, f.n);
        bad[3] = 'X';
        ok = port_vsr_parse(bad, f.n, &r, err, (int)sizeof(err));
        RCHECK(!ok && strstr(err, "not a replay") != NULL, "replay: another file is not a replay");
        free(bad);
    }
    {
        Buf f2 = { 0 };

        st_file(&f2, PORT_VSR_FORMAT + 1);
        ok = port_vsr_parse(f2.p, f2.n, &r, err, (int)sizeof(err));
        RCHECK(!ok && strstr(err, "format 2") != NULL && strstr(err, "newer") != NULL, "replay: another format version is refused with a sentence");
        b_free(&f2);
    }
    {
        /* the inputs must cover every tick: a gap is damage */
        Buf g2 = { 0 };
        Buf b = { 0 };
        uint8_t head[VSR_HEADER];
        PortNetPad a;

        memset(head, 0, sizeof(head));
        memset(&a, 0, sizeof(a));
        memcpy(head, PORT_VSR_MAGIC, 8);
        head[8] = PORT_VSR_FORMAT;
        head[10] = VSR_HEADER;
        b_bytes(&g2, head, sizeof(head));
        b_u8(&b, 0);
        b_u8(&b, 3);
        b_u16(&b, 2);
        b_u32(&b, 0);
        b_u64(&b, 0);
        b_str8(&b, "x");
        b_str8(&b, "A");
        b_str8(&b, "B");
        st_record(&g2, PORT_VSR_INFO, &b);
        b.n = 0;
        b_u32(&b, 0);
        b_u16(&b, 10);
        b_pad(&b, &a);
        b_pad(&b, &a);
        st_record(&g2, PORT_VSR_PADS, &b);
        b.n = 0;
        b_u32(&b, 20);
        b_u16(&b, 10);
        b_pad(&b, &a);
        b_pad(&b, &a);
        st_record(&g2, PORT_VSR_PADS, &b);
        ok = port_vsr_parse(g2.p, g2.n, &r, err, (int)sizeof(err));
        RCHECK(!ok && strstr(err, "jump from tick 10 to tick 20") != NULL, "replay: a gap in the inputs is damage");
        b_free(&b);
        b_free(&g2);
    }
    {
        /* the writer's record form is the reader's: one record through rec_write into a scratch file */
        char path[700];
        FILE* save_f = g.f;
        int save_records = g.records;
        PortVsrFile rf;

        char tmp[400];

        if (!port_fs_temp_dir(tmp, sizeof(tmp))) {
            tmp[0] = '\0';
        }
        snprintf(path, sizeof(path), "%syugioh_fk_selftest_replay_%u%s", tmp, (unsigned)time(NULL), PORT_VSR_EXT);
        g.f = port_fopen_utf8(path, "wb");
        ok = 0;
        if (g.f != NULL) {
            uint8_t head[VSR_HEADER];
            Buf b = { 0 };

            memset(head, 0, sizeof(head));
            memcpy(head, PORT_VSR_MAGIC, 8);
            head[8] = PORT_VSR_FORMAT;
            head[10] = VSR_HEADER;
            fwrite(head, 1, sizeof(head), g.f);
            b_u8(&b, 0);
            b_u8(&b, 2);
            b_u16(&b, 2);
            b_u32(&b, 7);
            b_u64(&b, 5);
            b_str8(&b, PORT_VERSION_STRING);
            b_str8(&b, "Host");
            b_str8(&b, "Guest");
            rec_write(PORT_VSR_INFO, &b);
            b_free(&b);
            fclose(g.f);
            ok = port_vsr_load(path, &rf, err, (int)sizeof(err));
            if (ok) {
                ok = rf.boot_frame == 7 && strcmp(rf.build, PORT_VERSION_STRING) == 0 && strcmp(rf.name[1], "Guest") == 0;
                port_vsr_free(&rf);
            }
            SDL_RemovePath(path);
        }
        g.f = save_f;
        g.records = save_records;
        RCHECK(ok, "replay: a record written by the recorder reads back from a file");
    }
    {
        char a[300], b2[300];

        report_path_of("x/2026-11-03 10-00-00 A vs B.fkreplay", a, sizeof(a));
        file_part(b2, sizeof(b2), "Al/ice:*");
        RCHECK(strcmp(a, "x/2026-11-03 10-00-00 A vs B.desync.txt") == 0 && strcmp(b2, "Al_ice__") == 0,
               "replay: the desync report sits next to the replay; names are made safe for a file name");
    }
    b_free(&f);
    return failures;
}
