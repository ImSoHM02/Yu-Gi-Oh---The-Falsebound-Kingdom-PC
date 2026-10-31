/*
 * Data mods, stage 2: reading a mod's data folder, merging the mods' edits, installing them. See port_mods_data.h and
 * port/docs/mods.md.
 */
#include "port_mods_data.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>

#include "port_data_tables.h"
#include "port_dol_data.h"
#include "file_convert.h"
#include "port_events.h"
#include "port_missions.h"
#include "port_mods.h"
#include "port_mods_fs.h"
#include "port_mods_validate.h"
#include "port_monsters.h"
#include "port_props.h"
#include "port_stages.h"
#include "port_arena_check.h"
#include "port_arenas.h"
#include "port_fx_skin.h"
#include "port_text.h"
#include "port_toml.h"

#define MAX_DATA_FILES 64
#define MAX_FILE_BYTES (8u << 20)
#define MAX_PROBLEMS_PER_FILE 8

struct PortModData {
    PortDataEditList edits;
    int field_edits, text_edits;
    /* the mod's own view of the arena table (port_arena_check.h): what its terrain, scripts and duels are judged by; arena_own[a]: the
     * mod gives arena a (19 or a new arena) its camera (a donor or cursor masks), so the set may fall back to its masks */
    PortArenaView arena_view;
    uint8_t arena_own[PORT_ARENA_IDS];
    /* arena_touch[a]: the mod has an entry for arena a (19 and up); judge_view: arena_view with the arenas of the mods it requires
     * (port/docs/new-arenas.md, "Arenas of required mods"), what its files are judged by */
    uint8_t arena_touch[PORT_ARENA_IDS];
    PortArenaView judge_view;
};

static void* xalloc(size_t n)
{
    void* p = calloc(1, n > 0 ? n : 1);

    if (p == NULL) {
        fprintf(stderr, "[mods] out of memory\n");
        abort();
    }
    return p;
}

static void note(PortModDataMsgFn msg, void* user, int level, const char* fmt, ...)
{
    char text[480];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    if (msg != NULL) {
        msg(user, level, text);
    }
}

/* ---- scanning a data folder ----------------------------------------------------------------------------------------- */

typedef struct NameList {
    char names[MAX_DATA_FILES][96];
    int n;
    int too_many;
    int skipped;
    char skipped_first[96];
    char events[96]; /* events.bin, when the folder has one */
} NameList;

static int ends_with_ci(const char* s, const char* suffix)
{
    size_t n = strlen(s), m = strlen(suffix), i;

    if (n < m) {
        return 0;
    }
    for (i = 0; i < m; i++) {
        if (tolower((unsigned char)s[n - m + i]) != tolower((unsigned char)suffix[i])) {
            return 0;
        }
    }
    return 1;
}

static SDL_EnumerationResult SDLCALL list_cb(void* ud, const char* dirname, const char* fname)
{
    NameList* l = (NameList*)ud;
    (void)dirname;

    if (fname[0] == '.' || fname[0] == '_') {
        return SDL_ENUM_CONTINUE;
    }
    if (ends_with_ci(fname, "events.bin") && strlen(fname) == 10) {
        snprintf(l->events, sizeof(l->events), "%s", fname);
        return SDL_ENUM_CONTINUE;
    }
    if (!ends_with_ci(fname, ".toml")) {
        if (l->skipped == 0) {
            snprintf(l->skipped_first, sizeof(l->skipped_first), "%s", fname);
        }
        l->skipped++;
        return SDL_ENUM_CONTINUE;
    }
    if (strlen(fname) >= sizeof(l->names[0])) {
        l->skipped++;
        return SDL_ENUM_CONTINUE;
    }
    if (l->n >= MAX_DATA_FILES) {
        l->too_many = 1;
        return SDL_ENUM_CONTINUE;
    }
    snprintf(l->names[l->n++], sizeof(l->names[0]), "%s", fname);
    return SDL_ENUM_CONTINUE;
}

static int name_cmp(const void* a, const void* b)
{
    const char* x = (const char*)a;
    const char* y = (const char*)b;

    for (; *x != '\0' && *y != '\0'; x++, y++) {
        int d = tolower((unsigned char)*x) - tolower((unsigned char)*y);

        if (d != 0) {
            return d;
        }
    }
    return tolower((unsigned char)*x) - tolower((unsigned char)*y);
}

/* data/events.bin: a replacement block of event scripts, checked by the player's own rules (port_events_check). */
static void scan_events(const char* dir, const char* dir_canon, const char* name, PortModData* d, PortModDataMsgFn msg, void* user)
{
    char full[900], canon[900], why[320];
    SDL_PathInfo info;
    size_t n = 0;
    void* bytes;
    PortEventsInfo ei;
    PortDataEdit* e;

    snprintf(full, sizeof(full), "%s/%s", dir, name);
    if (!SDL_GetPathInfo(full, &info) || info.type != SDL_PATHTYPE_FILE) {
        return;
    }
    if (!port_fs_canonical(full, canon, sizeof(canon)) || !port_fs_within(dir_canon, canon)) {
        note(msg, user, 2, "data/%s: a link that leaves the data folder", name);
        return;
    }
    if (info.size > PORT_EVT_FILE_MAX) {
        note(msg, user, 2, "data/%s: %llu bytes; the tables and the commands take at most %d", name, (unsigned long long)info.size,
             PORT_EVT_FILE_MAX);
        return;
    }
    bytes = SDL_LoadFile(full, &n);
    if (bytes == NULL) {
        note(msg, user, 2, "data/%s: cannot read the file", name);
        return;
    }
    if (!port_events_check((const uint8_t*)bytes, n, &ei, why, sizeof(why))) {
        note(msg, user, 2, "data/%s: refused event scripts: %s", name, why);
        SDL_free(bytes);
        return;
    }
    if (d->edits.n >= d->edits.cap) {
        d->edits.cap = d->edits.cap ? d->edits.cap * 2 : 32;
        d->edits.v = (PortDataEdit*)realloc(d->edits.v, (size_t)d->edits.cap * sizeof(PortDataEdit));
        if (d->edits.v == NULL) {
            abort();
        }
    }
    e = &d->edits.v[d->edits.n++];
    memset(e, 0, sizeof(*e));
    e->kind = PORT_EDIT_EVENTS;
    snprintf(e->key, sizeof(e->key), "events");
    snprintf(e->file, sizeof(e->file), "%s", name);
    e->blob = (uint8_t*)xalloc(n);
    memcpy(e->blob, bytes, n);
    e->blob_size = n;
    SDL_free(bytes);
    note(msg, user, 0, "data/%s: %u commands, %u bytes of commands, %u call(s)", name, (unsigned)ei.commands, (unsigned)ei.code_bytes, (unsigned)ei.calls);
}

/*
 * A new monster's own model or picture (`model = "..."`, `picture = "..."`): a path inside the mod's folder, checked like a record of
 * Model/MONSTER.MRG (an HSD archive of at most 0x80000 bytes, the record's room) or Texture/PICTURE.MRG (a TPL of at most 0x1240 bytes).
 * Returns 1 and puts the host path into the edit's text and the size into ivalue, or 0 (a refusal went to msg).
 */
static int check_record_file(const char* mod_canon, const char* mod_dir, PortDataEdit* e, int model, size_t room, const char* archive,
                             PortModDataMsgFn msg, void* user)
{
    char full[900], canon[900];
    SDL_PathInfo info;
    PortRecordCheck chk;
    size_t n = 0;
    void* bytes;

    if (!port_mods_rel_path_ok(e->text)) {
        note(msg, user, 2, "data/%s line %d: %s: \"%s\" is not a usable path inside the mod's folder", e->file, e->line, e->key, e->text);
        return 0;
    }
    snprintf(full, sizeof(full), "%s/%s", mod_dir, e->text);
    if (!SDL_GetPathInfo(full, &info) || info.type != SDL_PATHTYPE_FILE) {
        note(msg, user, 2, "data/%s line %d: %s: the file %s does not exist", e->file, e->line, e->key, e->text);
        return 0;
    }
    if (!port_fs_canonical(full, canon, sizeof(canon)) || !port_fs_within(mod_canon, canon)) {
        note(msg, user, 2, "data/%s line %d: %s: %s is a link that leaves the mod's folder", e->file, e->line, e->key, e->text);
        return 0;
    }
    if (info.size == 0 || info.size > room) {
        note(msg, user, 2, "data/%s line %d: %s: %s has %llu bytes; a %s record holds 1 to %u", e->file, e->line, e->key, e->text,
             (unsigned long long)info.size, archive, (unsigned)room);
        return 0;
    }
    bytes = SDL_LoadFile(full, &n);
    if (bytes == NULL) {
        note(msg, user, 2, "data/%s line %d: %s: cannot read %s", e->file, e->line, e->key, e->text);
        return 0;
    }
    if (model) {
        port_mods_check_hsd((const uint8_t*)bytes, n, room, &chk);
    } else {
        port_mods_check_tpl((const uint8_t*)bytes, n, room, &chk);
    }
    SDL_free(bytes);
    if (!chk.ok) {
        note(msg, user, 2, "data/%s line %d: %s: refused %s: %s", e->file, e->line, e->key, e->text, chk.text);
        return 0;
    }
    if (chk.warning) {
        note(msg, user, 1, "data/%s line %d: %s: %s: %s", e->file, e->line, e->key, e->text, chk.text);
    }
    free(e->text);
    e->text = (char*)xalloc(strlen(canon) + 1);
    memcpy(e->text, canon, strlen(canon) + 1);
    e->ivalue = (int64_t)n;
    return 1;
}

static int check_newmon_file(const char* mod_canon, const char* mod_dir, PortDataEdit* e, PortModDataMsgFn msg, void* user)
{
    const int model = e->mon_attr == PORT_NEWMON_ATTR_MODEL;

    return check_record_file(mod_canon, mod_dir, e, model, model ? 0x80000u : 0x1240u, model ? "Model/MONSTER.MRG" : "Texture/PICTURE.MRG", msg,
                             user);
}

/*
 * A scenery piece of a new stage (`scenery.<n> = "..."`, port_stages.h): a file of the mod, checked like a record of a scene archive (an
 * HSD archive that fits the scene buffer), or a reference to a piece of a disc archive ("local:<stage>:<piece>", "battle:<arena>:<piece>"),
 * whose size the game's own offset tables give. Returns 1 (text = the canonical host path or the reference as written, ivalue = the size)
 * or 0 (a refusal went to msg).
 */
static int check_stage_piece(const char* mod_canon, const char* mod_dir, PortDataEdit* e, PortModDataMsgFn msg, void* user)
{
    if (strncmp(e->text, "local:", 6) == 0 || strncmp(e->text, "battle:", 7) == 0) {
        char path[32], why[200];
        uint32_t off, size;

        if (!port_stages_parse_ref(e->text, path, sizeof(path), &off, &size, why, sizeof(why))) {
            note(msg, user, 2, "data/%s line %d: %s: %s", e->file, e->line, e->key, why);
            return 0;
        }
        e->ivalue = size;
        return 1;
    }
    return check_record_file(mod_canon, mod_dir, e, 1, PORT_STAGE_SCENE_ROOM, e->kind == PORT_EDIT_NEWARENA ? "Model/BATTLEnn.MRG scenery" : "Model/LOCALnn.MRG scenery",
                             msg, user);
}

