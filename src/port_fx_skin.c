/*
 * Effect skins (mods, stage 3b). See port_fx_skin.h and port/docs/mods.md "Mods, stage 3b: effect skins".
 */
#include "port_fx_skin.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/types.h>
#include <game/asset_path.h>
#include <game/battle_types.h>
#include <game/card.h>
#include <game/game.h>
#include <game/gxstate.h>
#include <game/marshal.h>

#include "port_debug.h"
#include "port_loop.h"
#include "port_monsters.h"
#include "port_png.h"

extern BattleState g_battle; /* battle.c: the battle's state, side 0 is the player */

/* ---- pictures --------------------------------------------------------------------------------------------------------------- */

static int pow2_in_range(int v)
{
    return v >= PORT_FX_SKIN_TEX_MIN_SIDE && v <= PORT_FX_SKIN_TEX_MAX_SIDE && (v & (v - 1)) == 0;
}

void port_fx_skin_encode_rgba8(const uint8_t* rgba, int width, int height, uint8_t* gx)
{
    int bx, by, x, y;
    uint8_t* out = gx;

    /* GX_TF_RGBA8: 4x4 blocks left to right, top to bottom; each block is 32 bytes of (A, R) pairs, then 32 bytes of (G, B) pairs,
     * texels in row order inside the block */
    for (by = 0; by < height; by += 4) {
        for (bx = 0; bx < width; bx += 4) {
            uint8_t* ar = out;
            uint8_t* gb = out + 32;

            for (y = 0; y < 4; y++) {
                for (x = 0; x < 4; x++) {
                    const uint8_t* p = rgba + ((size_t)(by + y) * (size_t)width + (size_t)(bx + x)) * 4u;

                    *ar++ = p[3];
                    *ar++ = p[0];
                    *gb++ = p[1];
                    *gb++ = p[2];
                }
            }
            out += 64;
        }
    }
}

int port_fx_skin_encode_png(const void* bytes, size_t size, uint8_t** gx, size_t* gx_size, int* width, int* height, char* err, size_t err_size)
{
    uint8_t* rgba = NULL;
    int w = 0, h = 0;

    *gx = NULL;
    *gx_size = 0;
    if (!port_png_decode_rgba(bytes, size, PORT_FX_SKIN_TEX_MAX_SIDE, &rgba, &w, &h, err, err_size)) {
        return 0;
    }
    if (!pow2_in_range(w) || !pow2_in_range(h)) {
        snprintf(err, err_size, "the picture is %dx%d; width and height must each be a power of two from %d to %d (4, 8, 16, ... %d)", w, h,
                 PORT_FX_SKIN_TEX_MIN_SIDE, PORT_FX_SKIN_TEX_MAX_SIDE, PORT_FX_SKIN_TEX_MAX_SIDE);
        free(rgba);
        return 0;
    }
    *gx_size = (size_t)w * (size_t)h * 4u;
    *gx = (uint8_t*)malloc(*gx_size);
    if (*gx == NULL) {
        free(rgba);
        snprintf(err, err_size, "out of memory");
        return 0;
    }
    port_fx_skin_encode_rgba8(rgba, w, h, *gx);
    free(rgba);
    *width = w;
    *height = h;
    return 1;
}

/*
 * A skin's picture as the game binds it: a TPL descriptor in host layout (asset_path.h) whose image is the GX RGBA8 data. The wrap and
 * filter modes are copied from the texture it replaces at every lookup. Pictures are never freed (see port_fx_skins_reset).
 */
typedef struct SkinTex {
    TplDescriptor desc;
    TplImage image;
    uint8_t* data; /* 32-byte aligned copy (the allocation is `raw`) */
    void* raw;
    size_t size;
    int width, height;
    int used; /* by the current set */
    struct SkinTex* next;
} SkinTex;

static SkinTex* g_textures; /* every picture ever made, the current set's and the retired ones */

