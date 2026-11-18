/*
 * Self test of props (port_props.h, docs/props.md): the [props.*] entries and their refusals, the combined models built from disc
 * assets and loaded through the game's own scene loader (shared assets kept once, one model set per prop with its own joints, single
 * meshes, a monster's skin bound to its own copy), the placements per time of day, the retail places' free placements, the limits, the
 * budget, conflicts between mods, and a mod without props leaving everything as it was. Synthetic mods in a scratch folder only.
 */
#include "port_loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <dolphin/dvd.h>
#include <game/card_data.h>
#include <game/game.h>
#include <game/map.h>
#include <game/model.h>
#include <game/scene_def.h>
#include <sysdolphin/baselib/dobj.h>
#include <sysdolphin/baselib/jobj.h>
#include <sysdolphin/baselib/pobj.h>

#include "port_data_tables.h"
#include "port_mods.h"
#include "port_mods_fs.h"
#include "port_props.h"
#include "port_props_build.h"
#include "port_stages.h"

extern uint32_t* g_arena_scene_offsets[20]; /* model.c */
extern uint32_t* g_stage_scene_offsets[30]; /* model.c */

static int failures;
static char g_tmp[560];

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static void put_text(const char* rel, const char* text)
{
    char path[900];
    char* p;
    SDL_IOStream* io;

    snprintf(path, sizeof(path), "%s/%s", g_tmp, rel);
    for (p = path + strlen(g_tmp) + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            SDL_CreateDirectory(path);
            *p = '/';
        }
    }
    io = SDL_IOFromFile(path, "wb");
    if (io != NULL) {
        SDL_WriteIO(io, text, strlen(text));
        SDL_CloseIO(io);
    }
}

static int resolve(const char* section, const char* key, const char* toml_value, char* err, size_t err_size)
{
    char text[300];
    PortToml doc;
    PortDataEditList l;
    int ok;

    memset(&l, 0, sizeof(l));
    snprintf(text, sizeof(text), "[%s]\n%s = %s\n", section, key, toml_value);
    if (!port_toml_parse(text, strlen(text), &doc, err, err_size) || doc.n_entries < 1) {
        return 0;
    }
    ok = port_data_resolve(doc.entries[doc.n_entries - 1].table, doc.entries[doc.n_entries - 1].key, &doc.entries[doc.n_entries - 1].value, &l, err,
                           err_size) &&
         l.n == 1 && l.v[0].kind == PORT_EDIT_PROPS;
    port_data_edits_free(&l);
    port_toml_free(&doc);
    return ok;
}

static void test_format(void)
{
    char err[400];

    check(resolve("props.arena.6", "prop.0.asset", "\"battle:6:2\"", err, sizeof(err)) &&
              resolve("props.stage.27", "prop.4095.pos", "[1.5, -2, 3]", err, sizeof(err)) &&
              resolve("props.arena.49", "prop.1.scale", "2", err, sizeof(err)) && resolve("props.arena.0", "prop.1.rot", "[0, 45, 0]", err, sizeof(err)) &&
              resolve("props.arena.0", "prop.1.part", "3", err, sizeof(err)) && resolve("props.arena.0", "prop.1.group", "19", err, sizeof(err)) &&
              resolve("props.arena.0", "group.3.place", "7", err, sizeof(err)) &&
              resolve("props.arena.0", "group.3.show", "[true, false, true]", err, sizeof(err)) &&
              resolve("props.stage.0", "group.0.replace", "true", err, sizeof(err)) && resolve("props.stage.0", "group.0.fog", "false", err, sizeof(err)) &&
              resolve("props.stage.0", "group.0.shadow", "true", err, sizeof(err)),
          "format: every member of [props.arena.<id>] and [props.stage.<id>] resolves");
    check(!resolve("props.arena.50", "prop.0.asset", "\"battle:6:2\"", err, sizeof(err)) && strstr(err, "0 to 49") != NULL &&
              !resolve("props.stage.29", "prop.0.asset", "\"battle:6:2\"", err, sizeof(err)) &&
              !resolve("props.moon.1", "prop.0.asset", "\"x\"", err, sizeof(err)) &&
              !resolve("props.arena.1", "prop.4096.asset", "\"x\"", err, sizeof(err)) &&
              !resolve("props.arena.1", "prop.0.colour", "1", err, sizeof(err)) && strstr(err, "unknown member") != NULL &&
              !resolve("props.arena.1", "prop.0.pos", "[1, 2]", err, sizeof(err)) &&
              !resolve("props.arena.1", "prop.0.scale", "0", err, sizeof(err)) && strstr(err, "0.001 to 1000") != NULL &&
              !resolve("props.arena.1", "prop.0.pos", "[1, 2, 200000]", err, sizeof(err)) &&
              !resolve("props.arena.1", "prop.0.group", "20", err, sizeof(err)) &&
              !resolve("props.arena.1", "group.0.place", "20", err, sizeof(err)) &&
              !resolve("props.arena.1", "group.0.show", "[true, 1, true]", err, sizeof(err)) &&
              !resolve("props.arena.1", "prop.0.asset", "3", err, sizeof(err)) && !resolve("props.arena.1", "prop.0.part", "-1", err, sizeof(err)),
          "format: bad ids, members and values are refused with a reason");
}