/*
 * A new mission's script (`[mission.<story>.<n>] script = "..."`, port/docs/new-missions.md): a path inside the mod's folder, exactly the
 * size of a mission script (0x4130 bytes, MissionScript: the loader converts it by that layout, as a whole-file override of y01.lsc).
 * Returns 1 and puts the host path into the edit's text and the size into `blob_size`, or 0 (a refusal went to msg).
 */
static int check_mission_script(const char* mod_canon, const char* mod_dir, PortDataEdit* e, PortModDataMsgFn msg, void* user)
{
    char full[900], canon[900];
    SDL_PathInfo info;

    if (!port_mods_rel_path_ok(e->text)) {
        note(msg, user, 2, "data/%s line %d: %s: \"%s\" is not a usable path inside the mod's folder", e->file, e->line, e->key, e->text);
        return 0;
    }
    snprintf(full, sizeof(full), "%s/%s", mod_dir, e->text);
    if (!SDL_GetPathInfo(full, &info) || info.type != SDL_PATHTYPE_FILE) {
        note(msg, user, 2, "data/%s line %d: %s: the file %s does not exist", e->file, e->line, e->key, e->text);
        return 0;
    }
    if (!port_fs_canonical(full, canon, sizeof(canon)) || !port_fs_within(mod_canon, canon)) {
        note(msg, user, 2, "data/%s line %d: %s: %s is a link that leaves the mod's folder", e->file, e->line, e->key, e->text);
        return 0;
    }
    if (info.size != PORT_LSC_SIZE) {
        note(msg, user, 2, "data/%s line %d: %s: %s has %llu bytes; a mission script has exactly %u (0x%X)", e->file, e->line, e->key, e->text,
             (unsigned long long)info.size, (unsigned)PORT_LSC_SIZE, (unsigned)PORT_LSC_SIZE);
        return 0;
    }
    {
        /* a new mission has no retail script to compare with: every engagement must name an arena a battle can use (port_arena_check.h) */
        size_t n = 0;
        uint8_t* bytes = (uint8_t*)SDL_LoadFile(canon, &n);
        char why[560];
        int bad = 0;

        if (bytes == NULL || n != PORT_LSC_SIZE) {
            SDL_free(bytes);
            note(msg, user, 2, "data/%s line %d: %s: cannot read %s", e->file, e->line, e->key, e->text);
            return 0;
        }
        bad = port_arena_check_script(bytes, n, why, sizeof(why));
        SDL_free(bytes);
        if (bad > 0) {
            note(msg, user, 2, "data/%s line %d: %s: %s: %d engagement command%s cannot start a battle; the first is %s", e->file, e->line, e->key,
                 e->text, bad, bad == 1 ? "" : "s", why);
            return 0;
        }
    }
    {
        /* the mission's default key (port/docs/new-missions.md, "Mission keys"): "<mod folder>/<script path>", lower case, '/' */
        const char* folder = mod_dir;
        const char* p;
        size_t k;

        for (p = mod_dir; *p != '\0'; p++) {
            if ((*p == '/' || *p == '\\') && p[1] != '\0') {
                folder = p + 1;
            }
        }
        snprintf(e->mission_key, sizeof(e->mission_key), "%s/%s", folder, e->text);
        for (k = 0; e->mission_key[k] != '\0'; k++) {
            char c = e->mission_key[k];

            e->mission_key[k] = c == '\\' ? '/' : (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
        }
        if (k > 0 && e->mission_key[k - 1] == '/') {
            e->mission_key[k - 1] = '\0';
        }
    }
    free(e->text);
    e->text = (char*)xalloc(strlen(canon) + 1);
    memcpy(e->text, canon, strlen(canon) + 1);
    e->blob_size = (size_t)info.size;
    return 1;
}

/*
 * A picture of an effect skin (`texture.<n> = "..."`, mods stage 3b): a PNG inside the mod's folder, at most PORT_FX_SKIN_FILE_MAX bytes,
 * width and height powers of two from 4 to 1024. It is decoded and encoded as the GX texture now, so a bad file is refused with its line
 * and installing the set reads nothing. Returns 1 (the edit's blob holds the texture, ivalue = width << 16 | height, text the host path)
 * or 0 (a refusal went to msg).
 */
static int check_skin_picture(const char* mod_canon, const char* mod_dir, PortDataEdit* e, PortModDataMsgFn msg, void* user)
{
    char full[900], canon[900], err[200];
    SDL_PathInfo info;
    size_t n = 0;
    void* bytes;
    uint8_t* gx = NULL;
    size_t gx_size = 0;
    int w = 0, h = 0, ok;

    if (!port_mods_rel_path_ok(e->text)) {
        note(msg, user, 2, "data/%s line %d: %s: \"%s\" is not a usable path inside the mod's folder", e->file, e->line, e->key, e->text);
        return 0;
    }
    snprintf(full, sizeof(full), "%s/%s", mod_dir, e->text);
    if (!SDL_GetPathInfo(full, &info) || info.type != SDL_PATHTYPE_FILE) {
        note(msg, user, 2, "data/%s line %d: %s: the file %s does not exist", e->file, e->line, e->key, e->text);
        return 0;
    }
    if (!port_fs_canonical(full, canon, sizeof(canon)) || !port_fs_within(mod_canon, canon)) {
        note(msg, user, 2, "data/%s line %d: %s: %s is a link that leaves the mod's folder", e->file, e->line, e->key, e->text);
        return 0;
    }
    if (info.size == 0 || info.size > PORT_FX_SKIN_FILE_MAX) {
        note(msg, user, 2, "data/%s line %d: %s: %s has %llu bytes; a skin picture may have 1 to %u", e->file, e->line, e->key, e->text,
             (unsigned long long)info.size, (unsigned)PORT_FX_SKIN_FILE_MAX);
        return 0;
    }
    bytes = SDL_LoadFile(full, &n);
    if (bytes == NULL) {
        note(msg, user, 2, "data/%s line %d: %s: cannot read %s", e->file, e->line, e->key, e->text);
        return 0;
    }
    ok = port_fx_skin_encode_png(bytes, n, &gx, &gx_size, &w, &h, err, sizeof(err));
    SDL_free(bytes);
    if (!ok) {
        note(msg, user, 2, "data/%s line %d: %s: refused %s: %s", e->file, e->line, e->key, e->text, err);
        return 0;
    }
    free(e->text);
    e->text = (char*)xalloc(strlen(canon) + 1);
    memcpy(e->text, canon, strlen(canon) + 1);
    e->blob = (uint8_t*)xalloc(gx_size);
    memcpy(e->blob, gx, gx_size);
    e->blob_size = gx_size;
    e->ivalue = ((int64_t)w << 16) | h;
    free(gx);
    return 1;
}

/* An edit of one of the camera cursor masks of `arena` (port_arena_check.h), with its index in *which. */
static int arena_mask_edit(const PortDataEdit* e, int arena, int* which)
{
    return e->kind == PORT_EDIT_FIELD && e->mon_key[0] == '\0' && e->stage_id == 0 && port_arena_mask_target(e->target, which) == arena;
}

/* A new arena's donor edit (`[new_arena.<a>] donor = n`): the arena starts as a copy of retail arena n, its camera included. */
static int arena_donor_edit(const PortDataEdit* e, int arena)
{
    return e->kind == PORT_EDIT_NEWARENA && e->arena_id == arena && e->arena_attr == PORT_NEWARENA_ATTR_DONOR;
}

/* A new arena's `like = n`: the retail arena whose camera start column (and other arena tests) it takes. */
static int arena_like_edit(const PortDataEdit* e, int arena)
{
    return e->kind == PORT_EDIT_NEWARENA && e->arena_id == arena && e->arena_attr == PORT_NEWARENA_ATTR_LIKE;
}

/*
 * The mod's own view of the arena table (port_arena_check.h): the camera cursor masks of the arenas this mod changes, taken in the mod's
 * order over the masks the arena starts with (the disc's; for arena 19 or a new arena with a donor, the donor's; for a new arena without
 * one, none). An arena whose masks would then hang every battle in it, and are not the ones it starts with, loses all of the mod's mask
 * edits (with `refuse`, the edits are dropped and the refusal goes to msg). A new arena exists in the view when the mod has an entry
 * for it. own[a] says the mod gives arena 19 or a new arena its camera (a donor or masks).
 */
static void arena_view_of(PortDataEditList* edits, PortArenaView* v, uint8_t* own, uint8_t* touch, int refuse, PortModDataMsgFn msg, void* user)
{
    int a, i, k, which;

    port_arena_view_disc(v);
    memset(own, 0, PORT_ARENA_IDS);
    memset(touch, 0, PORT_ARENA_IDS);
    for (a = 0; a < PORT_ARENA_IDS; a++) {
        uint16_t m[PORT_ARENA_MASKS], base[PORT_ARENA_MASKS];
        char why[400], keeps[80];
        int first = -1, donor = -1, like = -1, defines = 0;

        for (i = 0; i < edits->n; i++) {
            if (a >= PORT_ARENA_NEW_FIRST && edits->v[i].arena_id == a) {
                defines = 1;
            }
            if (arena_donor_edit(&edits->v[i], a)) {
                donor = (int)edits->v[i].ivalue;
            }
            if (arena_like_edit(&edits->v[i], a)) {
                like = (int)edits->v[i].ivalue;
            }
        }
        if (defines) {
            v->like[a] = (uint8_t)(like >= 0 ? like : donor >= 0 ? donor : 19); /* as port_dataset_plan_arenas */
        }
        if (donor >= 0) {
            if (!port_arena_disc_masks(donor, base)) {
                return; /* no disc table: nothing to compare with */
            }
            snprintf(keeps, sizeof(keeps), "the masks of its donor, arena %d", donor);
        } else if (a < PORT_ARENA_COUNT) {
            if (!port_arena_disc_masks(a, base)) {
                return;
            }
            snprintf(keeps, sizeof(keeps), "the disc's masks");
        } else {
            memset(base, 0, sizeof(base));
            snprintf(keeps, sizeof(keeps), "no camera position, so nothing may name it");
        }
        memcpy(m, base, sizeof(m));
        for (i = 0; i < edits->n; i++) {
            if (arena_mask_edit(&edits->v[i], a, &which)) {
                m[which] = (uint16_t)edits->v[i].ivalue;
                if (first < 0) {
                    first = i;
                }
            }
        }
        if (a >= PORT_ARENA_COUNT) {
            v->exists[a] = (uint8_t)defines;
        }
        if (a >= PORT_ARENA_NEW_FIRST && (donor >= 0 || first >= 0)) {
            own[a] = 1;
        }
        if (a >= PORT_ARENA_NEW_FIRST && (defines || donor >= 0 || first >= 0)) {
            touch[a] = 1; /* the mod's own entry: never taken from a mod it requires */
        }
        if (first >= 0 && memcmp(m, base, sizeof(m)) != 0 && !port_arena_masks_ok(v->like[a], m, why, sizeof(why))) {
            if (refuse) {
                note(msg, user, 2,
                     "data/%s line %d: %s.%d: refused cursor masks (cursor_mask = [0x%X, 0x%X, 0x%X], cursor_mask_b = 0x%X, cursor_mask_c = 0x%X): "
                     "%s: every battle in arena %d would hang; the arena keeps %s",
                     edits->v[first].file, edits->v[first].line, edits->v[first].arena_id != 0 ? "new_arena" : "arena", a, m[0], m[1], m[2], m[3],
                     m[4], why, a, keeps);
                for (i = k = 0; i < edits->n; i++) {
                    if (arena_mask_edit(&edits->v[i], a, &which)) {
                        free(edits->v[i].text);
                        free(edits->v[i].codes);
                        free(edits->v[i].blob);
                        continue;
                    }
                    edits->v[k++] = edits->v[i];
                }
                edits->n = k;
            }
            memcpy(m, base, sizeof(m));
            if (donor < 0 && a >= PORT_ARENA_NEW_FIRST) {
                own[a] = 0;
            }
        }
        memcpy(v->masks[a], m, sizeof(m));
    }
}

static void check_arena_masks(PortModData* d, PortModDataMsgFn msg, void* user)
{
    arena_view_of(&d->edits, &d->arena_view, d->arena_own, d->arena_touch, 1, msg, user);
}

/*
 * Before the mod's entries are checked: its own view of the arena table from its arena entries alone ([arena.N] and [new_arena.N] in
 * any of its files), so that a duel's scene_arg or a new mission's script that names an arena the mod repairs or adds is judged by it,
 * whatever the order of the files. Problems are reported by the real pass.
 */
static void arena_prepass(const char* dir, const char* dir_canon, const NameList* names, PortArenaView* v, uint8_t* own, uint8_t* touch)
{
    PortDataEditList tmp;
    int i, e;

    memset(&tmp, 0, sizeof(tmp));
    for (i = 0; i < names->n; i++) {
        char full[900], canon[900], err[320];
        SDL_PathInfo info;
        PortToml doc;

        size_t n = 0;
        char* text;
        int parsed;

        snprintf(full, sizeof(full), "%s/%s", dir, names->names[i]);
        if (!SDL_GetPathInfo(full, &info) || info.type != SDL_PATHTYPE_FILE || info.size > MAX_FILE_BYTES || !port_fs_canonical(full, canon, sizeof(canon)) ||
            !port_fs_within(dir_canon, canon) || (text = (char*)SDL_LoadFile(full, &n)) == NULL) {
            continue;
        }
        /* only a file with an [arena.N] or [new_arena.N] table can hold arena entries: the others are not parsed (the scan reads every
         * mod's files once more for this when mods are installed, so a big monster or text file costs a search, not a parse) */
        parsed = strstr(text, "arena") != NULL && port_toml_parse(text, n, &doc, err, sizeof(err));
        SDL_free(text);
        if (!parsed) {
            continue;
        }
        for (e = 0; e < doc.n_entries; e++) {
            const PortTomlEntry* en = &doc.entries[e];

            if (en->key[0] == '\0' || en->table == NULL || (strncmp(en->table, "arena", 5) != 0 && strncmp(en->table, "new_arena", 9) != 0)) {
                continue;
            }
            port_data_resolve(en->table, en->key, &en->value, &tmp, err, sizeof(err));
        }
        port_toml_free(&doc);
    }
    arena_view_of(&tmp, v, own, touch, 0, NULL, NULL);
    port_data_edits_free(&tmp);
}

/* The data folder's .toml files, sorted; NULL when the mod has no data folder (or it leaves the mod's folder, with `msg`). */
static NameList* list_data_dir(const char* mod_dir, char* dir, size_t dir_size, char* mod_canon, char* dir_canon, size_t canon_size, PortModDataMsgFn msg,
                               void* user)
{
    SDL_PathInfo info;
    NameList* names;

    snprintf(dir, dir_size, "%s/data", mod_dir);
    if (!SDL_GetPathInfo(dir, &info) || info.type != SDL_PATHTYPE_DIRECTORY) {
        return NULL;
    }
    if (!port_fs_canonical(mod_dir, mod_canon, canon_size) || !port_fs_canonical(dir, dir_canon, canon_size) || !port_fs_within(mod_canon, dir_canon)) {
        note(msg, user, 2, "data: the data folder is a link that leaves the mod's folder");
        return NULL;
    }
    names = (NameList*)xalloc(sizeof(*names));
    SDL_EnumerateDirectory(dir, list_cb, names);
    qsort(names->names, (size_t)names->n, sizeof(names->names[0]), name_cmp);
    return names;
}

int port_moddata_arena_prepass(const char* mod_dir, PortArenaView* v, uint8_t touch[])
{
    char dir[700], mod_canon[700], dir_canon[700];
    uint8_t own[PORT_ARENA_IDS];
    NameList* names = list_data_dir(mod_dir, dir, sizeof(dir), mod_canon, dir_canon, sizeof(dir_canon), NULL, NULL);

    if (names == NULL) {
        port_arena_view_disc(v);
        memset(touch, 0, PORT_ARENA_IDS);
        return 0;
    }
    arena_prepass(dir, dir_canon, names, v, own, touch);
    free(names);
    return 1;
}

PortModData* port_moddata_scan(const char* mod_dir, const PortArenaView* req, PortModDataMsgFn msg, void* user)
{
    char dir[700];
    char mod_canon[700], dir_canon[700];
    SDL_PathInfo info;
    NameList* names;
    PortModData* d;
    int i;

    names = list_data_dir(mod_dir, dir, sizeof(dir), mod_canon, dir_canon, sizeof(dir_canon), msg, user);
    if (names == NULL) {
        return NULL;
    }
    if (names->too_many) {
        note(msg, user, 1, "data: more than %d .toml files: the rest are ignored", MAX_DATA_FILES);
    }
    if (names->skipped > 0) {
        note(msg, user, 0, "data: %d file(s) in the data folder are not .toml files and are ignored (for example %s)", names->skipped, names->skipped_first);
    }
    d = (PortModData*)xalloc(sizeof(*d));
    arena_prepass(dir, dir_canon, names, &d->arena_view, d->arena_own, d->arena_touch);
    d->judge_view = d->arena_view;
    port_arena_view_borrow(&d->judge_view, d->arena_touch, req);
    port_arena_view_begin(&d->judge_view); /* the mod's duels and new missions' scripts are judged by its own arenas and its required mods' */
    for (i = 0; i < names->n; i++) {
        char full[900], canon[900];
        PortToml doc;
        char err[320];
        int e, problems = 0, accepted = 0;
        int before;

        snprintf(full, sizeof(full), "%s/%s", dir, names->names[i]);
        if (!SDL_GetPathInfo(full, &info) || info.type != SDL_PATHTYPE_FILE) {
            continue;
        }
        if (!port_fs_canonical(full, canon, sizeof(canon)) || !port_fs_within(dir_canon, canon)) {
            note(msg, user, 2, "data/%s: a link that leaves the data folder", names->names[i]);
            continue;
        }
        if (!port_toml_load_file(full, MAX_FILE_BYTES, &doc, err, sizeof(err))) {
            note(msg, user, 2, "data/%s: %s", names->names[i], err);
            continue;
        }
        before = d->edits.n;
        for (e = 0; e < doc.n_entries; e++) {
            const PortTomlEntry* en = &doc.entries[e];
            int first, k;

            if (en->key[0] == '\0') {
                continue; /* a [table] header */
            }
            first = d->edits.n;
            port_arena_borrow_reset();
            if (!port_data_resolve(en->table, en->key, &en->value, &d->edits, err, sizeof(err))) {
                problems++;
                if (problems <= MAX_PROBLEMS_PER_FILE) {
                    /* an arena value's refusal names no reason of its own: the hint (the requires line) goes after it */
                    const char* hint = port_arena_last_hint();

                    note(msg, user, 2, "data/%s line %d: %s%s%s", names->names[i], en->line, err, hint[0] != '\0' ? "; " : "", hint);
                }
                continue;
            }
            for (k = first; k < d->edits.n; k++) {
                d->edits.v[k].line = en->line;
                snprintf(d->edits.v[k].file, sizeof(d->edits.v[k].file), "%s", names->names[i]);
            }
            if (d->edits.n == first + 1 && d->edits.v[first].kind == PORT_EDIT_NEWMON &&
                (d->edits.v[first].mon_attr == PORT_NEWMON_ATTR_MODEL || d->edits.v[first].mon_attr == PORT_NEWMON_ATTR_PICTURE) &&
                !check_newmon_file(mod_canon, mod_dir, &d->edits.v[first], msg, user)) {
                free(d->edits.v[first].text);
                d->edits.n = first;
                problems++;
                continue;
            }
            if (d->edits.n == first + 1 && d->edits.v[first].kind == PORT_EDIT_MISSION &&
                d->edits.v[first].mission_attr == PORT_MISSION_ATTR_SCRIPT && !check_mission_script(mod_canon, mod_dir, &d->edits.v[first], msg, user)) {
                free(d->edits.v[first].text);
                d->edits.n = first;
                problems++;
                continue;
            }
            if (d->edits.n == first + 1 &&
                ((d->edits.v[first].kind == PORT_EDIT_NEWSTAGE && d->edits.v[first].stage_attr == PORT_NEWSTAGE_ATTR_SCENERY) ||
                 (d->edits.v[first].kind == PORT_EDIT_NEWARENA && d->edits.v[first].arena_attr == PORT_NEWARENA_ATTR_SCENERY)) &&
                !check_stage_piece(mod_canon, mod_dir, &d->edits.v[first], msg, user)) {
                free(d->edits.v[first].text);
                d->edits.n = first;
                problems++;
                continue;
            }
            if (d->edits.n == first + 1 && d->edits.v[first].kind == PORT_EDIT_PROPS && d->edits.v[first].props_attr == PORT_PROPS_ATTR_ASSET) {
                char why[400];

                if (!port_props_check_asset(mod_canon, mod_dir, &d->edits.v[first], why, sizeof(why))) {
                    note(msg, user, 2, "data/%s line %d: %s: %s", d->edits.v[first].file, d->edits.v[first].line, d->edits.v[first].key, why);
                    free(d->edits.v[first].text);
                    d->edits.n = first;
                    problems++;
                    continue;
                }
            }
            if (d->edits.n == first + 1 && d->edits.v[first].kind == PORT_EDIT_SKIN && d->edits.v[first].skin_attr == PORT_SKIN_ATTR_TEXTURE &&
                !check_skin_picture(mod_canon, mod_dir, &d->edits.v[first], msg, user)) {
                free(d->edits.v[first].text);
                free(d->edits.v[first].blob);
                d->edits.n = first;
                problems++;
                continue;
            }
            {
                uint64_t borrow = port_arena_borrow_take(); /* the arenas of required mods the entry names */

                for (k = first; k < d->edits.n; k++) {
                    d->edits.v[k].arena_borrow = borrow;
                }
            }
            accepted++;
        }
        if (problems > MAX_PROBLEMS_PER_FILE) {
            note(msg, user, 2, "data/%s: %d more problem(s) not listed", names->names[i], problems - MAX_PROBLEMS_PER_FILE);
        }
        if (accepted == 0 && problems == 0) {
            note(msg, user, 1, "data/%s: the file sets nothing", names->names[i]);
        }
        port_toml_free(&doc);
        (void)before;
    }
    if (names->events[0] != '\0') {
        scan_events(dir, dir_canon, names->events, d, msg, user);
    }
    free(names);
    check_arena_masks(d, msg, user);
    port_arena_view_end();
    d->judge_view = d->arena_view; /* the masks the mod keeps, with its required mods' arenas */
    port_arena_view_borrow(&d->judge_view, d->arena_touch, req);
    for (i = 0; i < d->edits.n; i++) {
        if (d->edits.v[i].kind == PORT_EDIT_TEXT) {
            d->text_edits++;
        } else {
            d->field_edits++; /* a table member, or the event script block (one edit) */
        }
    }
    return d;
}

void port_moddata_free(PortModData* d)
{
    if (d == NULL) {
        return;
    }
    port_data_edits_free(&d->edits);
    free(d);
}

const PortArenaView* port_moddata_arena_view(const PortModData* d)
{
    return d != NULL ? &d->arena_view : NULL;
}

const PortArenaView* port_moddata_judge_view(const PortModData* d)
{
    return d != NULL ? &d->judge_view : NULL;
}

int port_moddata_borrowing(const PortModData* d, uint64_t arenas, PortModDataBorrowFn fn, void* user)
{
    int i, n = 0;

    if (d == NULL || arenas == 0) {
        return 0;
    }
    for (i = 0; i < d->edits.n; i++) {
        const PortDataEdit* e = &d->edits.v[i];
        const PortDataEdit* prev = i > 0 ? &d->edits.v[i - 1] : NULL;
        char where[240];

        if ((e->arena_borrow & arenas) == 0) {
            continue;
        }
        if (prev != NULL && prev->line == e->line && strcmp(prev->file, e->file) == 0 && prev->arena_borrow == e->arena_borrow) {
            continue; /* one entry may make several edits */
        }
        snprintf(where, sizeof(where), "data/%s line %d: %s", e->file, e->line, e->key);
        if (fn != NULL) {
            fn(user, where, e->arena_borrow & arenas);
        }
        n++;
    }
    return n;
}

void port_moddata_counts(const PortModData* d, int* field_edits, int* text_edits)
{
    *field_edits = d != NULL ? d->field_edits : 0;
    *text_edits = d != NULL ? d->text_edits : 0;
}

/* ---- the merged set ------------------------------------------------------------------------------------------------- */

typedef struct SetEdit {
    PortDataEdit e;
    int mod_pos;
    char mod_name[96];
    int live;
} SetEdit;

struct PortDataSet {
    SetEdit* v;
    int n, cap;
    int* table; /* open-addressing hash of keys -> index into v, -1 = empty */
    int table_size;
    int live_count;
    int planned;  /* the new monsters' ids are decided (port_dataset_plan_monsters) */
    int n_mons;
    PortNewMonPlan* mons; /* PORT_NEWMON_MAX entries once planned (heap: about 2 MB at the 16-bit cap) */
    int stages_planned; /* the new stages are planned (port_dataset_plan_stages) */
    int n_stages;
    PortNewStagePlan stages[PORT_STAGE_NEW_LAST - PORT_STAGE_NEW_FIRST + 1];
    int arenas_planned; /* the new arenas are planned (port_dataset_plan_arenas) */
    int n_arenas;
    PortNewArenaPlan arenas[PORT_ARENA_NEW_LAST - PORT_ARENA_NEW_FIRST + 1];
    /* per arena (19 and the new ones): the masks of the last mod that gives it its camera, which passed that mod's own check; the
     * install falls back to them when the mods' mask edits together would hang a battle (port_arena_fix_installed) */
    uint16_t arena_fallback[PORT_ARENA_IDS][PORT_ARENA_MASKS];
    uint8_t arena_fallback_has[PORT_ARENA_IDS];
    /* the arenas the set's mods make usable, over the disc's (each mod's own view): what the resolve's checks of a new stage's terrain
     * are judged by before the set is installed */
    PortArenaView view;
    int view_init;
    /* the mods' own lines (port/docs/new-missions.md, "Text renumbering"): per load-order position the first message of the mod's block
     * of 0x4000..0x7FFF (-1 = none) and its length; text_next is the first message no block holds yet */
    int text_next;
    int* text_base;
    int* text_span;
    int text_cap;
    PortPropsPlan* props; /* the props planned at the resolve (port_props.h), installed with the set */
};

PortDataSet* port_dataset_new(void)
{
    PortDataSet* s = (PortDataSet*)xalloc(sizeof(*s));
    int i;

    s->table_size = 1024;
    s->text_next = PORT_MSG_MOD_FIRST;
    s->table = (int*)xalloc((size_t)s->table_size * sizeof(int));
    for (i = 0; i < s->table_size; i++) {
        s->table[i] = -1;
    }
    return s;
}

const PortArenaView* port_dataset_arena_view(const PortDataSet* s)
{
    return s != NULL && s->view_init ? &s->view : NULL;
}

void port_dataset_free(PortDataSet* s)
{
    int i;

    if (s == NULL) {
        return;
    }
    for (i = 0; i < s->n; i++) {
        free(s->v[i].e.text);
        free(s->v[i].e.codes);
        free(s->v[i].e.blob);
    }
    free(s->v);
    free(s->mons);
    free(s->table);
    free(s->text_base);
    free(s->text_span);
    port_props_plan_free(s->props);
    free(s);
}

int port_dataset_edit_count(const PortDataSet* s)
{
    return s != NULL ? s->n : 0;
}

const PortDataEdit* port_dataset_edit(const PortDataSet* s, int i, int* mod_pos, const char** mod_name)
{
    if (s == NULL || i < 0 || i >= s->n) {
        return NULL;
    }
    if (mod_pos != NULL) {
        *mod_pos = s->v[i].mod_pos;
    }
    if (mod_name != NULL) {
        *mod_name = s->v[i].mod_name;
    }
    return &s->v[i].e;
}

void port_dataset_set_props(PortDataSet* s, PortPropsPlan* p)
{
    if (s != NULL) {
        if (s->props != p) {
            port_props_plan_free(s->props);
        }
        s->props = p;
    } else {
        port_props_plan_free(p);
    }
}

PortPropsPlan* port_dataset_props(const PortDataSet* s)
{
    return s != NULL ? s->props : NULL;
}

static uint32_t hash_key(const char* k)
{
    uint32_t h = 2166136261u;

    while (*k != '\0') {
        h = (h ^ (unsigned char)*k++) * 16777619u;
    }
    return h;
}

static int* find_slot(PortDataSet* s, const char* key)
{
    uint32_t h = hash_key(key) & (uint32_t)(s->table_size - 1);

    while (s->table[h] >= 0 && strcmp(s->v[s->table[h]].e.key, key) != 0) {
        h = (h + 1) & (uint32_t)(s->table_size - 1);
    }
    return &s->table[h];
}

static void rehash(PortDataSet* s)
{
    int i, old = s->table_size;

    free(s->table);
    s->table_size = old * 2;
    s->table = (int*)xalloc((size_t)s->table_size * sizeof(int));
    for (i = 0; i < s->table_size; i++) {
        s->table[i] = -1;
    }
    for (i = 0; i < s->n; i++) {
        *find_slot(s, s->v[i].e.key) = i;
    }
}

static void copy_edit(PortDataEdit* dst, const PortDataEdit* src)
{
    *dst = *src;
    dst->text = NULL;
    dst->codes = NULL;
    if (src->text != NULL) {
        size_t n = strlen(src->text) + 1;

        dst->text = (char*)xalloc(n);
        memcpy(dst->text, src->text, n);
    }
    if (src->codes != NULL) {
        dst->codes = (uint16_t*)xalloc((size_t)src->n_codes * sizeof(uint16_t));
        memcpy(dst->codes, src->codes, (size_t)src->n_codes * sizeof(uint16_t));
    }
    dst->blob = NULL;
    if (src->blob != NULL) {
        dst->blob = (uint8_t*)xalloc(src->blob_size);
        memcpy(dst->blob, src->blob, src->blob_size);
    }
}

static int is_local_text(const PortDataEdit* e)
{
    return e->kind == PORT_EDIT_TEXT && e->mon_key[0] == '\0' && e->ivalue >= PORT_MSG_MOD_FIRST && e->ivalue <= PORT_MSG_MOD_LAST;
}

/* Gives the mod at `mod_pos` its block of the mods' own lines: as long as its highest local id - 0x4000 + 1, after the blocks of the
 * mods before it. Returns 0 when it does not fit (its local lines are then not used). */
static int place_text_block(PortDataSet* s, const PortModData* d, const char* mod_name, int mod_pos, PortDataConflictFn conflict, void* user)
{
    int i, top = -1, span;

    if (mod_pos < 0) {
        return 0;
    }
    if (mod_pos >= s->text_cap) {
        int cap = mod_pos + 16;

        s->text_base = (int*)realloc(s->text_base, (size_t)cap * sizeof(int));
        s->text_span = (int*)realloc(s->text_span, (size_t)cap * sizeof(int));
        if (s->text_base == NULL || s->text_span == NULL) {
            abort();
        }
        for (i = s->text_cap; i < cap; i++) {
            s->text_base[i] = -1;
            s->text_span[i] = 0;
        }
        s->text_cap = cap;
    }
    for (i = 0; i < d->edits.n; i++) {
        if (is_local_text(&d->edits.v[i]) && (int)d->edits.v[i].ivalue > top) {
            top = (int)d->edits.v[i].ivalue;
        }
    }
    if (top < 0) {
        return 1; /* no lines of its own: its scripts' local ids read as the space */
    }
    span = top - PORT_MSG_MOD_FIRST + 1;
    if (s->text_next + span - 1 > PORT_MSG_MOD_LAST) {
        char line[300];

        snprintf(line, sizeof(line), "text: \"%s\" has its own lines up to 0x%X, which do not fit the room left for mods' lines (0x%X to 0x%X); "
                                     "they are not used",
                 mod_name, top, s->text_next, PORT_MSG_MOD_LAST);
        if (conflict != NULL) {
            conflict(user, line);
        }
        printf("[mods] %s\n", line);
        return 0;
    }
    s->text_base[mod_pos] = s->text_next;
    s->text_span[mod_pos] = span;
    s->text_next += span;
    if (s->text_base[mod_pos] != PORT_MSG_MOD_FIRST) {
        printf("[mods] text: \"%s\"'s own lines 0x%X..0x%X are messages 0x%X..0x%X\n", mod_name, PORT_MSG_MOD_FIRST, top, s->text_base[mod_pos],
               s->text_base[mod_pos] + span - 1);
    }
    return 1;
}

int port_dataset_text_map(const PortDataSet* s, int mod_pos, int id)
{
    if (id < PORT_MSG_MOD_FIRST || id > PORT_MSG_MOD_LAST) {
        return id;
    }
    if (s == NULL || mod_pos < 0 || mod_pos >= s->text_cap || s->text_base[mod_pos] < 0 || id - PORT_MSG_MOD_FIRST >= s->text_span[mod_pos]) {
        return 1; /* a local id the mod does not fill: the space message */
    }
    return s->text_base[mod_pos] + (id - PORT_MSG_MOD_FIRST);
}

int port_dataset_rewrite_script(const PortDataSet* s, int mod_pos, uint8_t* lsc, size_t size)
{
    int changed = 0, i;

    if (size != PORT_LSC_SIZE) {
        return 0;
    }
    /* the header's victory and defeat conditions (win_msg[3] at 0x9C, lose_msg[3] at 0xA2), then opcode 22's message (w2) */
    for (i = 0; i < 6 + 0x400; i++) {
        uint8_t* p;
        int id, to;

        if (i < 6) {
            p = lsc + 0x9C + i * 2;
        } else {
            uint8_t* c = lsc + 0x130 + (size_t)(i - 6) * 16;

            if (c[0] != 0 || c[1] != 22) {
                continue;
            }
            p = c + 2;
        }
        id = (p[0] << 8) | p[1];
        to = port_dataset_text_map(s, mod_pos, id);
        if (to != id) {
            p[0] = (uint8_t)(to >> 8);
            p[1] = (uint8_t)to;
            changed++;
        }
    }
    return changed;
}

void port_dataset_add_mod(PortDataSet* s, const PortModData* d, const char* mod_name, int mod_pos, PortDataConflictFn conflict, void* user)
{
    port_dataset_add_mod_ex(s, d, mod_name, mod_pos, 0, conflict, user);
}

void port_dataset_add_mod_ex(PortDataSet* s, const PortModData* d, const char* mod_name, int mod_pos, uint64_t drop_arenas, PortDataConflictFn conflict,
                             void* user)
{
    int i, own_text;

    if (d == NULL) {
        return;
    }
    own_text = place_text_block(s, d, mod_name, mod_pos, conflict, user);
    if (!s->view_init) {
        port_arena_view_disc(&s->view);
        s->view_init = 1;
    }
    for (i = 0; i < PORT_ARENA_IDS; i++) {
        char why[300];

        if (d->arena_own[i]) {
            memcpy(s->arena_fallback[i], d->arena_view.masks[i], sizeof(s->arena_fallback[i]));
            s->arena_fallback_has[i] = 1;
        }
        if (d->arena_view.exists[i] && port_arena_masks_ok(d->arena_view.like[i], d->arena_view.masks[i], why, sizeof(why)) &&
            !(s->view.exists[i] && port_arena_masks_ok(s->view.like[i], s->view.masks[i], why, sizeof(why)))) {
            s->view.exists[i] = 1; /* an arena this mod makes usable */
            s->view.like[i] = d->arena_view.like[i];
            memcpy(s->view.masks[i], d->arena_view.masks[i], sizeof(s->view.masks[i]));
        }
    }
    for (i = 0; i < d->edits.n; i++) {
        const PortDataEdit* e = &d->edits.v[i];
        PortDataEdit moved;
        int* slot;
        SetEdit* se;

        if ((e->arena_borrow & drop_arenas) != 0) {
            continue; /* it names an arena of a required mod that is not loaded */
        }
        if (is_local_text(e)) {
            if (!own_text) {
                continue;
            }
            moved = *e;
            moved.ivalue = port_dataset_text_map(s, mod_pos, (int)e->ivalue);
            snprintf(moved.key, sizeof(moved.key), "text.%d", (int)moved.ivalue);
            e = &moved;
        }

        if (e->kind == PORT_EDIT_PROPS) {
            /* props of several mods add up (port/docs/props.md): each mod's entries are its own, the key says whose */
            moved = *e;
            snprintf(moved.key, sizeof(moved.key), "%s#%d", e->key, mod_pos);
            e = &moved;
        }
        if (s->n * 2 >= s->table_size) {
            rehash(s);
        }
        slot = find_slot(s, e->key);
        if (*slot >= 0) {
            SetEdit* old = &s->v[*slot];
            char line[300];

            if (old->mod_pos == mod_pos) {
                snprintf(line, sizeof(line), "%s: \"%s\" sets it twice (%s line %d and %s line %d); the last is used", e->key, mod_name, old->e.file,
                         old->e.line, e->file, e->line);
            } else {
                snprintf(line, sizeof(line), "%s: \"%s\" (%s line %d) replaces \"%s\"", e->key, mod_name, e->file, e->line, old->mod_name);
            }
            if (conflict != NULL) {
                conflict(user, line);
            }
            free(old->e.text);
            free(old->e.codes);
            free(old->e.blob);
            copy_edit(&old->e, e);
            old->mod_pos = mod_pos;
            snprintf(old->mod_name, sizeof(old->mod_name), "%s", mod_name);
            continue;
        }
        if (s->n >= s->cap) {
            s->cap = s->cap ? s->cap * 2 : 256;
            s->v = (SetEdit*)realloc(s->v, (size_t)s->cap * sizeof(SetEdit));
            if (s->v == NULL) {
                abort();
            }
        }
        se = &s->v[s->n];
        memset(se, 0, sizeof(*se));
        copy_edit(&se->e, e);
        se->mod_pos = mod_pos;
        snprintf(se->mod_name, sizeof(se->mod_name), "%s", mod_name);
        *slot = s->n;
        s->n++;
    }
}

int port_dataset_wins(const PortDataSet* s, int mod_pos)
{
    int i, n = 0;

    for (i = 0; s != NULL && i < s->n; i++) {
        n += s->v[i].mod_pos == mod_pos;
    }
    return n;
}

void port_dataset_counts(const PortDataSet* s, int* field_edits, int* text_edits)
{
    int i;

    *field_edits = 0;
    *text_edits = 0;
    for (i = 0; s != NULL && i < s->n; i++) {
        if (s->v[i].e.kind == PORT_EDIT_TEXT) {
            (*text_edits)++;
        } else {
            (*field_edits)++;
        }
    }
}

void port_dataset_each(const PortDataSet* s, int kind, PortDataEachFn fn, void* user)
{
    int i;

    for (i = 0; s != NULL && i < s->n; i++) {
        if ((int)s->v[i].e.kind == kind) {
            fn(user, &s->v[i].e, s->v[i].mod_pos, s->v[i].mod_name);
        }
    }
}

int port_dataset_find_int(const PortDataSet* s, const char* key, int64_t* value)
{
    int* slot;

    if (s == NULL || s->n == 0) {
        return 0;
    }
    slot = find_slot((PortDataSet*)s, key); /* reads only */
    if (*slot < 0 || s->v[*slot].e.kind != PORT_EDIT_FIELD) {
        return 0;
    }
    *value = s->v[*slot].e.ivalue;
    return 1;
}

/* ---- new monsters: the ids of the set ------------------------------------------------------------------------------- */

/* The edit `new_monster.<key>.<member>` of the set, through the set's hash of keys (one lookup instead of a walk over every edit: the walk
 * made the plan quadratic, about 10 s at 8,000 new monsters; port/docs/monster-limit.md section 10). */
static const SetEdit* set_find(const PortDataSet* s, const char* key, const char* member)
{
    char k[sizeof(((PortDataEdit*)0)->key)];
    int* slot;

    if (s->n == 0 || snprintf(k, sizeof(k), "new_monster.%s.%s", key, member) >= (int)sizeof(k)) {
        return NULL;
    }
    slot = find_slot((PortDataSet*)s, k); /* reads only */
    return *slot >= 0 ? &s->v[*slot] : NULL;
}

static const SetEdit* newmon_attr(const PortDataSet* s, const char* key, int attr)
{
    static const char* const k_names[] = { [PORT_NEWMON_ATTR_DONOR] = "donor", [PORT_NEWMON_ATTR_ID] = "id", [PORT_NEWMON_ATTR_MODEL] = "model",
                                           [PORT_NEWMON_ATTR_PICTURE] = "picture" };
    const SetEdit* e;

    if (attr < 0 || attr >= (int)(sizeof(k_names) / sizeof(k_names[0])) || k_names[attr] == NULL) {
        return NULL;
    }
    e = set_find(s, key, k_names[attr]);
    return e != NULL && e->e.kind == PORT_EDIT_NEWMON && e->e.mon_attr == attr ? e : NULL;
}

int port_dataset_monster_card(const PortDataSet* s, const char* key)
{
    const SetEdit* e = s != NULL ? set_find(s, key, "card_number") : NULL;

    return e != NULL && e->e.kind == PORT_EDIT_FIELD ? (int)e->e.ivalue : -1;
}

int port_dataset_plan_monsters(PortDataSet* s, PortDataNoteFn msg, void* user)
{
    unsigned char* taken;
    char line[400];
    int pass, i, j, next_free = 0;

    if (s == NULL) {
        return 0;
    }
    if (s->planned) {
        return s->n_mons;
    }
    s->planned = 1;
    s->n_mons = 0;
    taken = (unsigned char*)xalloc(PORT_NEWMON_MAX);
    if (s->mons == NULL) {
        s->mons = (PortNewMonPlan*)xalloc((size_t)PORT_NEWMON_MAX * sizeof(PortNewMonPlan));
    }
    for (j = 0; j < PORT_NEWMON_MAX; j++) {
        taken[j] = !port_monsters_id_usable(PORT_NEWMON_FIRST + j); /* the reserved ids are never given */
    }
    for (pass = 0; pass < 2; pass++) {
        for (i = 0; i < s->n; i++) {
            const SetEdit* d = &s->v[i];
            const SetEdit* fixed;
            const SetEdit* a;
            PortNewMonPlan* p;
            int id = -1;

            if (d->e.kind != PORT_EDIT_NEWMON || d->e.mon_attr != PORT_NEWMON_ATTR_DONOR) {
                continue;
            }
            fixed = newmon_attr(s, d->e.mon_key, PORT_NEWMON_ATTR_ID);
            if ((pass == 0) != (fixed != NULL)) {
                continue; /* fixed ids first, so an automatic one never takes an id a mod asked for */
            }
            if (fixed != NULL) {
                id = (int)fixed->e.ivalue;
                if (!port_monsters_id_usable(id)) {
                    snprintf(line, sizeof(line), "new_monster.%s (\"%s\"): id %d is a reserved id; this one is not added", d->e.mon_key, d->mod_name, id);
                    if (msg != NULL) {
                        msg(user, line);
                    }
                    continue;
                }
                if (taken[id - PORT_NEWMON_FIRST]) {
                    snprintf(line, sizeof(line), "new_monster.%s (\"%s\"): id %d is taken by another new monster; this one is not added", d->e.mon_key,
                             d->mod_name, id);
                    if (msg != NULL) {
                        msg(user, line);
                    }
                    continue;
                }
            } else {
                /* automatic ids come after every fixed one is taken (pass 1), so the lowest free id only moves up */
                for (j = next_free; j < PORT_NEWMON_MAX && taken[j]; j++) {
                }
                next_free = j;
                if (j == PORT_NEWMON_MAX) {
                    snprintf(line, sizeof(line), "new_monster.%s (\"%s\"): all %d ids of new monsters are taken; this one is not added", d->e.mon_key,
                             d->mod_name, port_monsters_id_count());
                    if (msg != NULL) {
                        msg(user, line);
                    }
                    continue;
                }
                id = PORT_NEWMON_FIRST + j;
            }
            taken[id - PORT_NEWMON_FIRST] = 1;
            p = &s->mons[s->n_mons++];
            memset(p, 0, sizeof(*p));
            snprintf(p->key, sizeof(p->key), "%s", d->e.mon_key);
            p->id = id;
            p->donor = (int)d->e.ivalue;
            p->mod_pos = d->mod_pos;
            snprintf(p->mod_name, sizeof(p->mod_name), "%s", d->mod_name);
            if ((a = newmon_attr(s, d->e.mon_key, PORT_NEWMON_ATTR_MODEL)) != NULL) {
                p->model = a->e.text;
                p->model_size = (uint64_t)a->e.ivalue;
            }
            if ((a = newmon_attr(s, d->e.mon_key, PORT_NEWMON_ATTR_PICTURE)) != NULL) {
                p->picture = a->e.text;
                p->picture_size = (uint64_t)a->e.ivalue;
            }
        }
    }
    free(taken);
    /* entries of keys that no mod gives a donor */
    for (i = 0; i < s->n; i++) {
        const PortDataEdit* e = &s->v[i].e;

        if (e->mon_key[0] == '\0' || newmon_attr(s, e->mon_key, PORT_NEWMON_ATTR_DONOR) != NULL) {
            continue;
        }
        for (j = 0; j < i; j++) {
            if (strcmp(s->v[j].e.mon_key, e->mon_key) == 0) {
                break;
            }
        }
        if (j == i) {
            snprintf(line, sizeof(line), "new_monster.%s (\"%s\", %s line %d): no mod gives it a donor, so it is not added and its entries are ignored",
                     e->mon_key, s->v[i].mod_name, e->file, e->line);
            if (msg != NULL) {
                msg(user, line);
            }
        }
    }
    return s->n_mons;
}

int port_dataset_monster_count(const PortDataSet* s)
{
    return s != NULL ? s->n_mons : 0;
}

const PortNewMonPlan* port_dataset_monster(const PortDataSet* s, int i)
{
    return s != NULL && i >= 0 && i < s->n_mons ? &s->mons[i] : NULL;
}

/* ---- new missions -------------------------------------------------------------------------------------------------- */

static const SetEdit* mission_script(const PortDataSet* s, int story, int mission)
{
    int i;

    for (i = 0; s != NULL && i < s->n; i++) {
        if (s->v[i].e.kind == PORT_EDIT_MISSION && s->v[i].e.mission_attr == PORT_MISSION_ATTR_SCRIPT && s->v[i].e.ivalue == story * 256 + mission) {
            return &s->v[i];
        }
    }
    return NULL;
}

int port_dataset_plan_missions(const PortDataSet* s, int story, PortDataNoteFn msg, void* user)
{
    int retail = port_missions_retail_count(story);
    int n = 0, i;

    if (s == NULL || retail == 0) {
        return 0;
    }
    while (n < PORT_NEW_MISSION_MAX && mission_script(s, story, retail + n) != NULL) {
        n++;
    }
    for (i = 0; msg != NULL && i < s->n; i++) {
        const PortDataEdit* e = &s->v[i].e;
        char line[300];

        if (e->kind == PORT_EDIT_MISSION && e->mission_attr == PORT_MISSION_ATTR_SCRIPT && (int)(e->ivalue >> 8) == story &&
            (int)(e->ivalue & 0xFF) > retail + n) {
            snprintf(line, sizeof(line), "%s (\"%s\", %s line %d): story %d's new missions end at mission %d (no script for mission %d), so this "
                     "one is not added", e->key, s->v[i].mod_name, e->file, e->line, story, retail + n - 1, retail + n);
            msg(user, line);
        }
    }
    return n;
}

int port_dataset_mission_script(const PortDataSet* s, int story, int k, const char** host, uint64_t* size, int* mod_pos)
{
    const SetEdit* se = mission_script(s, story, port_missions_retail_count(story) + k);

    if (se == NULL) {
        return 0;
    }
    *host = se->e.text;
    *size = (uint64_t)se->e.blob_size;
    *mod_pos = se->mod_pos;
    return 1;
}

const char* port_dataset_mission_key(const PortDataSet* s, int story, int k)
{
    int mission = port_missions_retail_count(story) + k;
    const SetEdit* se = mission_script(s, story, mission);
    int i;

    if (se == NULL) {
        return "";
    }
    /* an explicit key counts only from the mod whose script the mission uses */
    for (i = 0; i < s->n; i++) {
        const SetEdit* d = &s->v[i];

        if (d->e.kind == PORT_EDIT_MISSION && d->e.mission_attr == PORT_MISSION_ATTR_KEY && d->e.ivalue == story * 256 + mission &&
            d->mod_pos == se->mod_pos && d->e.text != NULL) {
            return d->e.text;
        }
    }
    return se->e.mission_key;
}

int port_dataset_mission_keys(const PortDataSet* s, int story, uint64_t keys[PORT_NEW_MISSION_MAX])
{
    int n = port_dataset_plan_missions(s, story, NULL, NULL), k;

    for (k = 0; k < PORT_NEW_MISSION_MAX; k++) {
        const char* key = k < n ? port_dataset_mission_key(s, story, k) : "";

        keys[k] = key[0] != '\0' ? port_missions_key_hash(key) : 0;
    }
    return n;
}

static void install_missions(const PortDataSet* s)
{
    int story;

    for (story = 0; story < PORT_STORIES; story++) {
        int n = port_dataset_plan_missions(s, story, NULL, NULL), k, i;

        port_missions_set_new(story, n);
        for (k = 0; k < n; k++) {
            int mission = port_missions_retail_count(story) + k;
            const SetEdit* se = mission_script(s, story, mission);

            port_missions_set_key(story, k, port_dataset_mission_key(s, story, k));
            printf("[mods] mission %c%02d (new, from \"%s\"): key \"%s\"\n", "ysj"[story], mission + 1, se->mod_name,
                   port_missions_key(story, k));
            /* its own hub icons, from the mod whose script it uses */
            for (i = 0; i < s->n; i++) {
                const SetEdit* d = &s->v[i];
                int icon = d->e.mission_icon, x, y, image;

                if (d->e.kind != PORT_EDIT_MISSION || d->e.ivalue != story * 256 + mission || d->mod_pos != se->mod_pos ||
                    d->e.mission_attr != PORT_MISSION_ATTR_ICON_IMAGE) {
                    continue;
                }
                x = y = 0;
                image = d->e.mission_value;
                {
                    int j;

                    for (j = 0; j < s->n; j++) {
                        const SetEdit* o = &s->v[j];

                        if (o->e.kind == PORT_EDIT_MISSION && o->e.ivalue == d->e.ivalue && o->mod_pos == se->mod_pos && o->e.mission_icon == icon) {
                            if (o->e.mission_attr == PORT_MISSION_ATTR_ICON_X) {
                                x = o->e.mission_value;
                            } else if (o->e.mission_attr == PORT_MISSION_ATTR_ICON_Y) {
                                y = o->e.mission_value;
                            }
                        }
                    }
                }
                port_missions_set_icon(story, k, icon, x, y, image);
            }
        }
        if (n > 0) {
            printf("[mods] story %d has %d new mission(s) after its %d retail ones; its ending is now mission %d\n", story, n,
                   port_missions_retail_count(story), port_missions_retail_count(story) + n + 1);
        }
    }
}

static void print_line(void* user, const char* line)
{
    (void)user;
    printf("[mods] %s\n", line);
}

/* ---- new stages and arenas: what the set defines -------------------------------------------------------------------- */

/* A scenery piece entry of the set (a new stage's or arena's `scenery.<n>`) as a piece: a file of a mod or a reference to a disc piece. */
static int fill_piece(PortStagePiece* pc, const PortDataEdit* e)
{
    char why[200];

    memset(pc, 0, sizeof(*pc));
    if (strncmp(e->text, "local:", 6) == 0 || strncmp(e->text, "battle:", 7) == 0) {
        if (!port_stages_parse_ref(e->text, pc->disc_path, sizeof(pc->disc_path), &pc->disc_off, &pc->size, why, sizeof(why))) {
            return 0; /* checked when the mod was scanned */
        }
        pc->kind = PORT_PIECE_DISC;
    } else {
        pc->kind = PORT_PIECE_FILE;
        pc->host = e->text;
        pc->size = (uint32_t)e->ivalue;
    }
    return 1;
}

/* The offset table of a scene archive made of `piece`: the pieces one after the other in placement order, each on a 32-byte boundary
 * (as in the disc's archives); a piece past the scene buffer is left out with a line. */
static void layout_pieces(PortStagePiece* piece, uint32_t* offsets, const char* table, const char* noun, int id, const char* mod_name,
                          PortDataNoteFn msg, void* user)
{
    char line[400];
    uint32_t cur = 0;
    int i;

    for (i = 0; i < PORT_STAGE_PIECES; i++) {
        uint32_t room = (piece[i].size + 31u) & ~31u;

        offsets[i] = cur;
        if (piece[i].kind == PORT_PIECE_NONE) {
            continue;
        }
        if (room < 0x20 || cur + room > PORT_STAGE_SCENE_ROOM) {
            snprintf(line, sizeof(line),
                     "%s.%d.scenery.%d (\"%s\"): the %s's scenery would not fit the game's scene buffer (0x%X bytes); this piece is left out",
                     table, id, i, mod_name, noun, (unsigned)PORT_STAGE_SCENE_ROOM);
            if (msg != NULL) {
                msg(user, line);
            }
            memset(&piece[i], 0, sizeof(piece[i]));
            continue;
        }
        cur += room;
    }
    offsets[PORT_STAGE_PIECES] = cur;
}

int port_dataset_plan_stages(PortDataSet* s, PortDataNoteFn msg, void* user)
{
    int id, i;

    if (s == NULL) {
        return 0;
    }
    if (s->stages_planned) {
        return s->n_stages;
    }
    s->stages_planned = 1;
    s->n_stages = 0;
    for (id = PORT_STAGE_NEW_FIRST; id <= PORT_STAGE_NEW_LAST; id++) {
        PortNewStagePlan* p = &s->stages[s->n_stages];
        int any = 0;

        memset(p, 0, sizeof(*p));
        p->id = id;
        p->donor = -1;
        p->vanilla = -1;
        for (i = 0; i < s->n; i++) {
            const SetEdit* d = &s->v[i];

            if (d->e.stage_id != id) {
                continue;
            }
            if (!any) {
                p->mod_pos = d->mod_pos;
                snprintf(p->mod_name, sizeof(p->mod_name), "%s", d->mod_name);
            }
            any = 1;
            if (d->e.kind != PORT_EDIT_NEWSTAGE) {
                continue;
            }
            if (d->e.stage_attr == PORT_NEWSTAGE_ATTR_DONOR) {
                p->donor = (int)d->e.ivalue;
                p->mod_pos = d->mod_pos;
                snprintf(p->mod_name, sizeof(p->mod_name), "%s", d->mod_name);
            } else if (d->e.stage_attr == PORT_NEWSTAGE_ATTR_SCENERY && d->e.stage_piece >= 0 && d->e.stage_piece < PORT_STAGE_PIECES) {
                if (fill_piece(&p->piece[d->e.stage_piece], &d->e)) {
                    p->piece_mod[d->e.stage_piece] = d->mod_pos;
                }
            } else if (d->e.stage_attr == PORT_NEWSTAGE_ATTR_VANILLA) {
                p->vanilla = (int)d->e.ivalue;
                p->mod_pos = d->mod_pos;
                snprintf(p->mod_name, sizeof(p->mod_name), "%s", d->mod_name);
            } else if (d->e.stage_attr == PORT_NEWSTAGE_ATTR_CELLS && d->e.blob != NULL) {
                p->cells = (const PortTerrainPatch*)d->e.blob;
                p->n_cells = (int)d->e.ivalue;
                p->patch_mod = d->mod_pos;
            } else if (d->e.stage_attr == PORT_NEWSTAGE_ATTR_HEIGHTS && d->e.blob != NULL) {
                p->heights = (const PortTerrainPatch*)d->e.blob;
                p->n_heights = (int)d->e.ivalue;
                p->patch_mod = d->mod_pos;
            }
        }
        if (!any) {
            continue;
        }
        if (p->vanilla >= 0) {
            /* a retail stage by reference: its StageDef and bases (as a donor), and every piece the mod does not give as a disc reference */
            p->donor = p->vanilla;
            for (i = 0; i < PORT_STAGE_PIECES; i++) {
                char ref[32], why[200];
                PortStagePiece* pc = &p->piece[i];

                if (pc->kind != PORT_PIECE_NONE) {
                    continue;
                }
                snprintf(ref, sizeof(ref), "local:%d:%d", p->vanilla, i);
                if (port_stages_parse_ref(ref, pc->disc_path, sizeof(pc->disc_path), &pc->disc_off, &pc->size, why, sizeof(why))) {
                    pc->kind = PORT_PIECE_DISC;
                    p->piece_mod[i] = p->mod_pos;
                } else {
                    memset(pc, 0, sizeof(*pc)); /* an empty piece of the retail stage: its placement stays empty, as there */
                }
            }
        }
        layout_pieces(p->piece, p->offsets, "new_stage", "stage", id, p->mod_name, msg, user);
        s->n_stages++;
    }
    return s->n_stages;
}

int port_dataset_plan_arenas(PortDataSet* s, PortDataNoteFn msg, void* user)
{
    int id, i;

    if (s == NULL) {
        return 0;
    }
    if (s->arenas_planned) {
        return s->n_arenas;
    }
    s->arenas_planned = 1;
    s->n_arenas = 0;
    for (id = PORT_ARENA_NEW_FIRST; id <= PORT_ARENA_NEW_LAST; id++) {
        PortNewArenaPlan* p = &s->arenas[s->n_arenas];
        int any = 0, like = -1;

        memset(p, 0, sizeof(*p));
        p->id = id;
        p->donor = -1;
        for (i = 0; i < s->n; i++) {
            const SetEdit* d = &s->v[i];

            if (d->e.arena_id != id) {
                continue;
            }
            if (!any) {
                p->mod_pos = d->mod_pos;
                snprintf(p->mod_name, sizeof(p->mod_name), "%s", d->mod_name);
            }
            any = 1;
            if (d->e.kind != PORT_EDIT_NEWARENA) {
                continue;
            }
            if (d->e.arena_attr == PORT_NEWARENA_ATTR_DONOR) {
                p->donor = (int)d->e.ivalue;
                p->mod_pos = d->mod_pos;
                snprintf(p->mod_name, sizeof(p->mod_name), "%s", d->mod_name);
            } else if (d->e.arena_attr == PORT_NEWARENA_ATTR_LIKE) {
                like = (int)d->e.ivalue;
            } else if (d->e.arena_attr == PORT_NEWARENA_ATTR_SCENERY && d->e.arena_piece >= 0 && d->e.arena_piece < PORT_ARENA_PIECES) {
                if (fill_piece(&p->piece[d->e.arena_piece], &d->e)) {
                    p->piece_mod[d->e.arena_piece] = d->mod_pos;
                }
            }
        }
        if (!any) {
            continue;
        }
        p->like = like >= 0 ? like : p->donor >= 0 ? p->donor : 19; /* `like`, else the donor, else no special case (19) */
        layout_pieces(p->piece, p->offsets, "new_arena", "arena", id, p->mod_name, msg, user);
        s->n_arenas++;
    }
    return s->n_arenas;
}

int port_dataset_arena_count(const PortDataSet* s)
{
    return s != NULL ? s->n_arenas : 0;
}

const PortNewArenaPlan* port_dataset_arena(const PortDataSet* s, int i)
{
    return s != NULL && i >= 0 && i < s->n_arenas ? &s->arenas[i] : NULL;
}

int port_dataset_stage_count(const PortDataSet* s)
{
    return s != NULL ? s->n_stages : 0;
}

const PortNewStagePlan* port_dataset_stage(const PortDataSet* s, int i)
{
    return s != NULL && i >= 0 && i < s->n_stages ? &s->stages[i] : NULL;
}

/* New stages (port_stages.h): defined before the members are written, so a mod's place.*, env.* and base.* edits land on the copy. */
static void define_new_stages(const PortDataSet* s)
{
    int i;

    if (s == NULL) {
        return;
    }
    port_dataset_plan_stages((PortDataSet*)s, print_line, NULL); /* a no-op when the resolve already planned the set */
    for (i = 0; i < s->n_stages; i++) {
        port_stages_define(&s->stages[i]);
    }
}

/* New arenas (port_arenas.h): defined before the members are written, as the new stages. */
static void define_new_arenas(const PortDataSet* s)
{
    int i;

    if (s == NULL) {
        return;
    }
    port_dataset_plan_arenas((PortDataSet*)s, print_line, NULL); /* a no-op when the resolve already planned the set */
    for (i = 0; i < s->n_arenas; i++) {
        port_arenas_define(&s->arenas[i]);
    }
}

/* ---- installing ----------------------------------------------------------------------------------------------------- */

static const PortDataSet* g_live;
static const PortDataSet* g_retired[64];
static int g_retired_count;

/*
 * New monsters (mods stage 3): defined at the ids the set's plan gives them (port_dataset_plan_monsters, normally made when the mods
 * were resolved, so the mod loader already serves their own model and picture files at those ids). A monster with its own model gets
 * a card number of its own once every edit is applied (port_monsters_assign_cards: the mod's `card_number` when it is free, else one from
 * the pool), so the game's card-number lookup finds its id and loads its file; without one it keeps the donor's card number and so the
 * donor's model.
 */
static void define_new_monsters(const PortDataSet* s)
{
    int i;

    if (s == NULL) {
        return;
    }
    port_dataset_plan_monsters((PortDataSet*)s, print_line, NULL); /* a no-op when the resolve already planned the set */
    for (i = 0; i < s->n_mons; i++) {
        const PortNewMonPlan* p = &s->mons[i];
        char why[200];
        int id = port_monsters_define(p->key, p->donor, p->id, p->mod_name, why, sizeof(why));

        if (id < 0) {
            printf("[mods] new_monster.%s (\"%s\"): %s; the monster is not added\n", p->key, p->mod_name, why);
            continue;
        }
        if (p->model != NULL) {
            port_monsters_set_model_own(id, 1);
        }
        if (p->picture != NULL) {
            port_monsters_set_picture_own(id, 1);
        }
    }
}

/*
 * Effect skins (mods stage 3b): the set's `[effect_skin.<name>]` attributes define the skins (a later mod's attribute replaced an earlier
 * one when the set was built, as for any member), then every `effect_skin = "..."` gives a monster its skin. A name no mod defines is
 * said in the log and leaves the monster without one.
 */
static void install_skins(const PortDataSet* s)
{
    int i;

    port_fx_skins_reset();
    for (i = 0; s != NULL && i < s->n; i++) {
        const PortDataEdit* e = &s->v[i].e;
        int k;

        if (e->kind != PORT_EDIT_SKIN) {
            continue;
        }
        k = port_fx_skin_define(e->skin, s->v[i].mod_name);
        if (k < 0) {
            printf("[mods] effect_skin.%s (\"%s\"): more than %d skins; this one is not added\n", e->skin, s->v[i].mod_name, PORT_FX_SKIN_MAX);
            continue;
        }
        switch (e->skin_attr) {
        case PORT_SKIN_ATTR_TEXTURE:
            port_fx_skin_set_texture(k, e->skin_index, e->blob, e->blob_size, (int)(e->ivalue >> 16), (int)(e->ivalue & 0xFFFF));
            break;
        case PORT_SKIN_ATTR_TINT:
            port_fx_skin_set_tint(k, (int)((e->ivalue >> 24) & 0xFF), (int)((e->ivalue >> 16) & 0xFF), (int)((e->ivalue >> 8) & 0xFF),
                                  (int)(e->ivalue & 0xFF));
            break;
        case PORT_SKIN_ATTR_HUE:
            port_fx_skin_set_hue(k, e->fvalue);
            break;
        default:
            port_fx_skin_set_flag(k, e->skin_attr, (int)e->ivalue);
            break;
        }
    }
    for (i = 0; s != NULL && i < s->n; i++) {
        const PortDataEdit* e = &s->v[i].e;
        int id, k = -1;

        if (e->kind != PORT_EDIT_SKINREF) {
            continue;
        }
        id = e->mon_key[0] != '\0' ? port_monsters_find(e->mon_key) : (int)e->ivalue;
        if (id < 0) {
            continue; /* a new monster that was not added (said above) */
        }
        if (e->text != NULL && e->text[0] != '\0') {
            k = port_fx_skin_find(e->text);
            if (k < 0) {
                printf("[mods] %s = \"%s\" (\"%s\", %s line %d): no mod defines [effect_skin.%s]; the monster keeps its own effects\n", e->key, e->text,
                       s->v[i].mod_name, e->file, e->line, e->text);
            }
        }
        port_fx_skin_assign(id, k);
    }
    port_fx_skins_log();
}

static int explicit_card(void* user, const char* key)
{
    return port_dataset_monster_card((const PortDataSet*)user, key);
}

void port_dataset_install(const PortDataSet* s)
{
    int i, text_failed = 0;

    port_data_tables_init();
    port_data_tables_reset();
    port_props_reset(); /* the retail places' offset tables back to the disc's (port_props.h) */
    port_text_reset();
    port_events_reset();
    define_new_monsters(s);
    define_new_stages(s);
    define_new_arenas(s);
    for (i = 0; s != NULL && i < s->n; i++) {
        const PortDataEdit* e = &s->v[i].e;

        if (e->mon_key[0] != '\0') {
            int id = port_monsters_find(e->mon_key);

            if (id < 0 || e->kind == PORT_EDIT_NEWMON || e->kind == PORT_EDIT_SKINREF) {
                continue; /* not added (said above), an attribute already used by define_new_monsters, or a skin (install_skins) */
            }
            if (e->kind == PORT_EDIT_FIELD) {
                port_data_apply_newmon_field(e, id);
            } else if (e->kind == PORT_EDIT_TEXT &&
                       !port_text_set_ex(port_monsters_text_msg(id, e->mon_text), e->text, e->codes, e->n_codes, e->wide)) {
                printf("[mods] %s (%s line %d) does not fit the text bank's spare room and is not applied\n", e->key, e->file, e->line);
            }
            continue;
        }
        if (e->kind == PORT_EDIT_SKIN || e->kind == PORT_EDIT_SKINREF) {
            continue; /* install_skins */
        }
        if (e->kind == PORT_EDIT_MISSION) {
            continue; /* install_missions */
        }
        if (e->kind == PORT_EDIT_ROUTE) {
            continue; /* the routes the resolve planned (port_routes_plan), installed by port_mods_install */
        }
        if (e->kind == PORT_EDIT_NEWSTAGE) {
            continue; /* define_new_stages */
        }
        if (e->kind == PORT_EDIT_NEWARENA) {
            continue; /* define_new_arenas */
        }
        if (e->kind == PORT_EDIT_PROPS) {
            continue; /* port_props_install */
        }
        if (e->kind == PORT_EDIT_FIELD) {
            port_data_apply_field(e);
        } else if (e->kind == PORT_EDIT_EVENTS) {
            if (!port_events_set(e->blob, e->blob_size)) {
                printf("[mods] %s does not pass the event script check and is not applied\n", e->file);
            }
        } else if (!port_text_set_ex((int)e->ivalue, e->text, e->codes, e->n_codes, e->wide)) {
            text_failed++;
            printf("[mods] text %d (%s line %d) does not fit the text bank's spare room and is not applied\n", (int)e->ivalue, e->file, e->line);
        }
    }
    /* the set the caller built stays alive with the index that owns it; remember it for the self test's key lookup */
    if (g_live != NULL && g_live != s && g_retired_count < (int)(sizeof(g_retired) / sizeof(g_retired[0]))) {
        g_retired[g_retired_count++] = g_live;
    }
    g_live = s;
    (void)text_failed;
    port_monsters_assign_cards(explicit_card, (void*)s);
    /* masks that hang a battle only in the combination of several mods (each passed its own check) */
    port_arena_fix_installed(s != NULL ? (const uint16_t(*)[PORT_ARENA_MASKS])s->arena_fallback : NULL, s != NULL ? s->arena_fallback_has : NULL);
    port_props_install(s != NULL ? s->props : NULL); /* the props' placements and offset tables, after the placements' own member edits */
    install_skins(s);
    install_missions(s);
    port_monsters_log();
    port_monsters_sanitize_game(); /* Apply now: no formation keeps an id that lost its definition */
    port_stages_check_missions();
}

int port_dataset_live_has(const char* key)
{
    int i;

    for (i = 0; g_live != NULL && i < g_live->n; i++) {
        if (strcmp(g_live->v[i].e.key, key) == 0) {
            return 1;
        }
    }
    return 0;
}

/* ---- dumping the tables as a starting point for a mod ----------------------------------------------------------------- */

int port_moddata_dump_dir(const char* dir)
{
    char path[900];
    FILE* f;
    int i, files = 0;

    port_data_tables_init();
    SDL_CreateDirectory(dir);
    for (i = 0; i < port_data_table_count(); i++) {
        const char* name = port_data_table_name(i);

        snprintf(path, sizeof(path), "%s/%s.toml", dir, name);
        f = fopen(path, "wb");
        if (f == NULL) {
            fprintf(stderr, "cannot write %s\n", path);
            return -1;
        }
        fprintf(f,
                "# The game's %s table as it is in the %s, in the format of a mod's data/*.toml.\n"
                "# Game content: for your own use as the starting point of a mod; do not share or commit it.\n\n",
                name, port_doldata_source() == PORT_DOL_CHANGED ? "disc image's main.dol" : "retail game");
        port_data_dump(f, name);
        fclose(f);
        files++;
    }
    snprintf(path, sizeof(path), "%s/text.toml", dir);
    f = fopen(path, "wb");
    if (f == NULL) {
        fprintf(stderr, "cannot write %s\n", path);
        return -1;
    }
    port_text_dump(f);
    fclose(f);
    files++;
    {
        uint8_t* blob = (uint8_t*)xalloc(PORT_EVT_FILE_MAX);
        size_t n = port_events_original(blob, PORT_EVT_FILE_MAX);

        snprintf(path, sizeof(path), "%s/events.bin", dir);
        f = fopen(path, "wb");
        if (f == NULL || n == 0) {
            fprintf(stderr, "cannot write %s\n", path);
            free(blob);
            return -1;
        }
        fwrite(blob, 1, n, f);
        fclose(f);
        files++;
        snprintf(path, sizeof(path), "%s/events.txt", dir);
        f = fopen(path, "wb");
        if (f != NULL) {
            port_events_listing(f, blob, n);
            fclose(f);
            files++;
        }
        free(blob);
    }
    /* the tables as the program holds them (host layout, after the typed byte swap), one file per table: what the content scan
     * (port/tools/content_scan.py) looks for in a release, next to the big-endian bytes of main.dol. Game content, like the rest. */
    {
        int t;

        snprintf(path, sizeof(path), "%s/host", dir);
        SDL_CreateDirectory(path);
        for (t = 0; t < PDT_COUNT; t++) {
            const void* data = port_doldata_table(t);

            if (data == NULL) {
                continue;
            }
            snprintf(path, sizeof(path), "%s/host/%s.bin", dir, port_doldata_info(t)->name);
            f = fopen(path, "wb");
            if (f == NULL) {
                fprintf(stderr, "cannot write %s\n", path);
                return -1;
            }
            fwrite(data, 1, port_doldata_table_size(t), f);
            fclose(f);
            files++;
        }
    }
    return files;
}

/* ---- --dump-data: what the installed mods add ----------------------------------------------------------------------------- */

static void put_toml_text(FILE* f, int msg)
{
    char text[600];
    int plain = 0;
    const char* p;

    if (port_text_decode(msg, text, sizeof(text), &plain) < 0) {
        text[0] = '\0';
    }
    fputc('"', f);
    for (p = text; *p != '\0'; p++) {
        if (*p == '"' || *p == '\\') {
            fputc('\\', f);
            fputc(*p, f);
        } else if (*p == '\n') {
            fputs("\\n", f);
        } else {
            fputc(*p, f);
        }
    }
    fputc('"', f);
}

int port_moddata_dump_new(const char* dir)
{
    static const char* const story_name[3] = { "yugi", "seto", "joey" };
    const PortDataSet* s = g_live;
    char path[900];
    FILE* f;
    int sections = 0, story, k, id, i;

    snprintf(path, sizeof(path), "%s/new_content.toml", dir);
    f = fopen(path, "wb");
    if (f == NULL) {
        fprintf(stderr, "cannot write %s\n", path);
        return -1;
    }
    fprintf(f, "# What the installed mods add to the game, as the program installed them: their new missions and new stages, in the format of\n"
               "# a mod's data/*.toml (port/docs/new-missions.md, new-maps.md). Generated by --dump-data; the disc's own tables are the other files.\n"
               "# Message ids here are after the per-mod renumbering of the mods' own lines (0x4000..0x7FFF).\n\n");
    for (i = 0; s != NULL && i < s->text_cap; i++) {
        const char* mod = "?";
        int j;

        if (s->text_base[i] < 0) {
            continue;
        }
        for (j = 0; j < s->n; j++) {
            if (s->v[j].mod_pos == i) {
                mod = s->v[j].mod_name;
                break;
            }
        }
        fprintf(f, "# text: the own lines 0x4000..0x%X of \"%s\" are messages 0x%X..0x%X\n", PORT_MSG_MOD_FIRST + s->text_span[i] - 1, mod,
                s->text_base[i], s->text_base[i] + s->text_span[i] - 1);
    }
    fputc('\n', f);
    for (story = 0; story < PORT_STORIES; story++) {
        for (k = 0; k < port_missions_new_count(story); k++) {
            int mission = port_missions_retail_count(story) + k;
            const SetEdit* se = mission_script(s, story, mission);
            char served[40];
            int icon;

            port_mission_new_script_path(story, mission, served, sizeof(served));
            fprintf(f, "[mission.%s.%d]\n", story_name[story], mission);
            fprintf(f, "# mission %c%02d, from the mod \"%s\", served as %s\n", "ysj"[story], mission + 1, se != NULL ? se->mod_name : "?", served);
            fprintf(f, "# script: %s\n", se != NULL && se->e.text != NULL ? se->e.text : "?");
            fprintf(f, "key = \"%s\"\n", port_missions_key(story, k));
            fprintf(f, "title = ");
            put_toml_text(f, port_mission_title_msg_id(story, mission));
            fputc('\n', f);
            for (icon = PORT_HUB_ICON_FIRST; icon <= PORT_HUB_ICON_LAST; icon++) {
                int x, y, image;

                if (port_mission_hub_icon(story, mission, icon, &x, &y, &image)) {
                    fprintf(f, "icon.%d.x = %d\nicon.%d.y = %d\nicon.%d.image = %d\n", icon, x, icon, y, icon, image);
                }
            }
            port_data_dump_mission(f, story, mission);
            fputc('\n', f);
            sections++;
        }
    }
    for (id = PORT_STAGE_NEW_FIRST; id <= PORT_STAGE_NEW_LAST; id++) {
        int n;

        if (!port_stage_defined(id)) {
            continue;
        }
        fprintf(f, "[new_stage.%d]\n", id);
        for (n = 0; n < 8; n++) {
            fprintf(f, "base.%d.name = ", n);
            put_toml_text(f, port_stage_base_msg_id(id, n, 0));
            fprintf(f, "\nbase.%d.desc = ", n);
            put_toml_text(f, port_stage_base_msg_id(id, n, 1));
            fputc('\n', f);
        }
        port_data_dump_new_stage(f, id);
        fputc('\n', f);
        sections++;
    }
    for (id = PORT_ARENA_NEW_FIRST; id <= PORT_ARENA_NEW_LAST; id++) {
        if (!port_arena_defined(id)) {
            continue;
        }
        fprintf(f, "[new_arena.%d]\n", id);
        port_data_dump_new_arena(f, id);
        fputc('\n', f);
        sections++;
    }
    if (sections == 0) {
        fprintf(f, "# The installed mods add no new mission, no new stage and no new arena.\n");
    }
    port_props_dump(f); /* the props' groups as installed (port_props.h) */
    fclose(f);
    printf("[mods] wrote %s: %d new mission(s), stage(s) and arena(s)\n", path, sections);
    return 1;
}