static SkinTex* texture_get(const uint8_t* gx, size_t size, int width, int height)
{
    SkinTex* t;

    for (t = g_textures; t != NULL; t = t->next) {
        if (t->size == size && t->width == width && t->height == height && memcmp(t->data, gx, size) == 0) {
            t->used = 1;
            return t;
        }
    }
    t = (SkinTex*)calloc(1, sizeof(*t));
    if (t == NULL) {
        return NULL;
    }
    t->raw = malloc(size + 32);
    if (t->raw == NULL) {
        free(t);
        return NULL;
    }
    t->data = (uint8_t*)(((uintptr_t)t->raw + 31u) & ~(uintptr_t)31u);
    memcpy(t->data, gx, size);
    t->size = size;
    t->width = width;
    t->height = height;
    t->used = 1;
    t->image.width = (u16)width;
    t->image.height = (u16)height;
    t->image.format = GX_TF_RGBA8;
    t->image.data = t->data;
    t->image.wrap_s = GX_REPEAT;
    t->image.wrap_t = GX_REPEAT;
    t->image.min_filter = GX_LINEAR;
    t->image.mag_filter = GX_LINEAR;
    t->image.lod_bias = 0.0f;
    t->image.edge_lod = 0;
    t->image.min_lod = 0;
    t->image.max_lod = 0;
    t->image.unpacked = 1;
    t->desc.image = &t->image;
    t->desc.clut = NULL;
    t->next = g_textures;
    g_textures = t;
    return t;
}

/* ---- the skins of the installed set ------------------------------------------------------------------------------------------ */

typedef struct Skin {
    char name[PORT_FX_SKIN_NAME_MAX];
    char mod[96];
    SkinTex* tex[PORT_FX_SKIN_TEX_COUNT];
    int n_tex;
    int has_tint;
    uint8_t tint[4];
    double hue;
    int tint_screen, tint_models, basic, special;
    float m[3][3]; /* colour matrix: tint * hue rotation */
    float ma;      /* alpha factor */
} Skin;

static Skin g_skins[PORT_FX_SKIN_MAX];
static int g_skin_count;
static int16_t g_mon_skin[MONSTER_CAP]; /* one per monster id (card.h) */
static int g_mon_skin_ready;

static void mon_skin_init(void)
{
    int i;

    if (!g_mon_skin_ready) {
        for (i = 0; i < MONSTER_CAP; i++) {
            g_mon_skin[i] = -1;
        }
        g_mon_skin_ready = 1;
    }
}

static void skin_matrix(Skin* s)
{
    double th = s->hue * 3.14159265358979323846 / 180.0;
    double c = cos(th), n = sin(th);
    /* hue rotation about the grey axis (luma weights 0.299, 0.587, 0.114), then the tint per channel */
    double h[3][3] = {
        { 0.299 + 0.701 * c + 0.168 * n, 0.587 - 0.587 * c + 0.330 * n, 0.114 - 0.114 * c - 0.497 * n },
        { 0.299 - 0.299 * c - 0.328 * n, 0.587 + 0.413 * c + 0.035 * n, 0.114 - 0.114 * c + 0.292 * n },
        { 0.299 - 0.300 * c + 1.250 * n, 0.587 - 0.588 * c - 1.050 * n, 0.114 + 0.886 * c - 0.203 * n },
    };
    int i, j;

    for (i = 0; i < 3; i++) {
        for (j = 0; j < 3; j++) {
            s->m[i][j] = (float)(h[i][j] * (s->tint[i] / 255.0));
        }
    }
    s->ma = s->tint[3] / 255.0f;
}

void port_fx_skins_reset(void)
{
    SkinTex* t;
    int i;

    for (t = g_textures; t != NULL; t = t->next) {
        t->used = 0;
    }
    memset(g_skins, 0, sizeof(g_skins));
    g_skin_count = 0;
    g_mon_skin_ready = 0;
    mon_skin_init();
    for (i = 0; i < 4; i++) {
        port_fx_skin_slot_clear(i);
    }
}

