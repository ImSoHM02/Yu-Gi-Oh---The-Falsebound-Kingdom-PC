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
#include "port_stages.h"
#include "port_fx_skin.h"
#include "port_text.h"
#include "port_toml.h"

#define MAX_DATA_FILES 64
#define MAX_FILE_BYTES (8u << 20)
#define MAX_PROBLEMS_PER_FILE 8

struct PortModData {
    PortDataEditList edits;
    int field_edits, text_edits;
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
    return check_record_file(mod_canon, mod_dir, e, 1, PORT_STAGE_SCENE_ROOM, "Model/LOCALnn.MRG scenery", msg, user);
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

PortModData* port_moddata_scan(const char* mod_dir, PortModDataMsgFn msg, void* user)
{
    char dir[700];
    char mod_canon[700], dir_canon[700];
    SDL_PathInfo info;
    NameList* names;
    PortModData* d;
    int i;

    snprintf(dir, sizeof(dir), "%s/data", mod_dir);
    if (!SDL_GetPathInfo(dir, &info) || info.type != SDL_PATHTYPE_DIRECTORY) {
        return NULL;
    }
    if (!port_fs_canonical(mod_dir, mod_canon, sizeof(mod_canon)) || !port_fs_canonical(dir, dir_canon, sizeof(dir_canon)) ||
        !port_fs_within(mod_canon, dir_canon)) {
        note(msg, user, 2, "data: the data folder is a link that leaves the mod's folder");
        return NULL;
    }
    names = (NameList*)xalloc(sizeof(*names));
    SDL_EnumerateDirectory(dir, list_cb, names);
    qsort(names->names, (size_t)names->n, sizeof(names->names[0]), name_cmp);
    if (names->too_many) {
        note(msg, user, 1, "data: more than %d .toml files: the rest are ignored", MAX_DATA_FILES);
    }
    if (names->skipped > 0) {
        note(msg, user, 0, "data: %d file(s) in the data folder are not .toml files and are ignored (for example %s)", names->skipped, names->skipped_first);
    }
    d = (PortModData*)xalloc(sizeof(*d));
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
            if (!port_data_resolve(en->table, en->key, &en->value, &d->edits, err, sizeof(err))) {
                problems++;
                if (problems <= MAX_PROBLEMS_PER_FILE) {
                    note(msg, user, 2, "data/%s line %d: %s", names->names[i], en->line, err);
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
                !check_mission_script(mod_canon, mod_dir, &d->edits.v[first], msg, user)) {
                free(d->edits.v[first].text);
                d->edits.n = first;
                problems++;
                continue;
            }
            if (d->edits.n == first + 1 && d->edits.v[first].kind == PORT_EDIT_NEWSTAGE && d->edits.v[first].stage_attr == PORT_NEWSTAGE_ATTR_SCENERY &&
                !check_stage_piece(mod_canon, mod_dir, &d->edits.v[first], msg, user)) {
                free(d->edits.v[first].text);
                d->edits.n = first;
                problems++;
                continue;
            }
            if (d->edits.n == first + 1 && d->edits.v[first].kind == PORT_EDIT_SKIN && d->edits.v[first].skin_attr == PORT_SKIN_ATTR_TEXTURE &&
                !check_skin_picture(mod_canon, mod_dir, &d->edits.v[first], msg, user)) {
                free(d->edits.v[first].text);
                free(d->edits.v[first].blob);
                d->edits.n = first;
                problems++;
                continue;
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
    PortNewMonPlan mons[PORT_NEWMON_MAX];
    int stages_planned; /* the new stages are planned (port_dataset_plan_stages) */
    int n_stages;
    PortNewStagePlan stages[PORT_STAGE_NEW_LAST - PORT_STAGE_NEW_FIRST + 1];
};

PortDataSet* port_dataset_new(void)
{
    PortDataSet* s = (PortDataSet*)xalloc(sizeof(*s));
    int i;

    s->table_size = 1024;
    s->table = (int*)xalloc((size_t)s->table_size * sizeof(int));
    for (i = 0; i < s->table_size; i++) {
        s->table[i] = -1;
    }
    return s;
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
    free(s->table);
    free(s);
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

void port_dataset_add_mod(PortDataSet* s, const PortModData* d, const char* mod_name, int mod_pos, PortDataConflictFn conflict, void* user)
{
    int i;

    if (d == NULL) {
        return;
    }
    for (i = 0; i < d->edits.n; i++) {
        const PortDataEdit* e = &d->edits.v[i];
        int* slot;
        SetEdit* se;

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

/* ---- new monsters: the ids of the set ------------------------------------------------------------------------------- */

static const SetEdit* newmon_attr(const PortDataSet* s, const char* key, int attr)
{
    int i;

    for (i = 0; i < s->n; i++) {
        if (s->v[i].e.kind == PORT_EDIT_NEWMON && s->v[i].e.mon_attr == attr && strcmp(s->v[i].e.mon_key, key) == 0) {
            return &s->v[i];
        }
    }
    return NULL;
}

int port_dataset_plan_monsters(PortDataSet* s, PortDataNoteFn msg, void* user)
{
    unsigned char taken[PORT_NEWMON_MAX];
    char line[400];
    int pass, i, j;

    if (s == NULL) {
        return 0;
    }
    if (s->planned) {
        return s->n_mons;
    }
    s->planned = 1;
    s->n_mons = 0;
    memset(taken, 0, sizeof(taken));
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
                if (taken[id - PORT_NEWMON_FIRST]) {
                    snprintf(line, sizeof(line), "new_monster.%s (\"%s\"): id %d is taken by another new monster; this one is not added", d->e.mon_key,
                             d->mod_name, id);
                    if (msg != NULL) {
                        msg(user, line);
                    }
                    continue;
                }
            } else {
                for (j = 0; j < PORT_NEWMON_MAX && taken[j]; j++) {
                }
                if (j == PORT_NEWMON_MAX) {
                    snprintf(line, sizeof(line), "new_monster.%s (\"%s\"): all %d ids of new monsters are taken; this one is not added", d->e.mon_key,
                             d->mod_name, PORT_NEWMON_MAX);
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
        if (s->v[i].e.kind == PORT_EDIT_MISSION && s->v[i].e.ivalue == story * 256 + mission) {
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

        if (e->kind == PORT_EDIT_MISSION && (int)(e->ivalue >> 8) == story && (int)(e->ivalue & 0xFF) > retail + n) {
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

static void install_missions(const PortDataSet* s)
{
    int story;

    for (story = 0; story < PORT_STORIES; story++) {
        int n = port_dataset_plan_missions(s, story, NULL, NULL);

        port_missions_set_new(story, n);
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

/* ---- new stages: what the set defines ------------------------------------------------------------------------------- */

int port_dataset_plan_stages(PortDataSet* s, PortDataNoteFn msg, void* user)
{
    char line[400];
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
        uint32_t cur = 0;
        int any = 0;

        memset(p, 0, sizeof(*p));
        p->id = id;
        p->donor = -1;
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
                PortStagePiece* pc = &p->piece[d->e.stage_piece];
                char why[200];

                memset(pc, 0, sizeof(*pc));
                if (strncmp(d->e.text, "local:", 6) == 0 || strncmp(d->e.text, "battle:", 7) == 0) {
                    if (!port_stages_parse_ref(d->e.text, pc->disc_path, sizeof(pc->disc_path), &pc->disc_off, &pc->size, why, sizeof(why))) {
                        continue; /* checked when the mod was scanned */
                    }
                    pc->kind = PORT_PIECE_DISC;
                } else {
                    pc->kind = PORT_PIECE_FILE;
                    pc->host = d->e.text;
                    pc->size = (uint32_t)d->e.ivalue;
                }
                p->piece_mod[d->e.stage_piece] = d->mod_pos;
            }
        }
        if (!any) {
            continue;
        }
        /* the offset table: the pieces one after the other in placement order, each on a 32-byte boundary (as in the disc's archives) */
        for (i = 0; i < PORT_STAGE_PIECES; i++) {
            uint32_t room = (p->piece[i].size + 31u) & ~31u;

            p->offsets[i] = cur;
            if (p->piece[i].kind == PORT_PIECE_NONE) {
                continue;
            }
            if (room < 0x20 || cur + room > PORT_STAGE_SCENE_ROOM) {
                snprintf(line, sizeof(line),
                         "new_stage.%d.scenery.%d (\"%s\"): the stage's scenery would not fit the game's scene buffer (0x%X bytes); this piece is "
                         "left out",
                         id, i, p->mod_name, (unsigned)PORT_STAGE_SCENE_ROOM);
                if (msg != NULL) {
                    msg(user, line);
                }
                memset(&p->piece[i], 0, sizeof(p->piece[i]));
                continue;
            }
            cur += room;
        }
        p->offsets[PORT_STAGE_PIECES] = cur;
        s->n_stages++;
    }
    return s->n_stages;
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

/* ---- installing ----------------------------------------------------------------------------------------------------- */

static const PortDataSet* g_live;
static const PortDataSet* g_retired[64];
static int g_retired_count;

/*
 * New monsters (mods stage 3): defined at the ids the set's plan gives them (port_dataset_plan_monsters, normally made when the mods
 * were resolved, so the mod loader already serves their own model and picture records at those ids). A monster with its own model gets
 * a card number of its own (9000 + its slot; a `card_number` entry of the mod replaces it), so the game's card-number lookup finds its id
 * and loads its record; without one it keeps the donor's card number and so the donor's model.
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
            port_monsters_set_card(id, 9000 + (id - PORT_NEWMON_FIRST));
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

void port_dataset_install(const PortDataSet* s)
{
    int i, text_failed = 0;

    port_data_tables_init();
    port_data_tables_reset();
    port_text_reset();
    port_events_reset();
    define_new_monsters(s);
    define_new_stages(s);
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
        if (e->kind == PORT_EDIT_NEWSTAGE) {
            continue; /* define_new_stages */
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
