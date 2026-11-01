/*
 * Props: a mod's hand-placed assets on arenas and map stages, built into combined models (port_props.h, port/docs/props.md).
 *
 * Nothing here changes how the game reads a place: battle_build_arena and map_stage_setup still read the 20 placements, model_load_scene
 * still reads Model/BATTLEnn.MRG / LOCALnn.MRG whole and cuts it with the place's offset table. A prop group becomes one placement
 * whose piece is the group's combined archive (port_props_build.c), served by the mod loader as a record of the place's archive.
 */
#include "port_props.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_stdinc.h>
#include <aurora/gfx.h>
#include <dolphin/dvd.h>
#include <dolphin/os.h>
#include <game/game.h>
#include <game/map.h>
#include <game/model.h>
#include <game/scene_def.h>
#include <sysdolphin/baselib/dobj.h>
#include <sysdolphin/baselib/jobj.h>
#include <sysdolphin/baselib/mobj.h>
#include <sysdolphin/baselib/pobj.h>
#include <sysdolphin/baselib/mtx.h>

#include "port_arenas.h"
#include "port_data_tables.h"
#include "port_mods.h"
#include "port_mods_data.h"
#include "port_mods_fs.h"
#include "port_props_build.h"
#include "port_stages.h"
#include "port_texref.h"

extern uint32_t* g_arena_scene_offsets[20]; /* model.c */
extern uint32_t* g_stage_scene_offsets[30]; /* model.c */
extern StageTable stage_table;              /* port_data_tables.c: the writable stage table */
extern u32 evt_scene_mrg_offsets[25];       /* event.c: Model/SCENE.MRG's 24 models */
OSHeapHandle HSD_GetHeap(void);             /* initialize.c: the heap HSD's objects come from */

#define N_PIECES 20
#define MAP_SCALE 2.0f /* the map draws every scenery slot at scale 2 (map.c's model_set_scale; the sky at 2, 3, 2) */
#define MONSTER_RECORDS 0xBB

/* ---- the scene buffer ------------------------------------------------------------------------------------------------------ */

uint8_t* port_scene_buffer(void)
{
    static uint8_t* buf;

    if (buf == NULL) {
        buf = (uint8_t*)SDL_aligned_alloc(64, PORT_SCENE_BUFFER_SIZE);
        if (buf == NULL) {
            fprintf(stderr, "[props] cannot allocate the scene buffer (%u bytes)\n", (unsigned)PORT_SCENE_BUFFER_SIZE);
            abort();
        }
        memset(buf, 0, PORT_SCENE_BUFFER_SIZE);
    }
    return buf;
}

/* ---- the disc's offset tables of the retail places ------------------------------------------------------------------------ */

static uint32_t g_disc_arena[19][N_PIECES + 1];
static uint32_t g_disc_stage[23][N_PIECES + 1];
static int g_snap;

static void snapshot(void)
{
    int i;

    if (g_snap) {
        return;
    }
    g_snap = 1;
    for (i = 0; i < 19; i++) {
        memcpy(g_disc_arena[i], g_arena_scene_offsets[i], sizeof(g_disc_arena[i]));
    }
    for (i = 0; i < 23; i++) {
        memcpy(g_disc_stage[i], g_stage_scene_offsets[i], sizeof(g_disc_stage[i]));
    }
}

const uint32_t* port_props_disc_offsets(int battle, int id)
{
    snapshot();
    if (battle) {
        return id >= 0 && id < 19 ? g_disc_arena[id] : id >= 0 && id < 20 ? g_arena_scene_offsets[id] : port_arena_scene_offsets(id);
    }
    return id >= 0 && id < 23 ? g_disc_stage[id] : id >= 0 && id < 30 ? g_stage_scene_offsets[id] : NULL;
}

/* ---- entries ------------------------------------------------------------------------------------------------------------------ */

static int parse_ix(const char* s, long lo, long hi, long* out)
{
    char* end;
    long v;

    if (s == NULL || *s < '0' || *s > '9') {
        return 0;
    }
    v = strtol(s, &end, 10);
    if (*end != '\0' || v < lo || v > hi) {
        return 0;
    }
    *out = v;
    return 1;
}

static int num(const PortTomlValue* v, float* out)
{
    if (v->kind == PTOML_INT) {
        *out = (float)v->i;
        return 1;
    }
    if (v->kind == PTOML_FLOAT && isfinite(v->f)) {
        *out = (float)v->f;
        return 1;
    }
    return 0;
}