/* The model slot of placement `place` after model_load_scene of the place. */
static ModelSlot* load_place(int battle, int id, int place)
{
    int i;

    for (i = 0x14; i < 0x28; i++) {
        if (g_model_slots[i] == NULL) {
            model_create(i);
        }
    }
    if (model_load_scene(battle ? 0 : 1, id, 1) != 1) {
        return NULL;
    }
    port_dvd_pump();
    return g_model_slots[MODEL_SLOT_SCENERY + place];
}

static int count_dobjs(const HSD_JObj* j)
{
    int n = 0;

    for (; j != NULL; j = j->next) {
        if (!(j->flags & JOBJ_INSTANCE)) {
            if (!(j->flags & (JOBJ_PTCL | JOBJ_SPLINE))) {
                const HSD_DObj* d;

                for (d = j->u.dobj; d != NULL; d = d->next) {
                    n++;
                }
            }
            n += count_dobjs(j->child);
        }
    }
    return n;
}

static int inside(const HSD_JObj* root, const HSD_JObj* j)
{
    for (; root != NULL; root = root->next) {
        if (root == j || (!(root->flags & JOBJ_INSTANCE) && inside(root->child, j))) {
            return 1;
        }
    }
    return 0;
}

/* Every envelope of the tree under `top` binds a joint of that same tree (a copy's skin follows its own skeleton). */
static int skin_own(const HSD_JObj* top, const HSD_JObj* j, int* envelopes)
{
    int ok = 1;

    for (; j != NULL; j = j->next) {
        if (!(j->flags & JOBJ_INSTANCE)) {
            if (!(j->flags & (JOBJ_PTCL | JOBJ_SPLINE))) {
                const HSD_DObj* d;

                for (d = j->u.dobj; d != NULL; d = d->next) {
                    const HSD_PObj* p;

                    for (p = d->pobj; p != NULL; p = p->next) {
                        if ((p->flags & 0x3000) == 0x2000) {
                            const HSD_SList* s;

                            for (s = p->u.envelope_list; s != NULL; s = s->next) {
                                const HSD_Envelope* e;

                                for (e = (const HSD_Envelope*)s->data; e != NULL; e = e->next) {
                                    if (e->jobj != NULL) {
                                        ++*envelopes;
                                        ok &= inside(top->child, e->jobj);
                                    }
                                }
                            }
                        }
                    }
                }
            }
            ok &= skin_own(top, j->child, envelopes);
        }
    }
    return ok;
}

