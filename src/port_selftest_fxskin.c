/*
 * Self test of effect skins and the basic-attack module choice (mods stage 3b; port_fx_skin.c, port/docs/mods.md "Mods, stage 3b"):
 * the GX RGBA8 encoding and the PNG reader, the format (`[effect_skin.<name>]`, `effect_skin = ...`, `basic_effect`, the check of
 * `fx_module`) with its refusals, installing a set, which monster an effect is for, the texture remap, and the tint of prims (the copy in
 * the prim buffer, never the caller's prim; screen copies; prims without colour). Synthetic mods in a scratch folder only; everything is
 * put back to the originals. Called from port_selftest.c (--selftest).
 */
#include "port_loop.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <game/asset_path.h>
#include <game/battle.h>
#include <game/card.h>
#include <game/game.h>
#include <game/gxstate.h>
#include <game/marshal.h>
#include <game/sys_init.h>

#include "port_data_tables.h"
#include "port_fx_skin.h"
#include "port_mods.h"
#include "port_mods_fs.h"
#include "port_monsters.h"
#include "port_png.h"

extern MonsterDef lbl_80175540[MONSTER_CAP];
extern BattleState lbl_801BF7E0;

static int failures;
static char g_tmp[560];

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static void put_raw(const char* rel, const void* data, size_t n)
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
        if (n > 0) {
            SDL_WriteIO(io, data, n);
        }
        SDL_CloseIO(io);
    }
}

static void put_text(const char* rel, const char* text)
{
    put_raw(rel, text, strlen(text));
}

/* a w x h RGBA picture whose texel (x, y) is (x * 16, y * 16, 7, 200 + x) */
static uint8_t* make_rgba(int w, int h)
{
    uint8_t* p = (uint8_t*)malloc((size_t)w * (size_t)h * 4u);
    int x, y;

    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            uint8_t* t = p + ((size_t)y * (size_t)w + (size_t)x) * 4u;

            t[0] = (uint8_t)(x * 16);
            t[1] = (uint8_t)(y * 16);
            t[2] = 7;
            t[3] = (uint8_t)(200 + x);
        }
    }
    return p;
}

static int put_png(const char* rel, int w, int h)
{
    uint8_t* rgba = make_rgba(w, h);
    uint8_t* png = NULL;
    size_t n = 0;
    int ok = port_png_encode_rgba(rgba, w, h, &png, &n);

    if (ok) {
        put_raw(rel, png, n);
    }
    free(png);
    free(rgba);
    return ok;
}

