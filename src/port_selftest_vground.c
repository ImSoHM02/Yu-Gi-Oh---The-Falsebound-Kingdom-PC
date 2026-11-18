/*
 * Self test of the vanilla-ground lane (docs/vanilla-ground.md): texture references (port_texref.h: the image numbering of a disc
 * piece, a slot filled from it, the refusals of a size or format mismatch, a bad source, an image the source lacks, a palette slot, a
 * pixel area that holds pointers; the scan's refusal with a Mods-tab line; a filled slot through the game's own scene loader) and new
 * stages started from a retail stage (`vanilla`: the entries and their refusals, the terrain patch, the world file and minimap by
 * reference, the bases and base texts, the scenery; a mod without these features unchanged). Synthetic mods in a scratch folder only.
 */
#include "port_loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <dolphin/dvd.h>
#include <dolphin/gx.h>
#include <game/card_data.h>
#include <game/map.h>
#include <game/model.h>
#include <game/scene_def.h>
#include <sysdolphin/baselib/dobj.h>
#include <sysdolphin/baselib/jobj.h>
#include <sysdolphin/baselib/mobj.h>
#include <sysdolphin/baselib/tobj.h>

#include "file_convert.h"
#include "port_data_tables.h"
#include "port_mods.h"
#include "port_mods_fs.h"
#include "port_mods_validate.h"
#include "port_props.h"
#include "port_stages.h"
#include "port_texref.h"
#include "port_text.h"
#include "port_toml.h"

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

static void put_file(const char* rel, const void* bytes, size_t n)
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
        SDL_WriteIO(io, bytes, n);
        SDL_CloseIO(io);
    }
}

static void put_text(const char* rel, const char* text)
{
    put_file(rel, text, strlen(text));
}

/* A piece of a retail stage's scene archive, read from the disc (malloc'd). */
static uint8_t* disc_piece(const char* ref, uint32_t* size)
{
    char path[32], why[200];
    uint32_t off = 0;
    DVDFileInfo fi;
    uint8_t* b;

    *size = 0;
    if (!port_stages_parse_ref(ref, path, sizeof(path), &off, size, why, sizeof(why)) || !DVDOpen(path, &fi)) {
        return NULL;
    }
    b = (uint8_t*)malloc(*size + 32);
    if (b != NULL && DVDReadPrio(&fi, b, (s32)*size, (s32)off, 2) != (s32)*size) {
        free(b);
        b = NULL;
    }
    DVDClose(&fi);
    return b;
}

/* ---- a small big-endian HSD archive: one joint, one DObj with a textured material and a quad, a texture_refs table ---------------- */

typedef struct Arc {
    uint8_t* d;
    uint32_t n, cap;
    uint32_t rel[64];
    int nrel;
} Arc;

static uint32_t a_alloc(Arc* a, uint32_t size, uint32_t align)
{
    uint32_t o = (a->n + align - 1) & ~(align - 1);

    if (o + size > a->cap) {
        a->cap = (o + size) * 2 + 4096;
        a->d = (uint8_t*)realloc(a->d, a->cap);
    }
    memset(a->d + a->n, 0, o + size - a->n);
    a->n = o + size;
    return o;
}

static void a_w32(Arc* a, uint32_t at, uint32_t v)
{
    a->d[at] = (uint8_t)(v >> 24);
    a->d[at + 1] = (uint8_t)(v >> 16);
    a->d[at + 2] = (uint8_t)(v >> 8);
    a->d[at + 3] = (uint8_t)v;
}

static void a_f32(Arc* a, uint32_t at, float f)
{
    uint32_t u;

    memcpy(&u, &f, 4);
    a_w32(a, at, u);
}

static void a_ptr(Arc* a, uint32_t at, uint32_t target)
{
    a_w32(a, at, target);
    a->rel[a->nrel++] = at;
}

typedef struct ArcSpec {
    int width, height, format;
    const char* source;
    int index;
    int pixels_on_pointers; /* point the slot's pixels at the vertex descriptors, which hold a pointer (refused) */
    int no_refs;
} ArcSpec;