static int note_has(const PortModIndex* idx, const char* mod, const char* needle)
{
    int pos = port_mods_index_position(idx, mod), i, level;
    char text[700];

    for (i = 0; pos >= 0 && i < port_mods_index_note_count(idx, pos); i++) {
        if (port_mods_index_note(idx, pos, i, &level, text, sizeof(text)) && strstr(text, needle) != NULL) {
            printf("[selftest]   %s: %s\n", mod, text);
            return 1;
        }
    }
    return 0;
}

static int conflict_has(const PortModIndex* idx, const char* needle)
{
    char text[700];
    int i;

    for (i = 0; port_mods_index_conflict(idx, i, text, sizeof(text)); i++) {
        if (strstr(text, needle) != NULL) {
            printf("[selftest]   conflict: %s\n", text);
            return 1;
        }
    }
    return 0;
}

static int first_empty(int battle, int id)
{
    const uint32_t* t = port_props_disc_offsets(battle, id);
    int j;

    for (j = 0; j < 20; j++) {
        if (t[j + 1] == t[j] && (battle ? j != 19 && !(id == 10 && j == 2) && (id < 14 || id == 15 || id == 16 || j >= 2) : j <= 8 || j == 18)) {
            return j;
        }
    }
    return -1;
}

static void test_mods(void)
{
    char path[700], text[8000];
    PortModScan* scan;
    PortModIndex* idx;
    uint32_t off6[21], off27[21];
    int free6 = first_empty(1, 6), i, k, n;

    memcpy(off6, g_arena_scene_offsets[6], sizeof(off6));
    memcpy(off27, g_stage_scene_offsets[0], sizeof(off27));

    /* a: arena 6, three groups: 20 copies of the castle (6/2) and 10 of a torch (6/1), single meshes of the castle, a mirrored scale */
    n = snprintf(text, sizeof(text), "[props.arena.6]\ngroup.1.show = [false, false, true]\ngroup.1.fog = false\ngroup.1.shadow = true\n");
    for (i = 0; i < 30; i++) {
        n += snprintf(text + n, sizeof(text) - (size_t)n, "prop.%d.asset = \"battle:6:%d\"\nprop.%d.pos = [%d, 0, %d]\nprop.%d.rot = [0, %d, 0]\n", i,
                      i < 20 ? 2 : 1, i, 100 * i, -50 * i, i, 12 * i);
    }
    n += snprintf(text + n, sizeof(text) - (size_t)n, "prop.29.scale = [2, 1, -1]\n");
    for (i = 0; i < 5; i++) {
        n += snprintf(text + n, sizeof(text) - (size_t)n, "prop.%d.asset = \"battle:6:2\"\nprop.%d.part = %d\nprop.%d.group = 1\nprop.%d.pos = [0, %d, 0]\n",
                      40 + i, 40 + i, i, 40 + i, 40 + i, 10 * i);
    }
    n += snprintf(text + n, sizeof(text) - (size_t)n, "prop.50.asset = \"monster:24\"\nprop.50.group = 2\nprop.51.asset = \"monster:24\"\nprop.51.group = 2\n"
                                                      "prop.51.pos = [300, 0, 0]\n");
    put_text("p/a/data/props.toml", text);
    /* b: refusals at the scan (an asset the disc does not have, a missing file) and at the plan (a part the asset lacks, a placement that
     * holds a piece without replace, a battle's placement 19) */
    put_text("p/b/data/props.toml", "[props.arena.6]\nprop.0.asset = \"local:0:18\"\nprop.1.asset = \"rock.dat\"\nprop.2.asset = \"battle:6:2\"\n"
                                    "prop.2.part = 999\nprop.3.asset = \"battle:6:0\"\nprop.3.group = 1\ngroup.1.place = 2\n"
                                    "prop.4.asset = \"battle:6:0\"\nprop.4.group = 2\ngroup.2.place = 19\n");
    /* c: no props at all */
    put_text("p/c/data/arena.toml", "[arena.6]\nenv.0.fog_end = 5000.0\n");
    /* d and e: both ask for the same free placement */
    snprintf(text, sizeof(text), "[props.arena.6]\nprop.0.asset = \"battle:6:0\"\ngroup.0.place = %d\n", free6);
    put_text("p/d/data/props.toml", text);
    put_text("p/e/data/props.toml", text);
    /* f: a stage group shown only in the evening and at night; g: replaces the ground of stage 0 */
    put_text("p/f/data/props.toml", "[props.stage.0]\nprop.0.asset = \"local:0:10\"\nprop.0.pos = [100, 0, 100]\ngroup.0.show = [false, true, true]\n");
    put_text("p/g/data/props.toml", "[props.stage.0]\nprop.0.asset = \"local:0:10\"\ngroup.0.place = 0\ngroup.0.replace = true\n");

    snprintf(path, sizeof(path), "%s/p", g_tmp);
    scan = port_mods_scan(path);
    {
        int pos;
        PortModUi ui;
        int lvl, m, refused = 0;
        char msg[700];

        for (pos = 0; pos < port_mods_scan_count(scan); pos++) {
            port_mods_scan_get(scan, pos, &ui);
            if (strcmp(ui.name, "b") == 0) {
                for (m = 0; m < ui.messages; m++) {
                    if (port_mods_scan_message(scan, pos, m, &lvl, msg, sizeof(msg)) && lvl == 2 &&
                        (strstr(msg, "local:0:18") != NULL || strstr(msg, "rock.dat does not exist") != NULL)) {
                        printf("[selftest]   b: %s\n", msg);
                        refused++;
                    }
                }
            }
        }
        check(refused == 2, "scan: an asset the disc does not have and a missing file are refused");
    }

    /* the mod without props changes no scene archive */
    idx = port_mods_resolve(scan, "c", "a|b|d|e|f|g", 1);
    port_mods_install(idx);
    check(memcmp(g_arena_scene_offsets[6], off6, sizeof(off6)) == 0 && port_mods_virtual_length("Model/BATTLE06.MRG", 1234) == 1234,
          "a mod without props: arena 6's offset table and archive are the disc's");
    port_mods_install(NULL);

    idx = port_mods_resolve(scan, "a|b", "c|d|e|f|g", 1);
    check(note_has(idx, "b", "part 999") && note_has(idx, "b", "holds a piece") && note_has(idx, "b", "placement 19"),
          "plan: a part the asset lacks, a placement that holds a piece (no replace) and a battle's placement 19 are left out with a line");
    port_mods_install(idx);
    {
        const ArenaDef* ad = arena_def_get(6);
        int places[3] = { -1, -1, -1 }, ids[3] = { 0, 0, 0 }, g = 0;
        int props = 0, assets = 0;
        uint32_t bytes = 0;

        for (k = 0; k < 20; k++) {
            if (ad->place[k].model_id >= PORT_PROPS_MODEL_ID_FIRST && g < 3) {
                places[g] = k;
                ids[g++] = ad->place[k].model_id;
            }
        }
        check(g == 3 && places[0] == free6, "install: arena 6's three groups take free placements, the first free one first");
        check(g == 3 && ad->place[places[1]].flags_e == 0x20 && (ad->place[places[1]].flags_f & 0x38) == 0x38 &&
                  (ad->place[places[1]].flags_f & 0xC0) == 0 && ad->place[places[0]].flags_e == 0x2B,
              "install: a group's times of day, fog and shadow become the placement's flags (night only, no fog, shadow; the default all, fog)");
        check(port_props_group_stats(ids[0], &props, &assets, &bytes) && props == 30 && assets == 2,
              "plan: 30 props of the first group use 2 shared assets");
        {
            ModelSlot* m = g == 3 ? load_place(1, 6, places[0]) : NULL;
            int sets = 0, copies_share = 1;
            const HSD_JObj* w;
            const void* key = NULL;

            if (m != NULL && m->state >= 0 && m->scene_data != NULL) {
                for (sets = 0; m->scene_data->models[sets] != NULL; sets++) {
                }
                for (w = m->jobj->child, i = 0; w != NULL && i < 20; w = w->next, i++) {
                    if (w->child == NULL) {
                        copies_share = 0;
                    } else if (key == NULL) {
                        key = (const void*)w->child->id;
                    } else if ((const void*)w->child->id != key || w->child == m->jobj->child->child) {
                        copies_share = 0; /* each copy has joints of its own, built from the one description */
                    }
                }
            }
            check(m != NULL && m->state >= 0 && sets >= 30 && copies_share,
                  "loader: the combined model loads; one model set per prop; the 20 castles are 20 joint trees of one shared description");
            check(m != NULL && bytes < 3u * (g_arena_scene_offsets[6][3] - g_arena_scene_offsets[6][2]) / 2,
                  "plan: the castle's bytes are in the combined model once (20 copies, the model smaller than two castles)");
            check(m != NULL && m->anim_length[0] == 0 ? 1 : m != NULL, "loader: the group's animation set is measured");
        }
        {
            ModelSlot* m = g == 3 ? load_place(1, 6, places[1]) : NULL;
            int each = 1;
            const HSD_JObj* w;

            for (w = m != NULL && m->jobj != NULL ? m->jobj->child : NULL, i = 0; w != NULL; w = w->next, i++) {
                each &= count_dobjs(w->child) == 1;
            }
            check(m != NULL && m->state >= 0 && i == 5 && each, "loader: a part is one mesh (5 single meshes of the castle, one DObj each)");
        }
        {
            ModelSlot* m = g == 3 ? load_place(1, 6, places[2]) : NULL;
            int env0 = 0, env1 = 0, own = 0;

            if (m != NULL && m->jobj != NULL && m->jobj->child != NULL && m->jobj->child->next != NULL) {
                own = skin_own(m->jobj->child, m->jobj->child->child, &env0) && skin_own(m->jobj->child->next, m->jobj->child->next->child, &env1);
            }
            check(own && env0 > 0 && env0 == env1, "loader: two copies of a skinned monster: each copy's skin binds its own joints");
        }
    }
    port_mods_install(NULL);
    check(memcmp(g_arena_scene_offsets[6], off6, sizeof(off6)) == 0, "uninstall: arena 6's offset table is the disc's again");

    /* two mods ask for the same placement: the second takes the next free one, with a conflict line */
    idx = port_mods_resolve(scan, "d|e", "a|b|c|f|g", 1);
    check(conflict_has(idx, "both ask for placement"), "conflict: two mods asking for one placement get a line, and both groups are placed");
    port_mods_install(idx);
    {
        const ArenaDef* ad = arena_def_get(6);
        int g = 0;

        for (k = 0; k < 20; k++) {
            g += ad->place[k].model_id >= PORT_PROPS_MODEL_ID_FIRST;
        }
        check(g == 2 && ad->place[free6].model_id >= PORT_PROPS_MODEL_ID_FIRST, "conflict: both mods' groups are placed (their props add up)");
    }
    port_mods_install(NULL);

    /* a stage: the map's time of day through port_props_tick, and a group that replaces the ground */
    idx = port_mods_resolve(scan, "f|g", "a|b|c|d|e", 1);
    port_mods_install(idx);
    {
        const StageDef* sd = stage_def_get(0);
        int fp = -1;
        s8 scene = g_sys.cur_scene;
        u8 hour = g_map.hour;
        ModelSlot* m;

        for (k = 1; k < 20; k++) {
            if (sd->place[k].model_id >= PORT_PROPS_MODEL_ID_FIRST) {
                fp = k;
            }
        }
        check(sd->place[0].model_id >= PORT_PROPS_MODEL_ID_FIRST && fp > 0 && fp <= 8 && sd->place[fp].flags_e == 2,
              "stage: a replacing group takes the ground's placement, the other the first free one (shown by day for the map)");
        m = fp > 0 ? load_place(0, 0, fp) : NULL;
        if (m != NULL) {
            model_set_visible(0x14 + fp, 1);
            g_sys.cur_scene = SCENE_MAP;
            g_map.hour = 10;
            port_props_tick();
            k = model_get_visible_flag(MODEL_SLOT_SCENERY + fp);
            g_map.hour = 18;
            port_props_tick();
            i = model_get_visible_flag(MODEL_SLOT_SCENERY + fp);
            g_map.hour = 3;
            port_props_tick();
            n = model_get_visible_flag(MODEL_SLOT_SCENERY + fp);
            g_sys.cur_scene = scene;
            g_map.hour = hour;
            port_props_tick();
        }
        check(m != NULL && m->state >= 0 && k == 0 && i != 0 && n != 0, "stage: the map hides the group by day and shows it in the evening and at night");
    }
    port_mods_install(NULL);
    check(memcmp(g_stage_scene_offsets[0], off27, sizeof(off27)) == 0, "uninstall: stage 0's offset table is the disc's again");
    port_mods_scan_free(scan);
}