static int find_mod(const PortModScan* scan, const char* name)
{
    int i, n = port_mods_scan_count(scan);
    PortModUi ui;

    for (i = 0; i < n; i++) {
        if (port_mods_scan_get(scan, i, &ui) && strcmp(ui.name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static int has_message(const PortModScan* scan, int pos, int level, const char* needle)
{
    int i, lv;
    char text[500];

    for (i = 0; port_mods_scan_message(scan, pos, i, &lv, text, sizeof(text)); i++) {
        if (lv == level && strstr(text, needle) != NULL) {
            return 1;
        }
    }
    return 0;
}

/* ---- pictures --------------------------------------------------------------------------------------------------------------- */

static void test_pictures(void)
{
    uint8_t* rgba = make_rgba(8, 4);
    uint8_t gx[8 * 4 * 4];
    uint8_t* png = NULL;
    uint8_t* enc = NULL;
    size_t n = 0, enc_n = 0;
    int w = 0, h = 0, ok;
    char err[200];

    port_fx_skin_encode_rgba8(rgba, 8, 4, gx);
    /* block 0 = texels x 0..3; texel (1, 0) is the second AR pair and the second GB pair; block 1 starts at byte 64 with texel (4, 0) */
    check(gx[0] == 200 && gx[1] == 0 && gx[2] == 201 && gx[3] == 16 && gx[32] == 0 && gx[33] == 7 && gx[34] == 0 && gx[35] == 7,
          "pictures: RGBA8 tiles hold (A, R) pairs, then (G, B) pairs, texels in row order");
    check(gx[8] == 200 && gx[9] == 0 && gx[40] == 16 && gx[64] == 204 && gx[65] == 64 && gx[64 + 32] == 0,
          "pictures: the second row of a block follows its first; the second 4x4 block starts at byte 64");
    check(port_png_available(), "pictures: this build reads PNG files (libpng of Aurora)");
    ok = port_png_encode_rgba(rgba, 8, 4, &png, &n) && port_fx_skin_encode_png(png, n, &enc, &enc_n, &w, &h, err, sizeof(err));
    check(ok && w == 8 && h == 4 && enc_n == sizeof(gx) && memcmp(enc, gx, sizeof(gx)) == 0, "pictures: a PNG becomes the same GX texture");
    free(enc);
    free(png);
    free(rgba);
    rgba = make_rgba(6, 8);
    ok = port_png_encode_rgba(rgba, 6, 8, &png, &n);
    check(ok && !port_fx_skin_encode_png(png, n, &enc, &enc_n, &w, &h, err, sizeof(err)) && strstr(err, "power of two") != NULL,
          "pictures: a picture whose sides are not powers of two is refused");
    free(png);
    free(rgba);
    check(!port_fx_skin_encode_png("GIF89a....", 10, &enc, &enc_n, &w, &h, err, sizeof(err)) && strstr(err, "not a PNG") != NULL,
          "pictures: a file that is not a PNG is refused");
}

/* ---- the format, installing, keying, remap and tint --------------------------------------------------------------------------- */

static void test_format(void)
{
    char path[640];
    PortModScan* scan;
    PortModIndex* idx;
    PortModUi ui;
    int a, b, k, id;

    check(put_png("sk/skins/art/beam.png", 16, 8), "format: the test picture is written (16x8)");
    put_text("sk/skins/data/skins.toml",
             "[effect_skin.blue_flame]\n"
             "texture.45 = \"art/beam.png\"\n"
             "tint = [128, 255, 64]\n"
             "hue = 30\n"
             "tint_screen = false\n"
             "tint_models = false\n"
             "special = false\n"
             "[effect_skin.plain]\n"
             "tint = [255, 255, 255, 128]\n"
             "tint_models = true\n"
             "[monster.0]\n"
             "effect_skin = \"blue_flame\"\n"
             "basic_effect = 172\n"
             "[monster.1]\n"
             "effect_skin = \"nobody_has_this\"\n"
             "[monster.2]\n"
             "fx_module = 0xFFF\n"
             "[new_monster.skin_drake]\n"
             "donor = 6\n"
             "effect_skin = \"plain\"\n"
             "[new_monster.skin_twin]\n"
             "donor = 0\n"
             "[new_monster.skin_own]\n"
             "donor = 6\n"
             "basic_effect = 12\n");
    put_text("sk/bad/data/bad.toml",
             "[effect_skin.b1]\ntexture.66 = \"x.png\"\n"
             "[effect_skin.b2]\ntexture = \"x.png\"\n"
             "[effect_skin.b3]\ntint = [1, 2]\n"
             "[effect_skin.b4]\ntint = [300, 0, 0]\n"
             "[effect_skin.b5]\nhue = 200\n"
             "[effect_skin.b6]\ntint_screen = 1\n"
             "[effect_skin.b7]\nsparkle = 3\n"
             "[effect_skin.b13]\ntint_models = \"no\"\n");
    put_text("sk/zlater/data/later.toml", "[effect_skin.plain]\ntint_models = false\n"); /* a later mod turns one flag off */
    put_text("sk/bad/data/bad1.toml",
             "[effect_skin.b9]\ntexture.3 = \"missing.png\"\n"
             "[effect_skin.b10]\ntexture.4 = \"../escape.png\"\n"
             "[effect_skin.b11]\ntexture.5 = \"art/odd.png\"\n"
             "[effect_skin.b12]\ntexture.6 = \"art/notpng.png\"\n");
    put_text("sk/bad/data/bad2.toml",
             "[monster.3]\neffect_skin = 5\n"
             "[monster.7]\neffect_skin = \"b 8\"\n"
             "[monster.4]\nfx_module = 5\n"
             "[monster.5]\nbasic_effect = 187\n"
             "[skill.2]\nfx_module = 300\n");
    put_text("sk/bad/art/notpng.png", "this is not a picture");
    check(put_png("sk/bad/art/odd.png", 12, 8), "format: a picture with odd sides written");
    snprintf(path, sizeof(path), "%s/sk", g_tmp);
    scan = port_mods_scan(path);
    a = find_mod(scan, "skins");
    b = find_mod(scan, "bad");
    check(a >= 0 && b >= 0, "scan: two synthetic skin mods found");
    port_mods_scan_get(scan, a, &ui);
    check(ui.refused == 0, "scan: a skin with a picture, a tint, a hue and flags, monster references and basic_effect pass");
    check(has_message(scan, b, 2, "texture needs the number of the image it replaces, 0 to 65") && has_message(scan, b, 2, "needs [r, g, b] or [r, g, b, a]") &&
              has_message(scan, b, 2, "must be an integer from 0 to 255") && has_message(scan, b, 2, "hue needs a number of degrees") &&
              has_message(scan, b, 2, "tint_screen needs true or false") && has_message(scan, b, 2, "has no member \"sparkle\""),
          "scan: a texture number outside 0..65 or missing, a short tint, a channel over 255, a hue outside -180..180, a flag that is not a "
          "boolean and an unknown member are refused");
    check(has_message(scan, b, 2, "tint_models needs true or false"), "scan: tint_models that is not a boolean is refused");
    check(has_message(scan, b, 2, "missing.png does not exist") && has_message(scan, b, 2, "not a usable path") &&
              has_message(scan, b, 2, "power of two") && has_message(scan, b, 2, "not a PNG"),
          "scan: a missing picture, a path that leaves the mod, a picture whose sides are not powers of two and a file that is not a PNG are refused");
    check(has_message(scan, b, 2, "effect_skin needs the name") && has_message(scan, b, 2, "is not a skin name") && has_message(scan, b, 2, "fx_module = 5 is not a special-attack module") &&
              has_message(scan, b, 2, "basic_effect = 187 is out of range") && has_message(scan, b, 2, "fx_module = 300 is not"),
          "scan: a skin reference that is not a name, a special-attack module that Z_MODULE.MRG does not hold (monster and skill card) and a "
          "basic-attack module past the archive are refused");

    idx = port_mods_resolve(scan, "skins|bad|zlater", "", 1);
    port_mods_install(idx);
    k = port_fx_skin_find("blue_flame");
    check(port_fx_skin_count() == 2 && k >= 0 && port_fx_skin_of_monster(0) == k && port_fx_skin_of_monster(1) == -1 && port_fx_skin_of_monster(6) == -1,
          "install: two skins; monster 0 uses blue_flame, a name no mod defines leaves monster 1 without one, the others have none");
    check(port_mon_fx_b(0) == 172 && port_mon_fx_b(1) == 1 && port_mon_fx_b(6) == 6 && lbl_80175540[2].fxm.w.fx_module == 0xFFF,
          "install: basic_effect gives monster 0 module b172; the others keep their own; fx_module = 0xFFF (none) is accepted");
    id = port_monsters_find("skin_drake");
    check(id >= PORT_NEWMON_FIRST && port_fx_skin_of_monster(id) == port_fx_skin_find("plain") && port_mon_fx_b(id) == 6,
          "install: a new monster gets its skin; its basic attack is its donor's module");
    id = port_monsters_find("skin_twin");
    check(id >= PORT_NEWMON_FIRST && port_mon_fx_b(id) == 172 && port_fx_skin_of_monster(id) == -1,
          "install: a new monster follows its donor's module as a mod changed it (donor 0 -> b172); a donor's skin is not inherited");
    id = port_monsters_find("skin_own");
    check(id >= PORT_NEWMON_FIRST && port_mon_fx_b(id) == 12 && port_mon_fx_b(6) == 6, "install: a new monster's own basic_effect, the donor unchanged");
    port_mods_scan_free(scan); /* the index stays alive with the installed set */
}

static void test_runtime(void)
{
    static ArmySlotMonster am;
    BattleState saved_battle;
    s32 saved_scene = g_sys.cur_scene;
    int k = port_fx_skin_find("blue_flame");
    int plain = port_fx_skin_find("plain");
    int mon = -2, foreign = -1, special;
    TplImage oimg;
    TplDescriptor odesc;
    const TplDescriptor* d;

    memcpy(&saved_battle, &lbl_801BF7E0, sizeof(saved_battle));
    memset(&am, 0, sizeof(am));
    am.def = &lbl_80175540[0];
    am.id = 0;
    memset(&lbl_801BF7E0, 0, sizeof(lbl_801BF7E0));
    lbl_801BF7E0.side[1].monster[2].slot = &am;
    lbl_801BF7E0.acting_latch = (1 << 2) << 8; /* side 1, monster 2 */
    special = lbl_80175540[0].fxm.w.fx_module;

    g_sys.cur_scene = SCENE_TITLE;
    check(port_fx_skin_effect_start(0, 0, 172, &mon, &foreign) == -1 && mon == -1, "keying: outside a battle no effect gets a skin");
    g_sys.cur_scene = SCENE_BATTLE;
    check(port_fx_skin_effect_start(0, 0, 172, &mon, &foreign) == k && mon == 0 && foreign == 1,
          "keying: the acting monster's basic attack (module MON_FX_B(id)) gets its skin; a module a mod chose is foreign to the model");
    check(port_fx_skin_effect_start(1, 0, 0, &mon, &foreign) == -1 && mon == -1, "keying: a module that is not the acting monster's gets none");
    check(port_fx_skin_effect_start(2, 1, special, &mon, &foreign) == -1 && mon == 0,
          "keying: the special attack is the monster's, but this skin has special = false");
    lbl_801BF7E0.acting_latch = 0;
    check(port_fx_skin_effect_start(3, 0, 172, &mon, &foreign) == -1 && mon == -1, "keying: with nobody acting there is no skin");
    lbl_801BF7E0.acting_latch = (1 << 2) << 8;

    /* the texture lookup of the effect prelude */
    memset(&oimg, 0, sizeof(oimg));
    oimg.width = oimg.height = 64;
    oimg.format = GX_TF_CMPR;
    oimg.wrap_s = GX_CLAMP;
    oimg.wrap_t = GX_REPEAT;
    oimg.min_filter = GX_LIN_MIP_LIN;
    oimg.mag_filter = GX_LINEAR;
    odesc.image = &oimg;
    odesc.clut = NULL;
    check(port_fx_skin_texture(ASSET_EFFECT, 0, 45, &odesc) == &odesc, "remap: outside a module call the game's texture is used");
    port_fx_skin_enter(0);
    d = (const TplDescriptor*)port_fx_skin_texture(ASSET_EFFECT, 0, 45, &odesc);
    check(d != &odesc && d != NULL && d->image->width == 16 && d->image->height == 8 && d->image->format == GX_TF_RGBA8 && d->clut == NULL &&
              d->image->wrap_s == GX_CLAMP && d->image->wrap_t == GX_REPEAT && d->image->min_filter == GX_LINEAR && d->image->min_lod == d->image->max_lod,
          "remap: texture 45 is the skin's picture (16x8 RGBA8) with the replaced texture's wrap modes and no mipmap filter");
    check(port_fx_skin_texture(ASSET_EFFECT, 0, 44, &odesc) == &odesc && port_fx_skin_texture(ASSET_PICTURE, 0, 45, &odesc) == &odesc,
          "remap: another texture number, or another asset kind, is the game's");
    port_fx_skin_leave();

    /* the tint of prims */
    {
        GfxRectPrim r;
        uint8_t hc[0x10 + 3 * 16];
        GfxPrim* p = (GfxPrim*)hc;
        int i;

        memset(&r, 0, sizeof(r));
        r.hdr.flags = 7;
        r.hdr.tag = 0x30;
        r.hdr.count_m1 = 1;
        r.hdr.vtx_prog = 0x99B;
        r.color.r = 200;
        r.color.g = 100;
        r.color.b = 50;
        r.color.a = 255;
        port_fx_skin_tint_prim(&r);
        check(r.color.r == 200 && r.color.g == 100, "tint: nothing outside a skinned effect");
        port_fx_skin_slot_clear(1);
        port_fx_skin_effect_start(1, 0, 172, NULL, NULL);
        port_fx_skin_enter(1);
        check(port_fx_skin_tint_active() && port_fx_skin_current() == k, "tint: active inside the module call of a skinned effect");
        port_fx_skin_tint_prim(&r);
        /* tint [128, 255, 64], hue 30: the channels stay in range and the blue is cut to about a quarter of the hue-rotated value */
        check(r.color.a == 255 && r.color.r < 200 && r.color.b < 50, "tint: the rectangle's colour is multiplied (alpha kept by tint alpha 255)");
        memset(hc, 0, sizeof(hc));
        p->flags = 0x80 | 3; /* per-vertex colour, triangles */
        p->tag = sizeof(hc);
        p->count_m1 = 2;
        p->vtx_prog = 0x9B9B9B; /* colour, position; three times */
        for (i = 0; i < 3; i++) {
            u8* c = GFX_PRIM_DATA(p) + i * 16;

            c[0] = c[1] = c[2] = 255;
            c[3] = 255;
            ((float*)(c + 4))[0] = 1.0f; /* a position after each colour, left alone */
        }
        port_fx_skin_tint_prim(p);
        {
            u8* c0 = GFX_PRIM_DATA(p);
            u8* c2 = GFX_PRIM_DATA(p) + 32;

            check(c0[0] == c2[0] && c0[1] == c2[1] && c0[2] == c2[2] && c0[2] < 80 && c0[1] > 200 && ((float*)(c0 + 4))[0] == 1.0f,
                  "tint: every colour of a per-vertex prim is tinted the same way, the positions between them are untouched");
        }
        memset(&r, 0, sizeof(r));
        r.hdr.flags = 7 | 0x4000; /* draws a copy of the screen */
        r.hdr.tag = 0x30;
        r.hdr.count_m1 = 1;
        r.hdr.vtx_prog = 0x99B;
        r.color.r = r.color.g = r.color.b = 200;
        port_fx_skin_tint_prim(&r);
        check(r.color.b == 200, "tint: tint_screen = false leaves a prim that draws a copy of the screen alone");
        {
            union {
                GfxQuadPrim q;
                u8 raw[0x50];
            } t;
            GameTexBuf* slot3 = tex_slot_get(3);
            GameTexBuf* slot0 = tex_slot_get(0);

            check(slot3 != NULL && slot0 != NULL, "tint_models: the game's copy textures exist (slots 0 and 3)");
            if (slot3 != NULL && slot0 != NULL) {
                memset(&t, 0, sizeof(t));
                t.q.hdr.flags = 0x807; /* textured rectangle */
                t.q.hdr.tag = 0x48;
                t.q.hdr.count_m1 = 1;
                t.q.hdr.vtx_prog = 0x9D9DB;
                t.q.color.r = t.q.color.g = t.q.color.b = 200;
                t.q.color.a = 255;
                prim_set_tex_keep_mode(&t.q.hdr, slot3, 0);
                check(port_fx_skin_prim_copy_kind(&t.q.hdr) == 2, "tint_models: a prim that samples copy slot 3 is a model copy");
                port_fx_skin_tint_prim(&t.q.hdr);
                check(t.q.color.b == 200, "tint_models = false leaves a model copy (slot 3) alone");
                prim_set_tex_keep_mode(&t.q.hdr, slot0, 0);
                check(port_fx_skin_prim_copy_kind(&t.q.hdr) == 1, "tint_models: a prim that samples copy slot 0 is a screen copy");
                port_fx_skin_tint_prim(&t.q.hdr);
                check(t.q.color.b == 200, "tint_screen = false leaves a screen copy (slot 0) alone");
                prim_set_tex_keep_mode(&t.q.hdr, (GameTexBuf*)&am, 0); /* any other texture */
                check(port_fx_skin_prim_copy_kind(&t.q.hdr) == 0, "tint_models: a prim with another texture is the effect's own");
                port_fx_skin_tint_prim(&t.q.hdr);
                check(t.q.color.b < 100, "tint: the effect's own textured prim is still tinted with both copy switches off");
                gfx_tex_table_reset();
            }
        }
        r.hdr.flags = 9; /* a command */
        port_fx_skin_tint_prim(&r);
        check(r.color.b == 200, "tint: commands are never touched");

        /* through the game's submit call: the copy in the prim buffer is tinted, the caller's prim is not */
        {
            GfxOT ot;
            u8* buffer = game_arena_base;
            u8* table = game_arena_base + 0xC0000;
            u8* before;

            game_cmdbuf_init(buffer, buffer + 0xC0000);
            gfx_ot_init(&ot, (GfxBucket*)table, 12);
            memset(&r, 0, sizeof(r));
            r.hdr.flags = 7;
            r.hdr.tag = 0x30;
            r.hdr.count_m1 = 1;
            r.hdr.vtx_prog = 0x99B;
            r.color.r = r.color.g = r.color.b = 200;
            r.color.a = 255;
            before = game_cmdbuf_get_cursor();
            gfx_submit(&r.hdr, &ot, 3);
            check(r.color.b == 200 && ((GfxRectPrim*)before)->color.b < 100 && ((GfxRectPrim*)before)->color.a == 255,
                  "tint: gfx_submit tints the copy in the prim buffer and leaves the caller's prim as it was");
            port_fx_skin_leave();
            before = game_cmdbuf_get_cursor();
            gfx_submit(&r.hdr, &ot, 3);
            check(((GfxRectPrim*)before)->color.b == 200, "tint: after the module call the next prim is not tinted");
            game_cmdbuf_init(buffer, buffer + 0xC0000);
        }
        if (plain >= 0) {
            u8 c[4] = { 100, 100, 100, 200 };

            port_fx_skin_slot_clear(2);
            lbl_801BF7E0.acting_latch = 1; /* side 0, monster 0 */
            lbl_801BF7E0.side[0].monster[0].slot = &am;
            am.id = (u8)port_monsters_find("skin_drake");
            am.def = &lbl_80175540[am.id];
            check(port_fx_skin_effect_start(2, 0, 6, &mon, &foreign) == plain && mon == am.id && foreign == 1,
                  "keying: a new monster's basic attack (its donor's module) gets its skin and runs on a model it was not made for");
            check(port_fx_skin_effect_start(2, 1, (int)am.def->fxm.w.fx_module, &mon, &foreign) == plain,
                  "keying: its special attack too (special defaults to true)");
            port_fx_skin_enter(2);
            port_fx_skin_tint_rgba(c);
            {
                u8 m[4] = { 100, 100, 100, 200 };

                port_fx_skin_tint_model_rgba(m);
                check(m[3] == 200, "tint_models: a later mod's tint_models = false (over the first mod's true) leaves a model copy's colour alone");
            }
            port_fx_skin_leave();
            check(c[0] == 100 && c[3] == 100, "tint: alpha 128 of the skin halves the alpha and keeps the colour");
        }
    }
    {
        unsigned prims = 0, tex = 0, missing = 0;

        port_fx_skin_stats(&prims, &tex, &missing);
        check(prims >= 3 && tex >= 1, "counters: tinted prims and replaced textures are counted");
    }
    port_fx_skin_slot_clear(0);
    port_fx_skin_slot_clear(1);
    port_fx_skin_slot_clear(2);
    port_fx_skin_slot_clear(3);
    memcpy(&lbl_801BF7E0, &saved_battle, sizeof(saved_battle));
    g_sys.cur_scene = saved_scene;
}

int port_selftest_fxskin(void)
{
    char tmp[300];

    failures = 0;
    if (!port_fs_temp_dir(tmp, sizeof(tmp))) {
        check(0, "effect skins: no temp folder");
        return failures;
    }
    snprintf(g_tmp, sizeof(g_tmp), "%syugioh_fk_fxskin_%u", tmp, (unsigned)(time(NULL) ^ (unsigned)clock()));
    port_fs_remove_tree(g_tmp);
    SDL_CreateDirectory(g_tmp);

    port_mods_install(NULL);
    check(port_fx_skin_count() == 0 && port_mon_fx_b(0) == 0 && port_mon_fx_b(0xB0) == 0xB0 && port_mon_fx_b(0xBA) == 0xBA,
          "no mods: no skins, every monster's basic attack is its own module (MON_FX_B is the identity)");
    test_pictures();
    test_format();
    test_runtime();
    port_mods_install(NULL);
    check(port_fx_skin_count() == 0 && port_fx_skin_of_monster(0) == -1 && port_mon_fx_b(0) == 0, "no mods again: the skins and module choices are gone");

    port_fs_remove_tree(g_tmp);
    printf("[selftest] effect skins: %d failure(s)\n", failures);
    return failures;
}