static uint8_t* build_arc(const ArcSpec* s, uint32_t* out_size)
{
    Arc a;
    uint32_t px, img, tobj, mat, mobj, pos, uv, vd, dl, pobj, dobj, joint, ms, models, sd, src = 0, tab = 0, rel_off, pub_off, str_off, total, i;
    uint32_t bytes = GXGetTexBufferSize((u16)s->width, (u16)s->height, (u32)s->format, GX_FALSE, 1);
    uint8_t* out;
    static const float k_pos[12] = { -10, 0, -10, 10, 0, -10, 10, 0, 10, -10, 0, 10 };
    static const float k_uv[8] = { 0, 0, 1, 0, 1, 1, 0, 1 };

    memset(&a, 0, sizeof(a));
    px = a_alloc(&a, bytes, 32);
    img = a_alloc(&a, 0x18, 4);
    a_ptr(&a, img, px);
    a_w32(&a, img + 4, (uint32_t)s->width << 16 | (uint32_t)s->height);
    a_w32(&a, img + 8, (uint32_t)s->format);
    tobj = a_alloc(&a, 0x5C, 4);
    a_w32(&a, tobj + 0xC, 4); /* GX_TG_TEX0 */
    for (i = 0; i < 3; i++) {
        a_f32(&a, tobj + 0x1C + 4 * i, 1.0f);
    }
    a.d[tobj + 0x3C] = 1;
    a.d[tobj + 0x3D] = 1;
    a_w32(&a, tobj + 0x40, 0x30010);
    a_f32(&a, tobj + 0x44, 1.0f);
    a_w32(&a, tobj + 0x48, 1);
    a_ptr(&a, tobj + 0x4C, img);
    mat = a_alloc(&a, 0x14, 4);
    a_w32(&a, mat, 0x808080FF);
    a_w32(&a, mat + 4, 0xFFFFFFFF);
    a_w32(&a, mat + 8, 0xFFFFFFFF);
    a_f32(&a, mat + 0xC, 1.0f);
    a_f32(&a, mat + 0x10, 50.0f);
    mobj = a_alloc(&a, 0x18, 4);
    a_w32(&a, mobj + 4, 0x2015); /* RENDER_DIFFUSE | RENDER_CONSTANT | RENDER_TEX0 | RENDER_ALPHA_MAT */
    a_ptr(&a, mobj + 8, tobj);
    a_ptr(&a, mobj + 0xC, mat);
    pos = a_alloc(&a, sizeof(k_pos), 32);
    for (i = 0; i < 12; i++) {
        a_f32(&a, pos + 4 * i, k_pos[i]);
    }
    uv = a_alloc(&a, sizeof(k_uv), 32);
    for (i = 0; i < 8; i++) {
        a_f32(&a, uv + 4 * i, k_uv[i]);
    }
    vd = a_alloc(&a, 0x18 * 3, 4); /* POS and TEX0, GX_INDEX16, f32; then GX_VA_NULL */
    a_w32(&a, vd, 9);
    a_w32(&a, vd + 4, 3);
    a_w32(&a, vd + 8, 1);
    a_w32(&a, vd + 0xC, 4);
    a_w32(&a, vd + 0x10, 12);
    a_ptr(&a, vd + 0x14, pos);
    a_w32(&a, vd + 0x18, 13);
    a_w32(&a, vd + 0x1C, 3);
    a_w32(&a, vd + 0x20, 1);
    a_w32(&a, vd + 0x24, 4);
    a_w32(&a, vd + 0x28, 8);
    a_ptr(&a, vd + 0x2C, uv);
    a_w32(&a, vd + 0x30, 0xFF);
    dl = a_alloc(&a, 32, 32);
    a.d[dl] = 0x80;
    a.d[dl + 2] = 4;
    for (i = 0; i < 4; i++) {
        a.d[dl + 3 + 4 * i + 1] = (uint8_t)i;
        a.d[dl + 3 + 4 * i + 3] = (uint8_t)i;
    }
    pobj = a_alloc(&a, 0x18, 4);
    a_ptr(&a, pobj + 8, vd);
    a_w32(&a, pobj + 0xC, 1); /* flags 0, one 32-byte block of display list */
    a_ptr(&a, pobj + 0x10, dl);
    dobj = a_alloc(&a, 0x10, 4);
    a_ptr(&a, dobj + 8, mobj);
    a_ptr(&a, dobj + 0xC, pobj);
    joint = a_alloc(&a, 0x40, 4);
    a_w32(&a, joint + 4, 0x10040080);
    a_ptr(&a, joint + 0x10, dobj);
    for (i = 0; i < 3; i++) {
        a_f32(&a, joint + 0x20 + 4 * i, 1.0f);
    }
    ms = a_alloc(&a, 0x10, 4);
    a_ptr(&a, ms, joint);
    models = a_alloc(&a, 8, 4);
    a_ptr(&a, models, ms);
    sd = a_alloc(&a, 0x10, 4);
    a_ptr(&a, sd, models);
    if (!s->no_refs) {
        size_t sl = strlen(s->source) + 1;

        src = a_alloc(&a, (uint32_t)sl, 4);
        memcpy(a.d + src, s->source, sl);
        tab = a_alloc(&a, 4 + 16, 4);
        a_w32(&a, tab, 1);
        a_ptr(&a, tab + 4, img);
        a_ptr(&a, tab + 8, src);
        a_w32(&a, tab + 12, (uint32_t)s->index);
        if (s->pixels_on_pointers) {
            a_w32(&a, img, vd); /* the slot's pixels over the vertex descriptors (the word stays a relocated pointer) */
        }
    }
    a_alloc(&a, 0, 4);
    /* sorted relocations */
    for (i = 1; i < (uint32_t)a.nrel; i++) {
        uint32_t v = a.rel[i];
        int k = (int)i - 1;

        while (k >= 0 && a.rel[k] > v) {
            a.rel[k + 1] = a.rel[k];
            k--;
        }
        a.rel[k + 1] = v;
    }
    rel_off = 0x20 + a.n;
    pub_off = rel_off + 4u * (uint32_t)a.nrel;
    str_off = pub_off + (s->no_refs ? 8u : 16u);
    total = str_off + sizeof("scene_data") + (s->no_refs ? 0u : (uint32_t)sizeof(PORT_TEXREF_SYMBOL));
    out = (uint8_t*)calloc(1, total);
    memcpy(out + 0x20, a.d, a.n);
    a.d = out; /* reuse the writer on the whole file */
    a_w32(&a, 0, total);
    a_w32(&a, 4, a.n);
    a_w32(&a, 8, (uint32_t)a.nrel);
    a_w32(&a, 12, s->no_refs ? 1 : 2);
    for (i = 0; i < (uint32_t)a.nrel; i++) {
        a_w32(&a, rel_off + 4 * i, a.rel[i]);
    }
    a_w32(&a, pub_off, sd);
    a_w32(&a, pub_off + 4, 0);
    memcpy(out + str_off, "scene_data", sizeof("scene_data"));
    if (!s->no_refs) {
        a_w32(&a, pub_off + 8, tab);
        a_w32(&a, pub_off + 12, (uint32_t)sizeof("scene_data"));
        memcpy(out + str_off + sizeof("scene_data"), PORT_TEXREF_SYMBOL, sizeof(PORT_TEXREF_SYMBOL));
    }
    *out_size = total;
    return out;
}