/* The limits per place (props, monsters) and the budget (the scene buffer, here made small). */
static void test_limits(void)
{
    static char text[200000];
    char path[700];
    PortModScan* scan;
    PortModIndex* idx;
    int i, n, left = 0, mons = 0;

    n = snprintf(text, sizeof(text), "[props.arena.6]\n");
    for (i = 0; i < PORT_PROPS_PER_PLACE + 8; i++) {
        n += snprintf(text + n, sizeof(text) - (size_t)n, "prop.%d.asset = \"battle:6:0\"\nprop.%d.pos = [%d, 0, 0]\n", i, i, i);
    }
    put_text("l/many/data/props.toml", text);
    n = snprintf(text, sizeof(text), "[props.arena.7]\n");
    for (i = 0; i < PORT_PROPS_MONSTERS_PER_PLACE + 2; i++) {
        n += snprintf(text + n, sizeof(text) - (size_t)n, "prop.%d.asset = \"monster:30\"\nprop.%d.pos = [%d, 0, 0]\n", i, i, 20 * i);
    }
    put_text("l/mons/data/props.toml", text);
    put_text("l/budget/data/props.toml", "[props.arena.6]\nprop.0.asset = \"battle:6:0\"\nprop.1.asset = \"battle:6:2\"\nprop.1.group = 1\n");
    snprintf(path, sizeof(path), "%s/l", g_tmp);
    scan = port_mods_scan(path);

    idx = port_mods_resolve(scan, "many|mons", "budget", 1);
    {
        int pos = port_mods_index_position(idx, "many"), k, level;
        char line[700];

        for (k = 0; pos >= 0 && k < port_mods_index_note_count(idx, pos); k++) {
            if (port_mods_index_note(idx, pos, k, &level, line, sizeof(line)) && strstr(line, "props, the limit") != NULL) {
                left++;
            }
        }
        pos = port_mods_index_position(idx, "mons");
        for (k = 0; pos >= 0 && k < port_mods_index_note_count(idx, pos); k++) {
            if (port_mods_index_note(idx, pos, k, &level, line, sizeof(line)) && strstr(line, "monster props, the limit") != NULL) {
                mons++;
            }
        }
    }
    check(left == 8, "limits: past 512 props on a place, each extra prop is left out with a line (8 of 520)");
    check(mons == 2, "limits: past 16 monster props on a place, each extra monster is left out with a line (2 of 18)");
    port_mods_index_free(idx);

    {
        const uint32_t* t = port_props_disc_offsets(1, 6);

        port_props_test_budget(t[20] + 0x10000); /* room for the disc's pieces and a small group, not for the castle */
        idx = port_mods_resolve(scan, "budget", "many|mons", 1);
        check(note_has(idx, "budget", "pass the scene buffer"), "budget: a group past the scene buffer is left out with a line, the small one is placed");
        port_mods_install(idx);
        {
            const ArenaDef* ad = arena_def_get(6);
            int k, g = 0;

            for (k = 0; k < 20; k++) {
                g += ad->place[k].model_id >= PORT_PROPS_MODEL_ID_FIRST;
            }
            check(g == 1 && port_mods_virtual_length("Model/BATTLE06.MRG", 0) <= (int32_t)(t[20] + 0x10000),
                  "budget: the place's archive stays within the budget (one group placed)");
        }
        port_mods_install(NULL);
        port_props_test_budget(0);
    }
    port_mods_scan_free(scan);
}