int port_props_resolve(char** seg, int nseg, const PortTomlValue* value, PortDataEditList* out, char* err, size_t err_size)
{
    long id = -1, ix = -1;
    int battle, attr = -1, group;
    PortDataEdit* e;
    float vec[3] = { 0, 0, 0 };
    int64_t iv = 0;

    if (nseg < 3 || (strcmp(seg[1], "arena") != 0 && strcmp(seg[1], "stage") != 0)) {
        snprintf(err, err_size, "[props.arena.<id>] or [props.stage.<id>]: the props of an arena (0 to %d) or a map stage (0 to %d)",
                 PORT_ARENA_NEW_LAST, PORT_STAGE_ID_LAST);
        return 0;
    }
    battle = seg[1][0] == 'a';
    if (!parse_ix(seg[2], 0, battle ? PORT_ARENA_NEW_LAST : PORT_STAGE_ID_LAST, &id)) {
        snprintf(err, err_size, "props.%s.<id>: the %s is 0 to %d", seg[1], battle ? "arena" : "stage", battle ? PORT_ARENA_NEW_LAST : PORT_STAGE_ID_LAST);
        return 0;
    }
    if (nseg != 6 || (strcmp(seg[3], "prop") != 0 && strcmp(seg[3], "group") != 0)) {
        snprintf(err, err_size,
                 "props.%s.%ld: an entry is prop.<n>.<asset|part|pos|rot|scale|group> or group.<g>.<place|replace|show|fog|shadow>", seg[1], id);
        return 0;
    }
    group = seg[3][0] == 'g';
    if (!parse_ix(seg[4], 0, group ? PORT_PROPS_GROUPS - 1 : PORT_PROPS_INDEX_MAX, &ix)) {
        snprintf(err, err_size, "props.%s.%ld.%s.<n>: n is 0 to %d", seg[1], id, seg[3], group ? PORT_PROPS_GROUPS - 1 : PORT_PROPS_INDEX_MAX);
        return 0;
    }
    if (!group) {
        if (strcmp(seg[5], "asset") == 0) {
            attr = PORT_PROPS_ATTR_ASSET;
            if (value->kind != PTOML_STR || value->s[0] == '\0') {
                snprintf(err, err_size, "props.%s.%ld.prop.%ld.asset needs \"battle:<arena>:<piece>\", \"local:<stage>:<piece>\", \"scene:<n>\", "
                                        "\"monster:<id>\" or a file of the mod", seg[1], id, ix);
                return 0;
            }
        } else if (strcmp(seg[5], "part") == 0) {
            attr = PORT_PROPS_ATTR_PART;
            if (value->kind != PTOML_INT || value->i < 0 || value->i > 65535) {
                snprintf(err, err_size, "props.%s.%ld.prop.%ld.part needs the number of one mesh (DObj) of the asset, from 0", seg[1], id, ix);
                return 0;
            }
            iv = value->i;
        } else if (strcmp(seg[5], "group") == 0) {
            attr = PORT_PROPS_ATTR_GROUP;
            if (value->kind != PTOML_INT || value->i < 0 || value->i >= PORT_PROPS_GROUPS) {
                snprintf(err, err_size, "props.%s.%ld.prop.%ld.group needs a group, 0 to %d", seg[1], id, ix, PORT_PROPS_GROUPS - 1);
                return 0;
            }
            iv = value->i;
        } else if (strcmp(seg[5], "pos") == 0 || strcmp(seg[5], "rot") == 0 || strcmp(seg[5], "scale") == 0) {
            int k, ok = 1;
            const char* what = seg[5];

            attr = what[0] == 'p' ? PORT_PROPS_ATTR_POS : what[0] == 'r' ? PORT_PROPS_ATTR_ROT : PORT_PROPS_ATTR_SCALE;
            if (attr == PORT_PROPS_ATTR_SCALE && value->kind != PTOML_ARRAY && num(value, &vec[0])) {
                vec[1] = vec[2] = vec[0];
            } else if (value->kind == PTOML_ARRAY && value->n_items == 3) {
                for (k = 0; k < 3; k++) {
                    ok &= num(&value->items[k], &vec[k]);
                }
            } else {
                ok = 0;
            }
            if (!ok) {
                snprintf(err, err_size, "props.%s.%ld.prop.%ld.%s needs [x, y, z]%s", seg[1], id, ix, what,
                         attr == PORT_PROPS_ATTR_POS ? " (world units)" : attr == PORT_PROPS_ATTR_ROT ? " (degrees)" : " or one number (factors)");
                return 0;
            }
            for (k = 0; k < 3; k++) {
                if (attr == PORT_PROPS_ATTR_POS && fabsf(vec[k]) > 100000.0f) {
                    snprintf(err, err_size, "props.%s.%ld.prop.%ld.pos: %g is too far (at most 100000 units from the centre)", seg[1], id, ix, vec[k]);
                    return 0;
                }
                if (attr == PORT_PROPS_ATTR_ROT && fabsf(vec[k]) > 3600.0f) {
                    snprintf(err, err_size, "props.%s.%ld.prop.%ld.rot: %g degrees is out of range (-3600 to 3600)", seg[1], id, ix, vec[k]);
                    return 0;
                }
                if (attr == PORT_PROPS_ATTR_SCALE && (fabsf(vec[k]) < 0.001f || fabsf(vec[k]) > 1000.0f)) {
                    snprintf(err, err_size, "props.%s.%ld.prop.%ld.scale: %g is out of range (0.001 to 1000, a minus sign mirrors)", seg[1], id, ix,
                             vec[k]);
                    return 0;
                }
            }
        }
    } else {
        if (strcmp(seg[5], "place") == 0) {
            attr = PORT_PROPS_ATTR_G_PLACE;
            if (value->kind != PTOML_INT || value->i < 0 || value->i >= N_PIECES) {
                snprintf(err, err_size, "props.%s.%ld.group.%ld.place needs a placement, 0 to 19", seg[1], id, ix);
                return 0;
            }
            iv = value->i;
        } else if (strcmp(seg[5], "replace") == 0 || strcmp(seg[5], "fog") == 0 || strcmp(seg[5], "shadow") == 0) {
            attr = seg[5][0] == 'r' ? PORT_PROPS_ATTR_G_REPLACE : seg[5][0] == 'f' ? PORT_PROPS_ATTR_G_FOG : PORT_PROPS_ATTR_G_SHADOW;
            if (value->kind != PTOML_BOOL) {
                snprintf(err, err_size, "props.%s.%ld.group.%ld.%s needs true or false", seg[1], id, ix, seg[5]);
                return 0;
            }
            iv = value->i;
        } else if (strcmp(seg[5], "show") == 0) {
            int k;

            attr = PORT_PROPS_ATTR_G_SHOW;
            if (value->kind != PTOML_ARRAY || value->n_items != 3 || value->items[0].kind != PTOML_BOOL || value->items[1].kind != PTOML_BOOL ||
                value->items[2].kind != PTOML_BOOL) {
                snprintf(err, err_size, "props.%s.%ld.group.%ld.show needs [day, evening, night], each true or false", seg[1], id, ix);
                return 0;
            }
            for (k = 0; k < 3; k++) {
                vec[k] = value->items[k].i ? 1.0f : 0.0f;
            }
        }
    }
    if (attr < 0) {
        snprintf(err, err_size, "props.%s.%ld.%s.%ld.%s: unknown member (%s)", seg[1], id, seg[3], ix, seg[5],
                 group ? "place, replace, show, fog, shadow" : "asset, part, pos, rot, scale, group");
        return 0;
    }
    if (out->n >= out->cap) {
        int cap = out->cap ? out->cap * 2 : 64;
        PortDataEdit* v = (PortDataEdit*)realloc(out->v, (size_t)cap * sizeof(PortDataEdit));

        if (v == NULL) {
            abort();
        }
        out->v = v;
        out->cap = cap;
    }
    e = &out->v[out->n++];
    memset(e, 0, sizeof(*e));
    e->kind = PORT_EDIT_PROPS;
    e->props_battle = battle;
    e->props_id = (int)id;
    e->props_index = (int)ix;
    e->props_attr = attr;
    e->ivalue = iv;
    memcpy(e->props_vec, vec, sizeof(vec));
    if (value->kind == PTOML_STR) {
        size_t n = strlen(value->s) + 1;

        e->text = (char*)malloc(n);
        if (e->text == NULL) {
            abort();
        }
        memcpy(e->text, value->s, n);
    }
    snprintf(e->key, sizeof(e->key), "props.%s.%ld.%s.%ld.%s", seg[1], id, seg[3], ix, seg[5]);
    return 1;
}

/* ---- assets ------------------------------------------------------------------------------------------------------------------- */

enum { ASSET_DISC, ASSET_FILE };

typedef struct AssetRef {
    char text[600];     /* as written (a reference), or the canonical host path (a file) */
    int kind;
    char disc_path[32];
    uint32_t disc_off;
    uint32_t size;      /* the archive's bytes (a monster: its header's file size) */
    int monster;
    int ok;             /* loaded and usable */
    PortPropAssetInfo info;
} AssetRef;

static uint64_t read_disc(const char* path, uint32_t off, uint8_t* dst, uint64_t n)
{
    DVDFileInfo fi;
    uint64_t got = 0;
    s32 r;

    if (!DVDOpen(path, &fi)) {
        return 0;
    }
    if (off < fi.length) {
        if (n > fi.length - off) {
            n = fi.length - off;
        }
        r = DVDReadPrio(&fi, dst, (s32)n, (s32)off, 2);
        if (r > 0) {
            got = (uint64_t)r < n ? (uint64_t)r : n;
        }
    }
    DVDClose(&fi);
    return got;
}