/* ---- texture references ------------------------------------------------------------------------------------------------------- */

static void test_texrefs(void)
{
    uint32_t n35 = 0, size = 0;
    uint8_t* p35 = disc_piece("local:3:5", &n35);
    PortTexImage i0, i1;
    char why[400];
    ArcSpec s;
    uint8_t* b;
    int n = -1;

    check(p35 != NULL && port_texref_count_images(p35, n35) == 2 && port_texref_find_image(p35, n35, 0, &i0, why, sizeof(why)) &&
              port_texref_find_image(p35, n35, 1, &i1, why, sizeof(why)) && i0.width == 1024 && i0.height == 512 && i0.format == GX_TF_CMPR &&
              i1.width == 256 && i1.height == 256 && i1.format == GX_TF_CMPR,
          "numbering: stage 3's ground has 2 images, 0 the 1024 x 512 CMPR atlas, 1 the 256 x 256 CMPR overview");
    check(p35 != NULL && !port_texref_find_image(p35, n35, 2, &i0, why, sizeof(why)) && strstr(why, "no image 2") != NULL, "numbering: image 2 does not exist");

    memset(&s, 0, sizeof(s));
    s.width = 1024;
    s.height = 512;
    s.format = GX_TF_CMPR;
    s.source = "local:3:5";
    b = build_arc(&s, &size);
    check(port_texref_check(b, size, &n, why, sizeof(why)) && n == 1, "check: a 1024 x 512 CMPR slot referencing image 0 of local:3:5 passes");
    port_texref_find_image(p35, n35, 0, &i0, why, sizeof(why));
    {
        PortTexImage slot;
        int filled = port_texref_fill(b, size, "self test", why, sizeof(why));

        port_texref_find_image(b, size, 0, &slot, why, sizeof(why));
        check(filled == 1 && p35 != NULL && slot.bytes == i0.bytes && memcmp(b + 0x20 + slot.pixels, p35 + 0x20 + i0.pixels, i0.bytes) == 0,
              "fill: the slot holds the disc's atlas byte for byte (262144 bytes)");
    }
    {
        PortRecordCheck chk;

        port_mods_check_hsd(b, size, size, &chk);
        check(chk.ok, "scan: the archive with a good reference passes the model archive check");
    }
    free(b);

    s.width = 256;
    s.height = 256;
    b = build_arc(&s, &size);
    check(!port_texref_check(b, size, NULL, why, sizeof(why)) && strstr(why, "declares 256 x 256 CMPR") != NULL && strstr(why, "1024 x 512") != NULL,
          "refused: a slot of another size (256 x 256 against the 1024 x 512 atlas)");
    printf("[selftest]   %s\n", why);
    {
        PortRecordCheck chk;

        port_mods_check_hsd(b, size, size, &chk);
        check(!chk.ok && strstr(chk.text, "declares") != NULL, "scan: the model archive check refuses the mismatch with the reason");
    }
    free(b);
    s.width = 1024;
    s.height = 512;
    s.format = GX_TF_I8;
    b = build_arc(&s, &size);
    check(!port_texref_check(b, size, NULL, why, sizeof(why)) && strstr(why, "I8") != NULL, "refused: a slot of another format (I8 against CMPR)");
    free(b);
    s.format = GX_TF_CMPR;
    s.source = "local:3:18";
    b = build_arc(&s, &size);
    check(!port_texref_check(b, size, NULL, why, sizeof(why)) && strstr(why, "local:3:18") != NULL, "refused: an empty piece of the disc");
    printf("[selftest]   %s\n", why);
    free(b);
    s.source = "local:30:5";
    b = build_arc(&s, &size);
    check(!port_texref_check(b, size, NULL, why, sizeof(why)), "refused: a stage that does not exist");
    free(b);
    s.source = "monster:24";
    b = build_arc(&s, &size);
    check(!port_texref_check(b, size, NULL, why, sizeof(why)) && strstr(why, "not a reference to a scenery piece") != NULL,
          "refused: a source that is not a scenery piece");
    free(b);
    s.source = "local:3:5";
    s.index = 7;
    b = build_arc(&s, &size);
    check(!port_texref_check(b, size, NULL, why, sizeof(why)) && strstr(why, "no image 7") != NULL, "refused: an image the source lacks");
    free(b);
    s.index = 0;
    s.width = 64;
    s.height = 64;
    s.format = GX_TF_C8;
    b = build_arc(&s, &size);
    check(!port_texref_check(b, size, NULL, why, sizeof(why)) && strstr(why, "palette") != NULL, "refused: a palette slot (C8), with the reason");
    free(b);
    s.width = 8;
    s.height = 8;
    s.format = GX_TF_CMPR;
    s.pixels_on_pointers = 1;
    b = build_arc(&s, &size);
    check(!port_texref_check(b, size, NULL, why, sizeof(why)) && strstr(why, "pixel area") != NULL, "refused: a pixel area that holds a pointer of the archive");
    free(b);
    s.pixels_on_pointers = 0;
    s.no_refs = 1;
    b = build_arc(&s, &size);
    check(port_texref_check(b, size, &n, why, sizeof(why)) && n == 0 && port_texref_fill(b, size, "x", why, sizeof(why)) == 0,
          "an archive without texture_refs: nothing to check or fill");
    free(b);
    free(p35);
}