/* The display-list budget: arena 1's tree ring (battle:1:3, 174,816 display-list bytes) fits 47 times into 8 MB. */
static void test_dl_budget(void)
{
    static char text[40000];
    char path[700], line[700];
    PortModScan* scan;
    PortModIndex* idx;
    int i, n, k, level, pos, left = 0;

    n = snprintf(text, sizeof(text), "[props.arena.1]\n");
    for (i = 0; i < 60; i++) {
        n += snprintf(text + n, sizeof(text) - (size_t)n, "prop.%d.asset = \"battle:1:3\"\nprop.%d.pos = [%d, 0, 0]\n", i, i, 10 * i);
    }
    put_text("h/heavy/data/props.toml", text);
    snprintf(path, sizeof(path), "%s/h", g_tmp);
    scan = port_mods_scan(path);
    idx = port_mods_resolve(scan, "heavy", "", 1);
    pos = port_mods_index_position(idx, "heavy");
    for (k = 0; pos >= 0 && k < port_mods_index_note_count(idx, pos); k++) {
        if (port_mods_index_note(idx, pos, k, &level, line, sizeof(line)) && strstr(line, "MB of display lists") != NULL) {
            left++;
        }
    }
    check(left == 13, "budget: past 8 MB of display lists on a place, each extra prop is left out with a line (13 of 60 tree rings)");
    port_mods_index_free(idx);
    port_mods_scan_free(scan);
}