static uint32_t be32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* A reference to a disc archive's piece: battle / local (the offset tables), scene (event.c's table) or monster (MONSTER.MRG member,
 * 512 KB apart, the archive's own length from its header). 1 = parsed; 0 with why; -1 = not a reference (a file of the mod). */
static int parse_ref(const char* text, AssetRef* a, char* why, size_t why_size)
{
    int n = -1, used = 0;

    memset(a, 0, sizeof(*a));
    snprintf(a->text, sizeof(a->text), "%s", text);
    a->kind = ASSET_DISC;
    if (strncmp(text, "battle:", 7) == 0 || strncmp(text, "local:", 6) == 0) {
        return port_stages_parse_ref(text, a->disc_path, sizeof(a->disc_path), &a->disc_off, &a->size, why, why_size) ? 1 : 0;
    }
    if (strncmp(text, "scene:", 6) == 0) {
        if (sscanf(text + 6, "%d%n", &n, &used) != 1 || text[6 + used] != '\0' || n < 0 || n > 23) {
            snprintf(why, why_size, "\"%s\": a cut-scene model is scene:<n>, n 0 to 23 (Model/SCENE.MRG)", text);
            return 0;
        }
        if (evt_scene_mrg_offsets[n + 1] <= evt_scene_mrg_offsets[n]) {
            snprintf(why, why_size, "\"%s\": model %d of Model/SCENE.MRG is empty", text, n);
            return 0;
        }
        snprintf(a->disc_path, sizeof(a->disc_path), "Model/SCENE.MRG");
        a->disc_off = evt_scene_mrg_offsets[n];
        a->size = evt_scene_mrg_offsets[n + 1] - evt_scene_mrg_offsets[n];
        return 1;
    }
    if (strncmp(text, "monster:", 8) == 0) {
        uint8_t hdr[0x20];

        if (sscanf(text + 8, "%d%n", &n, &used) != 1 || text[8 + used] != '\0' || n < 0 || n >= MONSTER_RECORDS) {
            snprintf(why, why_size, "\"%s\": a monster is monster:<id>, the id 0 to %d (its record of Model/MONSTER.MRG)", text, MONSTER_RECORDS - 1);
            return 0;
        }
        snprintf(a->disc_path, sizeof(a->disc_path), "Model/MONSTER.MRG");
        a->disc_off = (uint32_t)n << 19;
        if (read_disc(a->disc_path, a->disc_off, hdr, sizeof(hdr)) != sizeof(hdr) || be32(hdr) < 0x20 || be32(hdr) > 0x80000) {
            snprintf(why, why_size, "\"%s\": record %d of Model/MONSTER.MRG holds no model", text, n);
            return 0;
        }
        a->size = be32(hdr);
        a->monster = 1;
        return 1;
    }
    return -1;
}

static uint8_t* load_asset(const AssetRef* a, uint32_t* size)
{
    uint8_t* b;

    *size = 0;
    if (a->kind == ASSET_DISC) {
        b = (uint8_t*)malloc(a->size ? a->size : 1);
        if (b == NULL) {
            return NULL;
        }
        if (read_disc(a->disc_path, a->disc_off, b, a->size) != a->size) {
            free(b);
            return NULL;
        }
        *size = a->size;
        return b;
    } else {
        size_t n = 0;
        void* f = SDL_LoadFile(a->text, &n);

        if (f == NULL || n == 0 || n > PORT_SCENE_BUFFER_SIZE) {
            SDL_free(f);
            return NULL;
        }
        b = (uint8_t*)malloc(n);
        if (b != NULL) {
            memcpy(b, f, n);
            *size = (uint32_t)n;
        }
        SDL_free(f);
        return b;
    }
}

/* The scan's reads of disc pieces, remembered by reference (50 props of one piece read it once). */
typedef struct InfoCache {
    char text[64];
    int ok;
    PortPropAssetInfo info;
    char why[200];
} InfoCache;
static InfoCache g_info_cache[64];
static int g_info_next;

int port_props_check_asset(const char* mod_canon, const char* mod_dir, PortDataEdit* e, char* why, size_t why_size)
{
    AssetRef a;
    int r = parse_ref(e->text, &a, why, why_size);
    uint32_t size;
    uint8_t* b;
    int i, ok;
    PortPropAssetInfo info;
    char sub[200];

    if (r == 0) {
        return 0;
    }
    if (r > 0) {
        for (i = 0; i < 64; i++) {
            if (strcmp(g_info_cache[i].text, e->text) == 0) {
                if (!g_info_cache[i].ok) {
                    snprintf(why, why_size, "\"%s\": %s", e->text, g_info_cache[i].why);
                }
                return g_info_cache[i].ok;
            }
        }
    } else {
        char full[900], canon[900];
        SDL_PathInfo pi;

        if (!port_mods_rel_path_ok(e->text)) {
            snprintf(why, why_size, "\"%s\" is not a reference (battle:, local:, scene:, monster:) nor a usable path inside the mod's folder", e->text);
            return 0;
        }
        snprintf(full, sizeof(full), "%s/%s", mod_dir, e->text);
        if (!SDL_GetPathInfo(full, &pi) || pi.type != SDL_PATHTYPE_FILE) {
            snprintf(why, why_size, "the file %s does not exist", e->text);
            return 0;
        }
        if (!port_fs_canonical(full, canon, sizeof(canon)) || !port_fs_within(mod_canon, canon)) {
            snprintf(why, why_size, "%s is a link that leaves the mod's folder", e->text);
            return 0;
        }
        if (pi.size == 0 || pi.size > PORT_SCENE_BUFFER_SIZE) {
            snprintf(why, why_size, "%s has %llu bytes; a prop's archive holds 1 to %u", e->text, (unsigned long long)pi.size,
                     (unsigned)PORT_SCENE_BUFFER_SIZE);
            return 0;
        }
        a.kind = ASSET_FILE;
        snprintf(a.text, sizeof(a.text), "%s", canon);
    }
    b = load_asset(&a, &size);
    if (b == NULL) {
        snprintf(sub, sizeof(sub), "cannot read it");
        ok = 0;
    } else {
        ok = port_props_asset_info(b, size, &info, sub, sizeof(sub));
        if (ok && a.kind == ASSET_FILE) {
            ok = port_texref_check(b, size, NULL, sub, sizeof(sub)); /* its texture references, if any (port_texref.h) */
        }
        free(b);
    }
    if (r > 0 && strlen(e->text) < sizeof(g_info_cache[0].text)) {
        InfoCache* c = &g_info_cache[g_info_next++ % 64];

        snprintf(c->text, sizeof(c->text), "%s", e->text);
        c->ok = ok;
        c->info = info;
        snprintf(c->why, sizeof(c->why), "%s", sub);
    }
    if (!ok) {
        snprintf(why, why_size, "\"%s\": %s", e->text, sub);
        return 0;
    }
    if (r < 0) {
        size_t n = strlen(a.text) + 1;
        char* t = (char*)malloc(n);

        if (t == NULL) {
            abort();
        }
        memcpy(t, a.text, n);
        free(e->text);
        e->text = t; /* the canonical host path */
        e->ivalue = size;
    }
    return 1;
}

/* ---- the plan ----------------------------------------------------------------------------------------------------------------- */

typedef struct Prop {
    int index;
    int asset; /* index into the plan's assets, -1 = none given */
    int part;
    float pos[3], rot[3], scale[3];
    int group;
} Prop;

typedef struct Group {
    int index;
    int mod_pos;
    char mod_name[96];
    int place_req, replace, show[3], fog, shadow;
    Prop* props;
    int n_props, cap_props;
    int n_assets;
    int* assets;       /* the plan's asset indices it uses, each once */
    uint32_t size;     /* its archive's bytes */
    int ok;            /* built */
    int placement;     /* after the layout, -1 = none */
    int model_id;
} Group;

typedef struct Place {
    int battle, id;
    Group* groups;
    int n_groups, cap_groups;
    int laid;
    uint64_t dl_bytes; /* display-list bytes of its props (PORT_PROPS_DL_BYTES_PER_PLACE) */
    uint32_t offsets[N_PIECES + 1];
} Place;

struct PortPropsPlan {
    Place* places;
    int n_places, cap_places;
    AssetRef* assets;
    int n_assets, cap_assets;
};

#define GROW(v, n, cap)                                                                       \
    do {                                                                                      \
        if ((n) >= (cap)) {                                                                   \
            int c_ = (cap) ? (cap) * 2 : 8;                                                   \
            void* p_ = realloc((v), (size_t)c_ * sizeof(*(v)));                               \
            if (p_ == NULL) {                                                                 \
                abort();                                                                      \
            }                                                                                 \
            (v) = p_;                                                                         \
            (cap) = c_;                                                                       \
        }                                                                                     \
    } while (0)

static void notef(PortPropsNoteFn note, void* user, int pos, int level, const char* fmt, ...)
{
    char text[600];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    if (note != NULL) {
        note(user, pos, level, text);
    } else {
        printf("[props] %s\n", text);
    }
}

static const char* place_name(const Place* pl, char* buf, size_t n)
{
    snprintf(buf, n, "props.%s.%d", pl->battle ? "arena" : "stage", pl->id);
    return buf;
}

static Place* find_place(PortPropsPlan* p, int battle, int id, int add)
{
    int i;

    for (i = 0; i < p->n_places; i++) {
        if (p->places[i].battle == battle && p->places[i].id == id) {
            return &p->places[i];
        }
    }
    if (!add) {
        return NULL;
    }
    GROW(p->places, p->n_places, p->cap_places);
    memset(&p->places[p->n_places], 0, sizeof(Place));
    p->places[p->n_places].battle = battle;
    p->places[p->n_places].id = id;
    return &p->places[p->n_places++];
}

static Group* find_group(Place* pl, int mod_pos, const char* mod_name, int index)
{
    int i;
    Group* g;

    for (i = 0; i < pl->n_groups; i++) {
        if (pl->groups[i].mod_pos == mod_pos && pl->groups[i].index == index) {
            return &pl->groups[i];
        }
    }
    GROW(pl->groups, pl->n_groups, pl->cap_groups);
    g = &pl->groups[pl->n_groups++];
    memset(g, 0, sizeof(*g));
    g->index = index;
    g->mod_pos = mod_pos;
    snprintf(g->mod_name, sizeof(g->mod_name), "%s", mod_name);
    g->place_req = -1;
    g->show[0] = g->show[1] = g->show[2] = 1;
    g->fog = 1;
    g->placement = -1;
    return g;
}

static int asset_index(PortPropsPlan* p, const char* text)
{
    int i;
    AssetRef a;
    char why[200];
    int r;

    for (i = 0; i < p->n_assets; i++) {
        if (strcmp(p->assets[i].text, text) == 0) {
            return i;
        }
    }
    r = parse_ref(text, &a, why, sizeof(why));
    if (r == 0) {
        return -1;
    }
    if (r < 0) {
        memset(&a, 0, sizeof(a));
        a.kind = ASSET_FILE;
        snprintf(a.text, sizeof(a.text), "%s", text);
    }
    GROW(p->assets, p->n_assets, p->cap_assets);
    p->assets[p->n_assets] = a;
    return p->n_assets++;
}

/* A prop of a mod's place, by its index (added when new). The props of one mod and place are kept per index; their group is applied
 * after every entry is read. */
typedef struct ModProps {
    int battle, id, mod_pos;
    char mod_name[96];
    Prop* v;
    int n, cap;
} ModProps;

static Prop* mod_prop(ModProps* mp, int index)
{
    int i;
    Prop* pr;

    for (i = 0; i < mp->n; i++) {
        if (mp->v[i].index == index) {
            return &mp->v[i];
        }
    }
    GROW(mp->v, mp->n, mp->cap);
    pr = &mp->v[mp->n++];
    memset(pr, 0, sizeof(*pr));
    pr->index = index;
    pr->asset = -1;
    pr->part = -1;
    pr->scale[0] = pr->scale[1] = pr->scale[2] = 1.0f;
    return pr;
}

static int cmp_prop(const void* a, const void* b)
{
    return ((const Prop*)a)->index - ((const Prop*)b)->index;
}

static int cmp_group(const void* a, const void* b)
{
    const Group* x = (const Group*)a;
    const Group* y = (const Group*)b;

    return x->mod_pos != y->mod_pos ? x->mod_pos - y->mod_pos : x->index - y->index;
}

static void group_free(Group* g)
{
    free(g->props);
    free(g->assets);
}

void port_props_plan_free(PortPropsPlan* p)
{
    int i, k;

    if (p == NULL) {
        return;
    }
    for (i = 0; i < p->n_places; i++) {
        for (k = 0; k < p->places[i].n_groups; k++) {
            group_free(&p->places[i].groups[k]);
        }
        free(p->places[i].groups);
    }
    free(p->places);
    free(p->assets);
    free(p);
}

/* Builds group g's archive. 1 = built (*out malloc'd). */
static int build_group(const PortPropsPlan* p, const Place* pl, const Group* g, uint8_t** out, uint32_t* out_size, char* why, size_t why_size)
{
    PortPropBuildAsset* as;
    PortPropBuildItem* items;
    int i, k, ok = 0;

    as = (PortPropBuildAsset*)calloc((size_t)(g->n_assets ? g->n_assets : 1), sizeof(*as));
    items = (PortPropBuildItem*)calloc((size_t)(g->n_props ? g->n_props : 1), sizeof(*items));
    if (as == NULL || items == NULL) {
        free(as);
        free(items);
        snprintf(why, why_size, "out of memory");
        return 0;
    }
    for (k = 0; k < g->n_assets; k++) {
        as[k].bytes = load_asset(&p->assets[g->assets[k]], &as[k].size);
        if (as[k].bytes == NULL) {
            snprintf(why, why_size, "cannot read %s", p->assets[g->assets[k]].text);
            goto done;
        }
        if (p->assets[g->assets[k]].kind == ASSET_FILE) { /* a file of the mod: its texture references take the disc's pixels now */
            char sub[300];

            if (port_texref_fill(as[k].bytes, as[k].size, p->assets[g->assets[k]].text, sub, sizeof(sub)) < 0) {
                snprintf(why, why_size, "%s: %s", p->assets[g->assets[k]].text, sub);
                goto done;
            }
        }
    }
    for (i = 0; i < g->n_props; i++) {
        const Prop* pr = &g->props[i];
        PortPropBuildItem* it = &items[i];
        float s = pl->battle ? 1.0f : 1.0f / MAP_SCALE; /* a stage's slot is drawn at the map's scale: positions are world units */

        for (k = 0; k < g->n_assets && g->assets[k] != pr->asset; k++) {
        }
        it->asset = k;
        it->part = pr->part;
        for (k = 0; k < 3; k++) {
            it->pos[k] = pr->pos[k] * s;
            it->rot[k] = pr->rot[k] * 3.14159265f / 180.0f;
            it->scale[k] = pr->scale[k];
        }
    }
    ok = port_props_build(as, g->n_assets, items, g->n_props, out, out_size, why, why_size);
done:
    for (k = 0; k < g->n_assets; k++) {
        free((void*)as[k].bytes);
    }
    free(as);
    free(items);
    return ok;
}

PortPropsPlan* port_props_plan(const PortDataSet* s, PortPropsNoteFn note, void* user)
{
    PortPropsPlan* p;
    ModProps* mps = NULL;
    int n_mps = 0, cap_mps = 0;
    int i, k, j, n = port_dataset_edit_count(s);
    char pn[40];

    p = (PortPropsPlan*)calloc(1, sizeof(*p));
    if (p == NULL) {
        abort();
    }
    /* 1. every entry into its mod's place: groups directly, props by index */
    for (i = 0; i < n; i++) {
        int mod_pos;
        const char* mod_name;
        const PortDataEdit* e = port_dataset_edit(s, i, &mod_pos, &mod_name);
        ModProps* mp = NULL;

        if (e == NULL || e->kind != PORT_EDIT_PROPS) {
            continue;
        }
        if (e->props_attr >= PORT_PROPS_ATTR_G_PLACE) {
            Place* pl = find_place(p, e->props_battle, e->props_id, 1);
            Group* g = find_group(pl, mod_pos, mod_name, e->props_index);

            switch (e->props_attr) {
            case PORT_PROPS_ATTR_G_PLACE:
                g->place_req = (int)e->ivalue;
                break;
            case PORT_PROPS_ATTR_G_REPLACE:
                g->replace = (int)e->ivalue;
                break;
            case PORT_PROPS_ATTR_G_SHOW:
                for (k = 0; k < 3; k++) {
                    g->show[k] = e->props_vec[k] != 0.0f;
                }
                break;
            case PORT_PROPS_ATTR_G_FOG:
                g->fog = (int)e->ivalue;
                break;
            case PORT_PROPS_ATTR_G_SHADOW:
                g->shadow = (int)e->ivalue;
                break;
            }
            continue;
        }
        for (k = 0; k < n_mps; k++) {
            if (mps[k].battle == e->props_battle && mps[k].id == e->props_id && mps[k].mod_pos == mod_pos) {
                mp = &mps[k];
                break;
            }
        }
        if (mp == NULL) {
            GROW(mps, n_mps, cap_mps);
            mp = &mps[n_mps++];
            memset(mp, 0, sizeof(*mp));
            mp->battle = e->props_battle;
            mp->id = e->props_id;
            mp->mod_pos = mod_pos;
            snprintf(mp->mod_name, sizeof(mp->mod_name), "%s", mod_name);
        }
        {
            Prop* pr = mod_prop(mp, e->props_index);

            switch (e->props_attr) {
            case PORT_PROPS_ATTR_ASSET:
                pr->asset = asset_index(p, e->text);
                break;
            case PORT_PROPS_ATTR_PART:
                pr->part = (int)e->ivalue;
                break;
            case PORT_PROPS_ATTR_GROUP:
                pr->group = (int)e->ivalue;
                break;
            case PORT_PROPS_ATTR_POS:
                memcpy(pr->pos, e->props_vec, sizeof(pr->pos));
                break;
            case PORT_PROPS_ATTR_ROT:
                memcpy(pr->rot, e->props_vec, sizeof(pr->rot));
                break;
            case PORT_PROPS_ATTR_SCALE:
                memcpy(pr->scale, e->props_vec, sizeof(pr->scale));
                break;
            }
        }
    }

    /* 2. the props into their groups, in index order, within the limits */
    for (k = 0; k < n_mps; k++) {
        ModProps* mp = &mps[k];
        Place* pl = find_place(p, mp->battle, mp->id, 1);

        place_name(pl, pn, sizeof(pn));
        qsort(mp->v, (size_t)mp->n, sizeof(Prop), cmp_prop);
        for (i = 0; i < mp->n; i++) {
            Prop* pr = &mp->v[i];
            Group* g;

            if (pr->asset < 0) {
                notef(note, user, mp->mod_pos, 1, "%s.prop.%d has no usable asset; the prop is left out", pn, pr->index);
                continue;
            }
            g = find_group(pl, mp->mod_pos, mp->mod_name, pr->group);
            GROW(g->props, g->n_props, g->cap_props);
            g->props[g->n_props++] = *pr;
        }
        free(mp->v);
    }
    free(mps);

    /* 3. per place: the limits, the assets read and checked, every group built once (its size) */
    for (i = 0; i < p->n_places; i++) {
        Place* pl = &p->places[i];
        int total = 0, monsters = 0, meshes = 0, joints = 0;
        uint64_t dl = 0;

        place_name(pl, pn, sizeof(pn));
        qsort(pl->groups, (size_t)pl->n_groups, sizeof(Group), cmp_group);
        for (k = 0; k < pl->n_groups; k++) {
            Group* g = &pl->groups[k];
            int w = 0;

            for (j = 0; j < g->n_props; j++) {
                Prop* pr = &g->props[j];
                AssetRef* a = &p->assets[pr->asset];
                uint32_t part_dl = 0;

                if (!a->ok) {
                    uint32_t size;
                    uint8_t* b = load_asset(a, &size);
                    char why[200];

                    if (b == NULL) {
                        notef(note, user, g->mod_pos, 2, "%s.prop.%d: cannot read %s; the prop is left out", pn, pr->index, a->text);
                        continue;
                    }
                    a->ok = port_props_asset_info(b, size, &a->info, why, sizeof(why)) ? 1 : -1;
                    if (a->ok > 0) {
                        printf("[props] asset %s: %d model set(s), %d joints, %d meshes (%u display-list bytes), animation set %d, %d "
                               "animation(s) naming a joint, refs %d\n",
                               a->text, a->info.model_sets, a->info.joints, a->info.dobjs, (unsigned)a->info.dl_bytes, a->info.anim_set,
                               a->info.anim_refs, a->info.has_refs);
                    }
                    if (a->ok < 0) {
                        notef(note, user, g->mod_pos, 2, "%s.prop.%d: %s: %s; the prop is left out", pn, pr->index, a->text, why);
                    }
                    free(b);
                }
                if (a->ok < 0) {
                    continue;
                }
                if (pr->part >= 0) {
                    uint32_t size;
                    uint8_t* b = load_asset(a, &size);
                    char why[200];
                    int ok = b != NULL && port_props_part_ok(b, size, pr->part, &part_dl, why, sizeof(why));

                    free(b);
                    if (!ok) {
                        notef(note, user, g->mod_pos, 2, "%s.prop.%d: %s, part %d: %s; the prop is left out", pn, pr->index, a->text, pr->part,
                              b == NULL ? "cannot read it" : why);
                        continue;
                    }
                }
                if (total >= PORT_PROPS_PER_PLACE) {
                    notef(note, user, g->mod_pos, 2, "%s.prop.%d: the place already has %d props, the limit; the prop is left out", pn, pr->index,
                          PORT_PROPS_PER_PLACE);
                    continue;
                }
                if (a->monster && monsters >= PORT_PROPS_MONSTERS_PER_PLACE) {
                    notef(note, user, g->mod_pos, 2, "%s.prop.%d: the place already has %d monster props, the limit; the prop is left out", pn,
                          pr->index, PORT_PROPS_MONSTERS_PER_PLACE);
                    continue;
                }
                {
                    int pm = pr->part >= 0 ? 1 : a->info.dobjs, pj = pr->part >= 0 ? 8 : a->info.joints;
                    uint32_t pd = pr->part >= 0 ? part_dl : a->info.dl_bytes;

                    if (meshes + pm > PORT_PROPS_MESHES_PER_PLACE || joints + pj > PORT_PROPS_JOINTS_PER_PLACE) {
                        notef(note, user, g->mod_pos, 2,
                              "%s.prop.%d: the place's props would pass %d meshes or %d joints (the frame time and the game's heap); the prop is "
                              "left out",
                              pn, pr->index, PORT_PROPS_MESHES_PER_PLACE, PORT_PROPS_JOINTS_PER_PLACE);
                        continue;
                    }
                    if (dl + pd > PORT_PROPS_DL_BYTES_PER_PLACE) {
                        notef(note, user, g->mod_pos, 2,
                              "%s.prop.%d: the place's props would pass %u MB of display lists (the geometry drawn every frame); the prop "
                              "is left out",
                              pn, pr->index, (unsigned)(PORT_PROPS_DL_BYTES_PER_PLACE >> 20));
                        continue;
                    }
                    meshes += pm;
                    joints += pj;
                    dl += pd;
                    pl->dl_bytes = dl;
                }
                total++;
                monsters += a->monster;
                g->props[w++] = *pr;
            }
            g->n_props = w;
            /* its assets, each once */
            for (j = 0; j < g->n_props; j++) {
                int m, have = 0;

                for (m = 0; m < g->n_assets; m++) {
                    have |= g->assets[m] == g->props[j].asset;
                }
                if (!have) {
                    g->assets = (int*)realloc(g->assets, (size_t)(g->n_assets + 1) * sizeof(int));
                    if (g->assets == NULL) {
                        abort();
                    }
                    g->assets[g->n_assets++] = g->props[j].asset;
                }
            }
            if (g->n_props == 0) {
                if (g->place_req >= 0 || g->replace) {
                    notef(note, user, g->mod_pos, 1, "%s.group.%d has no props; it takes no placement", pn, g->index);
                }
                continue;
            }
            {
                uint8_t* bytes = NULL;
                uint32_t size = 0;
                char why[300];

                if (!build_group(p, pl, g, &bytes, &size, why, sizeof(why))) {
                    notef(note, user, g->mod_pos, 2, "%s.group.%d: the combined model cannot be built (%s); the group is left out", pn, g->index, why);
                    continue;
                }
                free(bytes);
                g->size = size;
                g->ok = 1;
                printf("[props] %s group %d (\"%s\"): %d prop%s from %d asset%s (each read once), a combined model of %u bytes\n", pn, g->index,
                       g->mod_name, g->n_props, g->n_props == 1 ? "" : "s", g->n_assets, g->n_assets == 1 ? "" : "s", (unsigned)size);
            }
        }
    }
    return p;
}

int port_props_place_count(const PortPropsPlan* p)
{
    return p != NULL ? p->n_places : 0;
}

void port_props_place_at(const PortPropsPlan* p, int i, int* battle, int* id)
{
    *battle = p->places[i].battle;
    *id = p->places[i].id;
}

/* ---- the layout of a place ---------------------------------------------------------------------------------------------------- */

static uint32_t g_budget = PORT_SCENE_BUFFER_SIZE; /* the place's archive must fit the scene buffer */

void port_props_test_budget(uint32_t bytes)
{
    g_budget = bytes != 0 ? bytes : PORT_SCENE_BUFFER_SIZE;
}

static int g_next_model_id = PORT_PROPS_MODEL_ID_FIRST;

static int next_model_id(void)
{
    int id = g_next_model_id++;

    if (g_next_model_id > PORT_PROPS_MODEL_ID_LAST) {
        g_next_model_id = PORT_PROPS_MODEL_ID_FIRST;
    }
    return id;
}

/* May a group fill placement i of the place? The map gives placements 9 (the sky), 10-17 (the base models) and 19 (the pointer) jobs of
 * their own; a battle always hides placement 19 (battle_build_arena) and tints 0 and 1 in the God-summon arenas. */
static int placement_usable(const Place* pl, int like, int i)
{
    if (pl->battle) {
        if (i == 19) {
            return 0;
        }
        if (pl->id == 10 && i == 2) {
            return 0; /* arena 10's screens: model id 0x2710, which scene_draw_3d draws as twelve quads of the main texture, not as a model */
        }
        if ((like == 14 || like == 17 || like == 18) && i < 2) {
            return 0;
        }
        return 1;
    }
    return i <= 8 || i == 18;
}

int port_props_layout(PortPropsPlan* p, int i, int like, const PortPropsPiece base[20], PortPropsPiece out[20], uint32_t offsets[21],
                      PortPropsNoteFn note, void* user)
{
    Place* pl;
    int taken[N_PIECES];
    int k, j, any = 0;
    uint64_t total = 0;
    char pn[40];

    if (p == NULL || i < 0 || i >= p->n_places) {
        return 0;
    }
    pl = &p->places[i];
    place_name(pl, pn, sizeof(pn));
    memcpy(out, base, sizeof(PortPropsPiece) * N_PIECES);
    for (j = 0; j < N_PIECES; j++) {
        taken[j] = base[j].kind != PORT_PIECE_NONE ? -1 : 0; /* -1 a piece, 0 free, k + 1 group k */
        if (base[j].kind != PORT_PIECE_NONE) {
            total += (base[j].size + 31u) & ~31u;
        }
    }
    for (k = 0; k < pl->n_groups; k++) {
        Group* g = &pl->groups[k];
        int at = -1;

        g->placement = -1;
        if (!g->ok) {
            continue;
        }
        if (g->place_req >= 0) {
            int r = g->place_req;

            if (!placement_usable(pl, like, r)) {
                notef(note, user, g->mod_pos, 2, "%s.group.%d.place = %d: %s; the group is left out", pn, g->index, r,
                      pl->battle ? (r == 19 ? "a battle always hides placement 19"
                                            : r == 2 && pl->id == 10 ? "arena 10's placement 2 holds its screens (model id 10000, drawn as quads)"
                                                                     : "placements 0 and 1 take the God-summon tint in this arena")
                                 : "on a map placement 9 is the sky, 10 to 17 the base models and 19 the pointer");
                continue;
            }
            if (taken[r] > 0) {
                const Group* o = &pl->groups[taken[r] - 1];

                notef(note, user, -1, 1, "%s: \"%s\" group %d and \"%s\" group %d both ask for placement %d; the second takes the "
                      "first free placement", pn, o->mod_name, o->index, g->mod_name, g->index, r);
            } else if (taken[r] < 0 && !g->replace) {
                notef(note, user, g->mod_pos, 2, "%s.group.%d.place = %d holds a piece of the place; set group.%d.replace = true to put the props "
                      "there instead, or leave place out for a free placement; the group is left out", pn, g->index, r, g->index);
                continue;
            } else {
                at = r;
            }
        }
        if (at < 0) {
            for (j = 0; j < N_PIECES; j++) {
                if (taken[j] == 0 && placement_usable(pl, like, j)) {
                    at = j;
                    break;
                }
            }
        }
        if (at < 0) {
            notef(note, user, g->mod_pos, 2, "%s.group.%d: the place has no free placement left (each group fills one); the group is left out", pn,
                  g->index);
            continue;
        }
        {
            uint64_t old = taken[at] < 0 ? (base[at].size + 31u) & ~31u : 0;
            uint64_t add = (g->size + 31u) & ~31u;

            if (total - old + add > g_budget) {
                notef(note, user, g->mod_pos, 2, "%s.group.%d: the place's scenery would pass the scene buffer (%u of %u bytes); the group is left out",
                      pn, g->index, (unsigned)(total - old + add), (unsigned)g_budget);
                continue;
            }
            total = total - old + add;
        }
        if (taken[at] < 0) {
            printf("[props] %s group %d (\"%s\") replaces the piece of placement %d\n", pn, g->index, g->mod_name, at);
        }
        taken[at] = k + 1;
        g->placement = at;
        g->model_id = next_model_id();
        memset(&out[at], 0, sizeof(out[at]));
        out[at].kind = PORT_PIECE_PROPS;
        out[at].size = g->size;
        out[at].mod = g->mod_pos;
        out[at].model_id = g->model_id;
        any = 1;
    }
    {
        uint32_t cur = 0;

        for (j = 0; j < N_PIECES; j++) {
            offsets[j] = cur;
            if (out[j].kind != PORT_PIECE_NONE) {
                cur += (out[j].size + 31u) & ~31u;
            }
        }
        offsets[N_PIECES] = cur;
    }
    memcpy(pl->offsets, offsets, sizeof(pl->offsets));
    pl->laid = any;
    return any;
}

/* ---- serving the combined models ---------------------------------------------------------------------------------------------- */

static PortPropsPlan* g_live;

typedef struct Built {
    int model_id;
    uint8_t* bytes;
    uint32_t size;
} Built;
static Built g_built[4];
static int g_built_next;

static Group* live_group(int model_id, Place** where)
{
    int i, k;

    for (i = 0; g_live != NULL && i < g_live->n_places; i++) {
        for (k = 0; k < g_live->places[i].n_groups; k++) {
            Group* g = &g_live->places[i].groups[k];

            if (g->placement >= 0 && g->model_id == model_id) {
                if (where != NULL) {
                    *where = &g_live->places[i];
                }
                return g;
            }
        }
    }
    return NULL;
}

uint64_t port_props_record_read(int model_id, uint64_t rel, uint8_t* dst, uint64_t n)
{
    Place* pl = NULL;
    Group* g = live_group(model_id, &pl);
    Built* b = NULL;
    int i;
    uint64_t take;

    for (i = 0; i < 4; i++) {
        if (g_built[i].bytes != NULL && g_built[i].model_id == model_id) {
            b = &g_built[i];
        }
    }
    if (b == NULL && g != NULL) {
        uint8_t* bytes = NULL;
        uint32_t size = 0;
        char why[300];

        if (build_group(g_live, pl, g, &bytes, &size, why, sizeof(why)) && size == g->size) {
            char pn[40];

            b = &g_built[g_built_next++ % 4];
            free(b->bytes);
            b->model_id = model_id;
            b->bytes = bytes;
            b->size = size;
            printf("[props] built model %d for %s placement %d: %d prop%s from %d shared asset%s (each loaded once), %u bytes\n", model_id,
                   place_name(pl, pn, sizeof(pn)), g->placement, g->n_props, g->n_props == 1 ? "" : "s", g->n_assets, g->n_assets == 1 ? "" : "s",
                   (unsigned)size);
        } else {
            free(bytes);
            fprintf(stderr, "[props] model %d cannot be built again (%s)\n", model_id, why);
        }
    }
    take = 0;
    if (b != NULL && rel < b->size) {
        take = b->size - rel < n ? b->size - rel : n;
        memcpy(dst, b->bytes + rel, (size_t)take);
    }
    if (take < n) {
        memset(dst + take, 0, (size_t)(n - take));
    }
    return take;
}

/* ---- install ------------------------------------------------------------------------------------------------------------------ */

static ModelPlacement* placement_of(int battle, int id, int i)
{
    if (battle) {
        ArenaDef* ad = id < PORT_ARENA_DISC_COUNT ? (ArenaDef*)port_data_arena_defs() + id : (ArenaDef*)port_arena_def(id);

        return ad != NULL ? &ad->place[i] : NULL;
    }
    return &((StageDef*)((uint8_t*)&stage_table + (size_t)id * sizeof(StageDef)))->place[i];
}

static uint32_t* offsets_of(int battle, int id)
{
    if (battle) {
        return id < 20 ? g_arena_scene_offsets[id] : port_arena_scene_offsets(id);
    }
    return id < 30 ? g_stage_scene_offsets[id] : NULL;
}

void port_props_reset(void)
{
    int i;

    snapshot();
    for (i = 0; i < 19; i++) {
        memcpy(g_arena_scene_offsets[i], g_disc_arena[i], sizeof(g_disc_arena[i]));
    }
    for (i = 0; i < 23; i++) {
        memcpy(g_stage_scene_offsets[i], g_disc_stage[i], sizeof(g_disc_stage[i]));
    }
    g_live = NULL;
}

void port_props_install(PortPropsPlan* p)
{
    int i, k, groups = 0;

    snapshot();
    g_live = p;
    for (i = 0; p != NULL && i < p->n_places; i++) {
        Place* pl = &p->places[i];
        uint32_t* t;

        if (!pl->laid) {
            continue;
        }
        t = offsets_of(pl->battle, pl->id);
        if (t == NULL) {
            continue;
        }
        memcpy(t, pl->offsets, sizeof(pl->offsets));
        for (k = 0; k < pl->n_groups; k++) {
            const Group* g = &pl->groups[k];
            ModelPlacement* mp;
            int b;

            if (g->placement < 0) {
                continue;
            }
            mp = placement_of(pl->battle, pl->id, g->placement);
            if (mp == NULL) {
                continue;
            }
            memset(mp, 0, sizeof(*mp));
            mp->model_id = (u16)g->model_id;
            if (pl->battle) {
                /* flags_e bit 2t + 1: shown at time t; fog of time t: bit 6 + t of (flags_e << 8 | flags_f); shadow: flags_f bit 3 + t */
                for (b = 0; b < 3; b++) {
                    if (g->show[b]) {
                        mp->flags_e |= (u8)(1 << (2 * b + 1));
                    }
                    if (g->shadow) {
                        mp->flags_f |= (u8)(1 << (3 + b));
                    }
                }
                if (g->fog) {
                    mp->flags_f |= 0xC0;
                    mp->flags_e |= 1;
                }
            } else {
                /* the map reads the day bits only (shown, fog, shadow); the times of day are port_props_tick's */
                mp->flags_e = 2;
                mp->flags_f = (u8)((g->fog ? 0x40 : 0) | (g->shadow ? 0x08 : 0));
            }
            groups++;
            printf("[props] props.%s.%d group %d (\"%s\") fills placement %d as model %d (%u bytes)\n", pl->battle ? "arena" : "stage", pl->id,
                   g->index, g->mod_name, g->placement, g->model_id, (unsigned)g->size);
        }
    }
    for (i = 0; i < 4; i++) {
        free(g_built[i].bytes);
        g_built[i].bytes = NULL;
    }
    (void)groups;
    /* Room in Aurora's per-frame vertex and index buffers for the heaviest place's props on top of the starting sizes (5 and
     * 2 MiB, more than any retail scene takes), before a frame draws them: otherwise the first frame that passes a buffer loses
     * its last draws and the buffers grow for the next (Aurora patch 0004; props.md "The budget"). */
    {
        uint64_t max_dl = 0;

        for (i = 0; p != NULL && i < p->n_places; i++) {
            if (p->places[i].laid && p->places[i].dl_bytes > max_dl) {
                max_dl = p->places[i].dl_bytes;
            }
        }
        if (max_dl > 0) {
            aurora_reserve_frame_buffers((uint32_t)((5u << 20) + max_dl), (uint32_t)((2u << 20) + max_dl));
        }
    }
}

/* ---- the map's times of day ----------------------------------------------------------------------------------------------- */

static unsigned char g_hidden[MODEL_SLOT_COUNT];
static int g_traced[MODEL_SLOT_COUNT];

/* PORT_PROPS_TRACE=1: once per loaded group, where its props' roots are in the world (a development aid). */
static void trace_slots(void)
{
    static int on = -1;
    int slot;

    if (on < 0) {
        on = SDL_getenv("PORT_PROPS_TRACE") != NULL;
    }
    if (!on) {
        return;
    }
    for (slot = 0x14; slot < MODEL_SLOT_COUNT; slot++) {
        ModelSlot* m = g_model_slots[slot];
        int id = model_get_id(slot), k = 0;
        HSD_JObj* w;

        if (m == NULL || id < PORT_PROPS_MODEL_ID_FIRST || m->state < 0 || m->loading || m->jobj == NULL) {
            continue;
        }
        if (g_traced[slot] == id) {
            continue;
        }
        g_traced[slot] = id;
        printf("[props] trace slot 0x%X model %d: visible %d, %d joints, %d pobjs, anim set %d (%u frames), heap free %d\n", slot, id,
               model_get_visible_flag(slot), (int)m->joint_count, (int)m->pobj_count, (int)m->anim.set[0], (unsigned)m->anim_length[m->anim.set[0]],
               (int)OSCheckHeap(HSD_GetHeap()));
        for (w = m->jobj->child; w != NULL && k < 64; w = w->next, k++) {
            Vec3 p = { 0, 0, 0 };

            if (w->child != NULL) {
                HSD_JObjSetupMatrix(w->child);
                HSD_MtxGetTranslate(w->child->mtx, &p);
            }
            printf("[props]   copy %d: flags 0x%08X, root at (%.1f, %.1f, %.1f), root flags 0x%08X\n", k, (unsigned)w->flags, p.x, p.y, p.z,
                   w->child != NULL ? (unsigned)w->child->flags : 0u);
        }
    }
}

/* PORT_SCENE_ANIM_TRACE=1: once a second on the map, the animation frame of every scenery slot that plays one (a development aid: the
 * water's texture scrolls of port/docs/vanilla-ground.md, a prop group's animations). */
static void trace_scene_anims(void)
{
    static int on = -1;
    static unsigned tick;
    int slot;

    if (on < 0) {
        on = SDL_getenv("PORT_SCENE_ANIM_TRACE") != NULL;
    }
    if (!on || g_sys.cur_scene != SCENE_MAP || (tick++ % 30) != 0) {
        return;
    }
    for (slot = 0x14; slot < 0x28; slot++) {
        const ModelSlot* m = g_model_slots[slot];
        int set;

        if (m == NULL || m->state < 0 || m->loading || m->jobj == NULL) {
            continue;
        }
        set = m->anim.set[0];
        if (set < 0 || set >= 9 || m->anim_length[set] == 0) {
            continue;
        }
        printf("[scene] slot 0x%X (placement %d) model %d: animation set %d at frame %.1f of %u\n", slot, slot - 0x14, model_get_id(slot), set,
               (double)m->anim.chan[0].frame, (unsigned)m->anim_length[set]);
    }
}

void port_props_tick(void)
{
    int slot, env, h;

    trace_slots();
    trace_scene_anims();
    if (g_live == NULL || g_sys.cur_scene != SCENE_MAP) {
        memset(g_hidden, 0, sizeof(g_hidden));
        return;
    }
    h = g_map.hour;
    env = h >= 7 && h < 17 ? 0 : h >= 17 && h < 19 ? 1 : 2; /* the clock keys 07:00, 17:00, 19:00 (map_env_unpack) */
    for (slot = 0x14; slot < MODEL_SLOT_COUNT; slot++) {
        int id = model_get_id(slot);
        Place* pl = NULL;
        Group* g;

        if (id < PORT_PROPS_MODEL_ID_FIRST || (g = live_group(id, &pl)) == NULL || pl->battle) {
            g_hidden[slot] = 0;
            continue;
        }
        if (!g->show[env] && model_get_visible_flag(slot)) {
            model_set_visible(slot, 0);
            g_hidden[slot] = 1;
        } else if (g->show[env] && g_hidden[slot]) {
            model_set_visible(slot, 1);
            g_hidden[slot] = 0;
        }
    }
}

/* ---- dump and stats ----------------------------------------------------------------------------------------------------------- */

void port_props_dump(FILE* f)
{
    int i, k, j, m;

    if (g_live == NULL || g_live->n_places == 0) {
        return;
    }
    fprintf(f, "\n# Props (port/docs/props.md): every group the installed mods place, as installed. Group numbers are the mods' own; several mods'\n"
               "# groups on one place are listed one after the other (a mod's file holds only its own).\n");
    for (i = 0; i < g_live->n_places; i++) {
        const Place* pl = &g_live->places[i];

        for (k = 0; k < pl->n_groups; k++) {
            const Group* g = &pl->groups[k];

            fprintf(f, "\n# \"%s\" group %d: %d props, %d shared asset(s), combined model %u bytes, ", g->mod_name, g->index, g->n_props, g->n_assets,
                    (unsigned)g->size);
            if (g->placement >= 0) {
                fprintf(f, "placement %d, model id %d\n", g->placement, g->model_id);
            } else {
                fprintf(f, "not placed (see the Mods tab)\n");
            }
            for (m = 0; m < g->n_assets; m++) {
                int uses = 0;

                for (j = 0; j < g->n_props; j++) {
                    uses += g->props[j].asset == g->assets[m];
                }
                fprintf(f, "#   asset %s: %d prop(s)\n", g_live->assets[g->assets[m]].text, uses);
            }
            fprintf(f, "[props.%s.%d]\n", pl->battle ? "arena" : "stage", pl->id);
            fprintf(f, "group.%d.place = %d\ngroup.%d.show = [%s, %s, %s]\ngroup.%d.fog = %s\ngroup.%d.shadow = %s\n", g->index, g->placement, g->index,
                    g->show[0] ? "true" : "false", g->show[1] ? "true" : "false", g->show[2] ? "true" : "false", g->index, g->fog ? "true" : "false",
                    g->index, g->shadow ? "true" : "false");
            for (j = 0; j < g->n_props; j++) {
                const Prop* pr = &g->props[j];

                fprintf(f, "prop.%d.asset = \"%s\"\n", pr->index, g_live->assets[pr->asset].text);
                if (pr->part >= 0) {
                    fprintf(f, "prop.%d.part = %d\n", pr->index, pr->part);
                }
                fprintf(f, "prop.%d.pos = [%g, %g, %g]\nprop.%d.rot = [%g, %g, %g]\nprop.%d.scale = [%g, %g, %g]\nprop.%d.group = %d\n", pr->index,
                        pr->pos[0], pr->pos[1], pr->pos[2], pr->index, pr->rot[0], pr->rot[1], pr->rot[2], pr->index, pr->scale[0], pr->scale[1],
                        pr->scale[2], pr->index, g->index);
            }
        }
    }
}

int port_props_group_stats(int model_id, int* props, int* assets, uint32_t* bytes)
{
    Group* g = live_group(model_id, NULL);

    if (g == NULL) {
        return 0;
    }
    *props = g->n_props;
    *assets = g->n_assets;
    *bytes = g->size;
    return 1;
}