/* The first TObj image of a loaded model slot's tree. */
static const HSD_ImageDesc* first_image(const ModelSlot* m)
{
    const HSD_JObj* j = m != NULL ? m->jobj : NULL;

    while (j != NULL && j->u.dobj == NULL) {
        j = j->child;
    }
    if (j == NULL || j->u.dobj->mobj == NULL || j->u.dobj->mobj->tobj == NULL) {
        return NULL;
    }
    return j->u.dobj->mobj->tobj->imagedesc;
}

static ModelSlot* load_stage_place(int id, int place)
{
    int i;

    for (i = 0x14; i < 0x28; i++) {
        if (g_model_slots[i] == NULL) {
            model_create(i);
        }
    }
    if (model_load_scene(1, id, 1) != 1) {
        return NULL;
    }
    port_dvd_pump();
    return g_model_slots[MODEL_SLOT_SCENERY + place];
}

static int scan_has(const PortModScan* scan, const char* mod, const char* needle)
{
    PortModUi ui;
    int pos, m, lvl;
    char msg[800];

    for (pos = 0; pos < port_mods_scan_count(scan); pos++) {
        port_mods_scan_get(scan, pos, &ui);
        if (strcmp(ui.name, mod) != 0) {
            continue;
        }
        for (m = 0; m < ui.messages; m++) {
            if (port_mods_scan_message(scan, pos, m, &lvl, msg, sizeof(msg)) && strstr(msg, needle) != NULL) {
                printf("[selftest]   %s: %s\n", mod, msg);
                return 1;
            }
        }
    }
    return 0;
}