int port_fx_skin_find(const char* name)
{
    int i;

    for (i = 0; i < g_skin_count; i++) {
        if (strcmp(g_skins[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

int port_fx_skin_define(const char* name, const char* mod)
{
    int i = port_fx_skin_find(name);
    Skin* s;

    if (i >= 0) {
        return i;
    }
    if (g_skin_count >= PORT_FX_SKIN_MAX) {
        return -1;
    }
    s = &g_skins[g_skin_count];
    memset(s, 0, sizeof(*s));
    snprintf(s->name, sizeof(s->name), "%s", name);
    snprintf(s->mod, sizeof(s->mod), "%s", mod != NULL ? mod : "");
    s->tint[0] = s->tint[1] = s->tint[2] = s->tint[3] = 255;
    s->tint_screen = 1;
    s->tint_models = 1;
    s->basic = 1;
    s->special = 1;
    skin_matrix(s);
    return g_skin_count++;
}

const char* port_fx_skin_name(int skin)
{
    return skin >= 0 && skin < g_skin_count ? g_skins[skin].name : NULL;
}

int port_fx_skin_count(void)
{
    return g_skin_count;
}

void port_fx_skin_set_texture(int skin, int index, const uint8_t* gx, size_t gx_size, int width, int height)
{
    Skin* s;

    if (skin < 0 || skin >= g_skin_count || index < 0 || index >= PORT_FX_SKIN_TEX_COUNT || gx == NULL ||
        gx_size != (size_t)width * (size_t)height * 4u || !pow2_in_range(width) || !pow2_in_range(height)) {
        return;
    }
    s = &g_skins[skin];
    if (s->tex[index] == NULL) {
        s->n_tex++;
    }
    s->tex[index] = texture_get(gx, gx_size, width, height);
    if (s->tex[index] == NULL) {
        s->n_tex--;
    }
}

void port_fx_skin_set_tint(int skin, int r, int g, int b, int a)
{
    Skin* s;

    if (skin < 0 || skin >= g_skin_count) {
        return;
    }
    s = &g_skins[skin];
    s->tint[0] = (uint8_t)(r < 0 ? 0 : r > 255 ? 255 : r);
    s->tint[1] = (uint8_t)(g < 0 ? 0 : g > 255 ? 255 : g);
    s->tint[2] = (uint8_t)(b < 0 ? 0 : b > 255 ? 255 : b);
    s->tint[3] = (uint8_t)(a < 0 ? 0 : a > 255 ? 255 : a);
    s->has_tint = s->tint[0] != 255 || s->tint[1] != 255 || s->tint[2] != 255 || s->tint[3] != 255 || s->hue != 0.0;
    skin_matrix(s);
}

void port_fx_skin_set_hue(int skin, double degrees)
{
    Skin* s;

    if (skin < 0 || skin >= g_skin_count || !(degrees >= -180.0 && degrees <= 180.0)) {
        return;
    }
    s = &g_skins[skin];
    s->hue = degrees;
    s->has_tint = s->tint[0] != 255 || s->tint[1] != 255 || s->tint[2] != 255 || s->tint[3] != 255 || s->hue != 0.0;
    skin_matrix(s);
}

void port_fx_skin_set_flag(int skin, int attr, int on)
{
    Skin* s;

    if (skin < 0 || skin >= g_skin_count) {
        return;
    }
    s = &g_skins[skin];
    switch (attr) {
    case PORT_SKIN_ATTR_TINT_SCREEN:
        s->tint_screen = on != 0;
        break;
    case PORT_SKIN_ATTR_TINT_MODELS:
        s->tint_models = on != 0;
        break;
    case PORT_SKIN_ATTR_BASIC:
        s->basic = on != 0;
        break;
    case PORT_SKIN_ATTR_SPECIAL:
        s->special = on != 0;
        break;
    default:
        break;
    }
}

void port_fx_skin_assign(int id, int skin)
{
    mon_skin_init();
    if (id >= 0 && id < MONSTER_CAP) {
        g_mon_skin[id] = (int16_t)(skin >= 0 && skin < g_skin_count ? skin : -1);
    }
}

int port_fx_skin_of_monster(int id)
{
    mon_skin_init();
    return id >= 0 && id < MONSTER_CAP ? g_mon_skin[id] : -1;
}

void port_fx_skins_log(void)
{
    int i, id;

    mon_skin_init();
    for (i = 0; i < g_skin_count; i++) {
        const Skin* s = &g_skins[i];
        char users[200];
        size_t len = 0;
        int n = 0;

        users[0] = '\0';
        for (id = 0; id < MONSTER_CAP; id++) {
            if (g_mon_skin[id] == i) {
                if (len + 8 < sizeof(users)) {
                    len += (size_t)snprintf(users + len, sizeof(users) - len, "%s%d", n ? ", " : "", id);
                }
                n++;
            }
        }
        printf("[mods] effect skin \"%s\" (\"%s\"): %d texture(s), tint %d %d %d %d, hue %g%s%s%s%s; used by %d monster(s)%s%s\n", s->name, s->mod,
               s->n_tex, s->tint[0], s->tint[1], s->tint[2], s->tint[3], s->hue, s->tint_screen ? "" : ", not on screen copies", s->tint_models ? "" : ", not on model copies",
               s->basic ? "" : ", not on basic attacks", s->special ? "" : ", not on special attacks", n, n ? ": " : "", users);
    }
}

/* ---- the running effects ----------------------------------------------------------------------------------------------------- */

typedef struct SlotSkin {
    int skin;
    int monster;
    int foreign;
    char module[8];
} SlotSkin;

static SlotSkin g_slot[4] = { { -1, -1, 0, "" }, { -1, -1, 0, "" }, { -1, -1, 0, "" }, { -1, -1, 0, "" } };
static int g_cur_slot = -1;
static int g_cur_skin = -1;
static unsigned g_stat_prims, g_stat_tex, g_stat_missing;

void port_fx_skin_slot_clear(int slot)
{
    if (slot >= 0 && slot < 4) {
        g_slot[slot].skin = -1;
        g_slot[slot].monster = -1;
        g_slot[slot].foreign = 0;
        g_slot[slot].module[0] = '\0';
    }
}

int port_fx_skin_slot(int slot)
{
    return slot >= 0 && slot < 4 ? g_slot[slot].skin : -1;
}

/*
 * Which monster an effect is for. The battle starts a monster's attack effect with its own module: a basic attack is kind 0, module
 * MON_FX_B(id) (battle_update phase 0x19), a special attack kind 1, module fxm.fx_module of its definition (phases 0x26, 0x2A and the
 * variants); `acting_latch` holds the attacker's bit (side * 8 + monster; a linked special attack keeps the attacker there). So the
 * monster is the first acting one whose module is the one starting. Skill cards start kind 1 with the card's module: such an effect
 * gets a skin only if that module happens to be the attacker's special attack module too.
 */
static int find_monster(int kind, int id, int* side_out, int* mon_out)
{
    BattleState* b = &g_battle;
    u32 mask;
    int side, m;

    if (g_sys.cur_scene != SCENE_BATTLE && g_sys.cur_scene != SCENE_BATTLE_DEBUG) {
        return -1;
    }
    mask = (u32)b->acting_latch;
    for (side = 0; side < BATTLE_SIDES; side++) {
        for (m = 0; m < BATTLE_MONSTERS; m++) {
            const BattleMonster* bm = &b->side[side].monster[m];
            int mid;

            if (!(mask & ((1u << m) << (side * 8))) || bm->slot == NULL || bm->slot->id >= MONSTER_NONE || bm->slot->def == NULL) {
                continue;
            }
            mid = bm->slot->id;
            if ((kind == 0 && MON_FX_B(mid) == id) || (kind == 1 && (int)bm->slot->def->fxm.w.fx_module == id)) {
                *side_out = side;
                *mon_out = m;
                return mid;
            }
        }
    }
    return -1;
}

int port_fx_skin_effect_start(int slot, int kind, int id, int* monster, int* foreign)
{
    int side = -1, m = -1;
    int mid = -1, skin = -1, fr = 0;

    if (slot < 0 || slot >= 4) {
        return -1;
    }
    port_fx_skin_slot_clear(slot);
    if (kind == 0 || kind == 1) {
        mid = find_monster(kind, id, &side, &m);
    }
    if (mid >= 0) {
        skin = port_fx_skin_of_monster(mid);
        if (skin >= 0 && ((kind == 0 && !g_skins[skin].basic) || (kind == 1 && !g_skins[skin].special))) {
            skin = -1;
        }
        /* a module that runs on another model than the one it was made for: chosen by a mod (basic_effect), or a new monster's */
        fr = (kind == 0 && id != mid) || mid >= PORT_NEWMON_FIRST;
    }
    g_slot[slot].skin = skin;
    g_slot[slot].monster = mid;
    g_slot[slot].foreign = fr;
    snprintf(g_slot[slot].module, sizeof(g_slot[slot].module), "%c%03d", kind == 0 ? 'b' : kind == 1 ? 'z' : 'e', id);
    if (monster != NULL) {
        *monster = mid;
    }
    if (foreign != NULL) {
        *foreign = fr;
    }
    return skin;
}

void port_fx_skin_enter(int slot)
{
    g_cur_slot = slot >= 0 && slot < 4 ? slot : -1;
    g_cur_skin = g_cur_slot >= 0 ? g_slot[g_cur_slot].skin : -1;
}

void port_fx_skin_leave(void)
{
    g_cur_slot = -1;
    g_cur_skin = -1;
}

int port_fx_skin_current(void)
{
    return g_cur_skin;
}

int port_fx_skin_current_slot(void)
{
    return g_cur_slot;
}

const char* port_fx_current_module(void)
{
    return g_cur_slot >= 0 ? g_slot[g_cur_slot].module : "";
}

static int note_seen(const char* module, int what, int index, int joint, int ok);

const void* port_fx_skin_texture(int kind, int sub, int index, const void* orig)
{
    const TplDescriptor* o = (const TplDescriptor*)orig;
    SkinTex* t;

    if (g_cur_slot >= 0 && kind == ASSET_EFFECT && sub == 0 && port_debug(PORT_DBG_TRACE_EFFECTS) >= 1 &&
        !note_seen(port_fx_current_module(), 2, index, 0, 1)) {
        /* which battle effect textures a module uses: the numbers a skin's texture.<n> replaces */
        printf("[effects] f%d %s uses battle effect texture %d%s\n", g_port_game_frame, port_fx_current_module(), index,
               g_cur_skin >= 0 && index >= 0 && index < PORT_FX_SKIN_TEX_COUNT && g_skins[g_cur_skin].tex[index] != NULL ? " (replaced by the skin)" : "");
    }
    if (g_cur_skin < 0 || kind != ASSET_EFFECT || sub != 0 || index < 0 || index >= PORT_FX_SKIN_TEX_COUNT) {
        return orig;
    }
    t = g_skins[g_cur_skin].tex[index];
    if (t == NULL) {
        return orig;
    }
    if (o != NULL && o->image != NULL) {
        /* the replaced texture's sampling, without mipmaps (the picture has one level) */
        t->image.wrap_s = o->image->wrap_s;
        t->image.wrap_t = o->image->wrap_t;
        t->image.mag_filter = o->image->mag_filter;
        t->image.min_filter = o->image->min_filter <= GX_LINEAR ? o->image->min_filter : GX_LINEAR;
    }
    g_stat_tex++;
    return &t->desc;
}

/* ---- tint ------------------------------------------------------------------------------------------------------------------- */

int port_fx_skin_tint_active(void)
{
    return g_cur_skin >= 0 && g_skins[g_cur_skin].has_tint;
}

static void tint_with(const Skin* s, uint8_t* c)
{
    float r = c[0], g = c[1], b = c[2];
    float o[3];
    int i;

    for (i = 0; i < 3; i++) {
        float v = s->m[i][0] * r + s->m[i][1] * g + s->m[i][2] * b;

        o[i] = v < 0.0f ? 0.0f : v > 255.0f ? 255.0f : v;
    }
    c[0] = (uint8_t)(o[0] + 0.5f);
    c[1] = (uint8_t)(o[1] + 0.5f);
    c[2] = (uint8_t)(o[2] + 0.5f);
    c[3] = (uint8_t)(c[3] * s->ma + 0.5f);
}

void port_fx_skin_tint_rgba(uint8_t* rgba)
{
    if (port_fx_skin_tint_active() && rgba != NULL) {
        tint_with(&g_skins[g_cur_skin], rgba);
    }
}

void port_fx_skin_tint_model_rgba(uint8_t* rgba)
{
    if (port_fx_skin_tint_active() && rgba != NULL && g_skins[g_cur_skin].tint_models) {
        tint_with(&g_skins[g_cur_skin], rgba);
    }
}

/*
 * What a prim draws, for tint_screen and tint_models. The render textures are the four copy slots of gxstate.c (tex_slot_get; the
 * effects reach them through fx_tex_slot_get). A prim that copies the EFB first (flag 0x4000), or samples slot 0..2 (slot 0 is the screen
 * copy of the flash and screen-glow bodies), draws a copy of the screen: 1. A prim that samples slot 3 draws a copy of a monster's model:
 * slot 3 is where the game draws a model alone (model_capture_simple -> model_capture; the blur and flare bodies), and where the effects copy the
 * screen around the attacker for their see-through model shells (the funnel's fx_fnscreen_draw, the model chains' fx_model8_draw: quads
 * around the monster with screen-space texture coordinates, so the monster appears in them again): 2. A screen-wide pass drawn from
 * slot 3 (fx_quad_texture mode 4) counts as 2 as well; the prim cannot tell the two apart.
 */
int port_fx_skin_prim_copy_kind(const void* prim)
{
    const GfxPrim* p = (const GfxPrim*)prim;
    const GfxPrimTex* pt;
    const u8* data;
    GameTexBuf* tex;
    u32 count;
    int hc, i;

    if (p == NULL || (p->flags & 0xF) > 7) {
        return 0;
    }
    if (p->flags & 0x4000) {
        return 1;
    }
    if (!((p->flags >> 11) & 1)) {
        return 0;
    }
    count = p->count_m1 + 1u;
    hc = (p->flags >> 7) & 1;
    data = GFX_PRIM_DATA(p);
    pt = (const GfxPrimTex*)(data + count * 12u + (hc ? count : 1u) * 4u + count * 8u);
    if ((const u8*)pt + sizeof(GfxPrimTex) > (const u8*)p + p->tag) {
        return 0;
    }
    tex = gfx_tex_deref(pt->tex);
    if (tex == NULL) {
        return 0;
    }
    for (i = 0; i < 4; i++) {
        if (tex == tex_slot_get(i)) {
            return i == 3 ? 2 : 1;
        }
    }
    return 0;
}

/*
 * The colours of a prim (gxstate.h): the data after the header is read in the order of the vertex program, nibbles lowest first:
 * 0xB takes a colour (4 bytes), 0xD a texture coordinate (8), 9 a position (12) and emits a vertex, 0 ends. Without per-vertex colour
 * (flag bit 7) the colour is the first 4 bytes of the data, which the program takes with its first nibble. Commands (8, 9), lists
 * (0xA) and empty prims (0xF) carry no colour.
 */
void port_fx_skin_tint_prim(void* prim)
{
    GfxPrim* p = (GfxPrim*)prim;
    const Skin* s;
    u32 type, count;
    int hc, tm, i;
    u64 prog;
    u8* data;
    u8* end;

    if (!port_fx_skin_tint_active() || p == NULL) {
        return;
    }
    s = &g_skins[g_cur_skin];
    type = p->flags & 0xF;
    if (type > 7) {
        return;
    }
    count = p->count_m1 + 1u;
    hc = (p->flags >> 7) & 1;
    tm = (p->flags >> 11) & 1;
    data = GFX_PRIM_DATA(p);
    end = (u8*)p + p->tag;
    if (!s->tint_screen || !s->tint_models) {
        int kind = port_fx_skin_prim_copy_kind(p);

        if ((kind == 1 && !s->tint_screen) || (kind == 2 && !s->tint_models)) {
            return;
        }
    }
    prog = p->vtx_prog;
    if (!hc && (prog & 0xF) != 0xB) {
        return; /* no colour where the draw reads it */
    }
    for (i = 0; i < 16 && (prog & 0xF) != 0; i++, prog >>= 4) {
        switch ((u32)(prog & 0xF)) {
        case 0xB:
            if (data + 4 > end) {
                return;
            }
            tint_with(s, data);
            data += 4;
            break;
        case 0xD:
            data += 8;
            break;
        case 9:
            data += 12;
            break;
        default:
            return;
        }
    }
    g_stat_prims++;
}

/* ---- notes and counters ------------------------------------------------------------------------------------------------------ */

void port_fx_skin_stats(unsigned* prims, unsigned* textures, unsigned* missing_points)
{
    if (prims != NULL) {
        *prims = g_stat_prims;
    }
    if (textures != NULL) {
        *textures = g_stat_tex;
    }
    if (missing_points != NULL) {
        *missing_points = g_stat_missing;
    }
}

void port_fx_skin_stats_reset(void)
{
    g_stat_prims = g_stat_tex = g_stat_missing = 0;
}

/* What a module asked of the models: attachment point -> joint, and the points it did not get. One line per (module, kind, point, joint). */
#define NOTE_MAX 2048
static struct {
    char module[8];
    int what, index, joint, ok;
} g_notes[NOTE_MAX];
static int g_note_count;
static int g_last_joint[4][16];
static int g_last_joint_ready;

static int note_seen(const char* module, int what, int index, int joint, int ok)
{
    int i;

    for (i = 0; i < g_note_count; i++) {
        if (g_notes[i].what == what && g_notes[i].index == index && g_notes[i].joint == joint && g_notes[i].ok == ok &&
            strcmp(g_notes[i].module, module) == 0) {
            return 1;
        }
    }
    if (g_note_count < NOTE_MAX) {
        snprintf(g_notes[g_note_count].module, sizeof(g_notes[g_note_count].module), "%s", module);
        g_notes[g_note_count].what = what;
        g_notes[g_note_count].index = index;
        g_notes[g_note_count].joint = joint;
        g_notes[g_note_count].ok = ok;
        g_note_count++;
    }
    return 0;
}

static int notes_wanted(void)
{
    return g_cur_slot >= 0 && (g_slot[g_cur_slot].foreign || port_debug(PORT_DBG_TRACE_EFFECTS) >= 1);
}

void port_fx_note_joint(int index, int joint, int ok)
{
    int i, j;

    if (!g_last_joint_ready) {
        for (i = 0; i < 4; i++) {
            for (j = 0; j < 16; j++) {
                g_last_joint[i][j] = -1;
            }
        }
        g_last_joint_ready = 1;
    }
    if (g_cur_slot >= 0 && index >= 0 && index < 16) {
        g_last_joint[g_cur_slot][index] = joint;
    }
    if (notes_wanted() && !note_seen(port_fx_current_module(), 0, index, joint, ok)) {
        printf("[effects] f%d %s sets attachment point %d to joint %d of monster %d%s\n", g_port_game_frame, port_fx_current_module(), index, joint,
               g_slot[g_cur_slot].monster, ok ? "" : ": refused (no model)");
    }
}

void port_fx_note_point(int index, int ok)
{
    int joint = -1;

    if (ok || g_cur_slot < 0) {
        return;
    }
    g_stat_missing++;
    if (g_last_joint_ready && index >= 0 && index < 16) {
        joint = g_last_joint[g_cur_slot][index];
    }
    if (notes_wanted() && !note_seen(port_fx_current_module(), 1, index, joint, ok)) {
        printf("[effects] f%d %s asks for attachment point %d (joint %d) and gets none: the target has no model or no such joint (effect of monster %d%s)\n",
               g_port_game_frame, port_fx_current_module(), index, joint, g_slot[g_cur_slot].monster,
               g_slot[g_cur_slot].foreign ? ", a module made for another model" : "");
    }
}