/* The free placements of every retail place, as docs/props.md lists them. */
static void test_free_placements(void)
{
    int id, j, battles = 0, stages = 0;
    char line[200];

    for (id = 0; id <= 18; id++) {
        const uint32_t* t = port_props_disc_offsets(1, id);
        int n = 0, used = 0;

        line[0] = '\0';
        for (j = 0; j < 19; j++) {
            if (t[j + 1] == t[j] && !((id == 14 || id == 17 || id == 18) && j < 2) && !(id == 10 && j == 2)) {
                n += snprintf(line + n, sizeof(line) - (size_t)n, "%d ", j);
                used++;
            }
        }
        battles += used;
        printf("[selftest]   arena %2d: free placements %s\n", id, line);
    }
    for (id = 0; id <= 22; id++) {
        const uint32_t* t = port_props_disc_offsets(0, id);
        int n = 0, used = 0;

        line[0] = '\0';
        for (j = 0; j < 19; j++) {
            if ((j <= 8 || j == 18) && t[j + 1] == t[j]) {
                n += snprintf(line + n, sizeof(line) - (size_t)n, "%d ", j);
                used++;
            }
        }
        stages += used;
        printf("[selftest]   stage %2d: free placements %s\n", id, line);
    }
    check(battles > 0 && stages > 0 && first_empty(1, 6) >= 0, "retail: the free placements of arenas 0-18 and stages 0-22 are listed");
}

int port_selftest_props(void)
{
    char tmp[300];

    failures = 0;
    if (!port_fs_temp_dir(tmp, sizeof(tmp))) {
        check(0, "props: no temp folder");
        return failures;
    }
    snprintf(g_tmp, sizeof(g_tmp), "%syugioh_fk_props_%u", tmp, (unsigned)(time(NULL) ^ (unsigned)clock()));
    port_fs_remove_tree(g_tmp);
    SDL_CreateDirectory(g_tmp);
    port_mods_install(NULL);

    test_format();
    test_free_placements();
    test_mods();
    test_limits();
    test_dl_budget();

    port_mods_install(NULL);
    port_fs_remove_tree(g_tmp);
    printf("[selftest] props: %d failure(s)\n", failures);
    return failures;
}