static int note_has(const PortModIndex* idx, const char* mod, const char* needle)
{
    int pos = port_mods_index_position(idx, mod), i, level;
    char text[800];

    for (i = 0; pos >= 0 && i < port_mods_index_note_count(idx, pos); i++) {
        if (port_mods_index_note(idx, pos, i, &level, text, sizeof(text)) && strstr(text, needle) != NULL) {
            printf("[selftest]   %s: %s\n", mod, text);
            return 1;
        }
    }
    return 0;
}

static int resolve1(const char* section, const char* key, const char* value, char* err, size_t err_size)
{
    char text[600];
    PortToml doc;
    PortDataEditList l;
    int ok;

    memset(&l, 0, sizeof(l));
    snprintf(text, sizeof(text), "[%s]\n%s = %s\n", section, key, value);
    if (!port_toml_parse(text, strlen(text), &doc, err, err_size) || doc.n_entries < 1) {
        return 0;
    }
    ok = port_data_resolve(doc.entries[doc.n_entries - 1].table, doc.entries[doc.n_entries - 1].key, &doc.entries[doc.n_entries - 1].value, &l, err,
                           err_size);
    port_data_edits_free(&l);
    port_toml_free(&doc);
    return ok;
}

static float be_f32(const uint8_t* p)
{
    uint32_t u = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    float f;

    memcpy(&f, &u, 4);
    return f;
}

static void test_mods(void)
{
    char path[700], err[500];
    PortModScan* scan;
    PortModIndex* idx;
    uint32_t size = 0;
    ArcSpec s;
    uint8_t* b;

    /* entries */
    check(resolve1("new_stage.28", "vanilla", "3", err, sizeof(err)) && resolve1("new_stage.28", "terrain.cells", "[[1, 2, 0], [3, 4, 5, 6, 16]]", err, sizeof(err)) &&
              resolve1("new_stage.28", "terrain.heights", "[[90, 90, 12.5], [0, 0, 2, 2, -3]]", err, sizeof(err)),
          "entries: vanilla, terrain.cells and terrain.heights resolve");
    check(!resolve1("new_stage.28", "vanilla", "23", err, sizeof(err)) && strstr(err, "0 to 22") != NULL &&
              !resolve1("new_stage.28", "terrain.cells", "[[90, 0, 0]]", err, sizeof(err)) && strstr(err, "0 to 89") != NULL &&
              !resolve1("new_stage.28", "terrain.cells", "[[1, 1, 19]]", err, sizeof(err)) &&
              !resolve1("new_stage.28", "terrain.cells", "[[1, 1, 0, 0, 16]]", err, sizeof(err)) && strstr(err, "comes before") != NULL &&
              !resolve1("new_stage.28", "terrain.cells", "[[1, 1]]", err, sizeof(err)) &&
              !resolve1("new_stage.28", "terrain.heights", "[[1, 1, 20000]]", err, sizeof(err)) &&
              !resolve1("new_stage.28", "terrain.rivers", "[[1, 1, 2]]", err, sizeof(err)),
          "entries: a stage without a map, a cell outside the grid, an id no battle can use, reversed corners, a short entry, a height out of "
          "range and an unknown member are refused");

    /* t: stage 27 whose ground archive takes the atlas of stage 3 by reference; u: the same with a mismatched slot */
    memset(&s, 0, sizeof(s));
    s.width = 1024;
    s.height = 512;
    s.format = GX_TF_CMPR;
    s.source = "local:3:5";
    b = build_arc(&s, &size);
    put_file("v/t/stage/ground.dat", b, size);
    free(b);
    put_text("v/t/data/stage.toml", "[new_stage.27]\ndonor = 3\nscenery.5 = \"stage/ground.dat\"\nscenery.19 = \"local:3:19\"\n");
    s.width = 512;
    b = build_arc(&s, &size);
    put_file("v/u/stage/ground.dat", b, size);
    free(b);
    put_text("v/u/data/stage.toml", "[new_stage.27]\ndonor = 3\nscenery.5 = \"stage/ground.dat\"\n");
    /* v: stage 28 as retail stage 3 by reference, two bases moved, cells changed, one base renamed */
    put_text("v/v/data/stage.toml", "[new_stage.28]\nvanilla = 3\nbase.1.x = 100.0\nbase.1.z = -50.0\nbase.4.x = -200.0\nbase.2.name = \"Moved Keep\"\n"
                                    "terrain.cells = [[40, 40, 0], [10, 10, 11, 12, 16]]\nterrain.heights = [[45, 45, 30.0]]\n");
    /* w: a plain new stage without these features */
    put_text("v/w/data/stage.toml", "[new_stage.27]\ndonor = 0\nscenery.19 = \"local:0:19\"\n");

    snprintf(path, sizeof(path), "%s/v", g_tmp);
    scan = port_mods_scan(path);
    check(scan_has(scan, "u", "declares 512 x 512 CMPR"), "scan: the mod with a mismatched slot gets a Mods-tab line with the reason");

    idx = port_mods_resolve(scan, "t", "u|v|w", 1);
    port_mods_install(idx);
    {
        uint32_t n35 = 0;
        uint8_t* p35 = disc_piece("local:3:5", &n35);
        PortTexImage i0;
        ModelSlot* m = load_stage_place(27, 5);
        const HSD_ImageDesc* im = first_image(m);
        char why[200];

        check(p35 != NULL && port_texref_find_image(p35, n35, 0, &i0, why, sizeof(why)) && m != NULL && m->state >= 0 && im != NULL &&
                  im->width == 1024 && im->height == 512 && im->image_ptr != NULL && memcmp(im->image_ptr, p35 + 0x20 + i0.pixels, i0.bytes) == 0,
              "loader: stage 27's ground loads through the game's scene loader with the disc's atlas in its slot");
        free(p35);
    }
    port_mods_install(NULL);

    idx = port_mods_resolve(scan, "v", "t|u|w", 1);
    check(note_has(idx, "v", "minimap is stage 3's"), "vanilla: changed cells without an own minimap get a line (the minimap is the retail stage's)");
    port_mods_install(idx);
    {
        const StageDef* s28 = stage_def_get(28);
        const StageDef* s3 = stage_def_get(3);
        const uint8_t* disc = port_stages_disc_terrain(3);
        uint8_t* t = (uint8_t*)malloc(PORT_TERRAIN_SIZE);
        uint8_t* w = (uint8_t*)malloc(4096);
        uint32_t wn = 0;
        const uint8_t* dw = port_stages_disc_world(3, &wn);
        int k, same_pieces = 1, same_place = 1, diff = 0;
        int64_t got;
        uint16_t c1[64], c2[64];
        int n1, n2;

        for (k = 0; k < 20; k++) {
            uint32_t a = g_stage_scene_offsets[28][k + 1] - g_stage_scene_offsets[28][k];
            uint32_t e = port_props_disc_offsets(0, 3)[k + 1] - port_props_disc_offsets(0, 3)[k];

            same_pieces &= ((e + 31u) & ~31u) == a;
            same_place &= s28->place[k].flags_e == s3->place[k].flags_e && memcmp(s28->place[k].pos, s3->place[k].pos, sizeof(s3->place[k].pos)) == 0 &&
                          (e == 0 ? s28->place[k].model_id == MODEL_ID_NONE : s28->place[k].model_id == 5000 + 100 * 28 + k);
        }
        check(port_stage_defined(28) && same_pieces && same_place,
              "vanilla: stage 28 has every scenery piece of stage 3 by reference and its placements (with stage 28's own model ids)");
        check(map_stage_nodes[28][1].x == 100.0f && map_stage_nodes[28][1].z == -50.0f && map_stage_nodes[28][4].x == -200.0f &&
                  map_stage_nodes[28][0].x == map_stage_nodes[3][0].x && map_stage_nodes[28][2].type == map_stage_nodes[3][2].type &&
                  map_stage_nodes[28][5].radius == map_stage_nodes[3][5].radius,
              "vanilla: the bases are stage 3's, two of them moved by the mod");
        got = port_mods_live_whole_read("map028_map_028.dat", t, PORT_TERRAIN_SIZE);
        for (k = 0; disc != NULL && k < (int)PORT_TERRAIN_SIZE; k++) {
            diff += t[k] != disc[k];
        }
        check(got == PORT_TERRAIN_SIZE && disc != NULL && t[0x8164 + 40 * 90 + 40] == 0 && t[0x8164 + 10 * 90 + 10] == 16 && t[0x8164 + 11 * 90 + 12] == 16 &&
                  be_f32(t + 45 * 0x16C + 45 * 4) == 30.0f && diff <= 1 + 6 + 4,
              "vanilla: the terrain is stage 3's with the patch (7 cells and one height changed, nothing else)");
        got = port_mods_live_whole_read("MAP028W.DAT", w, 4096);
        check(dw != NULL && got == (int64_t)wn && memcmp(w, dw, wn) == 0, "vanilla: the world file is stage 3's");
        check(port_mods_live_record_mod("Texture/MINIMAP.MRG", 28) != NULL && port_mods_virtual_length("Texture/MINIMAP.MRG", 23 * 0x1240) >= 29 * 0x1240,
              "vanilla: the minimap is stage 3's record, served as record 28 of Texture/MINIMAP.MRG");
        n1 = port_text_codes(port_stage_base_msg(28, 0, 0), c1, 64);
        n2 = port_text_codes(3 * 8 + 0x856 + 0, c2, 64);
        check(n1 > 0 && n1 == n2 && memcmp(c1, c2, (size_t)n1 * 2) == 0, "vanilla: base 1's name is stage 3's");
        n1 = port_text_codes(port_stage_base_msg(28, 0, 1), c1, 64);
        n2 = port_text_codes(3 * 8 + 0x90E + 0, c2, 64);
        check(n1 > 0 && n1 == n2 && memcmp(c1, c2, (size_t)n1 * 2) == 0, "vanilla: base 1's description is stage 3's");
        {
            char txt[200];
            int plain = 0;

            port_text_decode(port_stage_base_msg(28, 2, 0), txt, sizeof(txt), &plain);
            check(strstr(txt, "Moved Keep") != NULL, "vanilla: the mod's base.2.name replaces stage 3's");
        }
        {
            ModelSlot* m = load_stage_place(28, 5);
            const HSD_ImageDesc* im = first_image(m);

            check(m != NULL && m->state >= 0 && im != NULL && im->width == 1024, "vanilla: stage 28's ground (stage 3's piece 5) loads");
        }
        free(t);
        free(w);
    }
    port_mods_install(NULL);

    idx = port_mods_resolve(scan, "w", "t|u|v", 1);
    port_mods_install(idx);
    check(port_mods_live_whole_size("map027_map_027.dat") == -1 && port_mods_live_whole_size("MAP027W.DAT") == -1 &&
              port_mods_live_record_mod("Texture/MINIMAP.MRG", 27) == NULL && port_stage_defined(27),
          "a mod without these features: no terrain, world file or minimap is added for its stage");
    port_mods_install(NULL);
    port_mods_scan_free(scan);
}

int port_selftest_vground(void)
{
    char tmp[300];

    failures = 0;
    if (!port_fs_temp_dir(tmp, sizeof(tmp))) {
        check(0, "vground: no temp folder");
        return failures;
    }
    snprintf(g_tmp, sizeof(g_tmp), "%syugioh_fk_vground_%u", tmp, (unsigned)(time(NULL) ^ (unsigned)clock()));
    port_fs_remove_tree(g_tmp);
    SDL_CreateDirectory(g_tmp);
    port_mods_install(NULL);
    port_texref_cache_clear();

    test_texrefs();
    test_mods();

    port_mods_install(NULL);
    port_texref_cache_clear();
    port_fs_remove_tree(g_tmp);
    printf("[selftest] vground: %d failure(s)\n", failures);
    return failures;
}
