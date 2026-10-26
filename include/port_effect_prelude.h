/*
 * Force-included before every effect module translation unit in the PC build (after port_prelude.h; decomp_effects in
 * port/CMakeLists.txt, tools/effect_views.py, the layout self test). port/docs/effects.md, "Layout".
 *
 * The effect sources were written for the console: the work area of a module is seen through several struct types at
 * once (the top-level work struct, "host" and "scratch" views made of a few fields and `u8 padN[]` fillers whose sizes
 * are console offsets, pool entries copied around by size). A pointer member is 4 bytes there and 8 bytes on x64, so
 * on the host two views of one area stop agreeing the moment they differ in the pointers before a field. The fix is
 * to keep the console layout: every pointer member of an effect struct is a 32-bit pointer on the PC.
 *
 *   - Texture pointers (`GameTexBuf* tex`, about 750 members): from here on `GameTexBuf` names the same struct in
 *     address space 271, clang's `__ptr32 __uptr`, so `GameTexBuf*` is 4 bytes everywhere in the effect sources
 *     (members, parameters, locals). They are never dereferenced there: a module gets one from asset_get_image or
 *     fx_tex_slot_get, keeps it, compares it with NULL, copies it and passes it back to the game. So the value is a
 *     handle, not an address (effect_host.c keeps the table), and the game functions that take or return one are
 *     redirected to the wrappers below, which translate. The sources are not touched.
 *   - The other pointer members (`u8* table`, `FxHist*`, `FxTail2*`: pointers into the same work area) are marked
 *     FX_P32 in include/effect/lib/fxlib.h. The work areas are in the low 4 GB (effect_host.c).
 *
 * Nothing here changes what the GameCube build compiles: the decomp never sees this file.
 */
#ifndef PORT_EFFECT_PRELUDE_H
#define PORT_EFFECT_PRELUDE_H

#include "port_prelude.h"

#include <game/asset_path.h> /* TplDescriptor, asset_get_image */
#include <game/gxstate.h>    /* GameTexBuf, prim_set_tex_keep_mode, prim_set_tex, efb_tex_capture */
#include <game/model.h>      /* fx_tex_slot_get, model_set_attach_joint */
#include <game/battle.h>     /* battle_model_afterimage */
#include <effect/imports.h>  /* battle_model_attach_pos, battle_model_set_attach_joint */

/* The struct as the effect code sees it: pointers to it are 32 bits wide. */
typedef GameTexBuf PortGameTexBuf;
typedef GameTexBuf __attribute__((address_space(271))) PortFxTexObj;
#define GameTexBuf PortFxTexObj

/* Texture handles (effect_host.c): a nonzero 32-bit number standing for a texture pointer of the game, 0 for NULL. */
unsigned port_fx_tex_handle(const void* real);
void* port_fx_tex_real(unsigned handle);

/* Effect skins (port_fx_skin.h, mods stage 3b): the texture of the running effect's skin, its tint, and the notes on what a module asks
 * of the models. Outside a skinned effect the first two pass everything through unchanged. */
const void* port_fx_skin_texture(int kind, int sub, int index, const void* orig);
void port_fx_skin_tint_rgba(unsigned char* rgba);
void port_fx_skin_tint_model_rgba(unsigned char* rgba);
void port_fx_note_joint(int index, int joint, int ok);
void port_fx_note_point(int index, int ok);

/*
 * The game functions that take or return a texture and that the modules call. A texture an effect holds is a handle:
 * the lookups return one (asset_get_image as a fake TplDescriptor* because fx_sprites_step keeps it in one), and the calls
 * that take one translate it back to the game's pointer. Plain casts only, so no calling convention question arises.
 */
static __inline TplDescriptor* port_fx_tex_lookup(u8 kind, u8 sub, int index)
{
    return (TplDescriptor*)(uintptr_t)port_fx_tex_handle(port_fx_skin_texture(kind, sub, index, asset_get_image(kind, sub, index)));
}

static __inline GameTexBuf* port_fx_slot_tex(s32 index)
{
    return (GameTexBuf*)(uintptr_t)port_fx_tex_handle(fx_tex_slot_get(index));
}

static __inline s32 port_fx_tex_bind(GfxPrim* prim, GameTexBuf* tex, u32 mode)
{
    return prim_set_tex_keep_mode(prim, (PortGameTexBuf*)port_fx_tex_real((unsigned)(uintptr_t)tex), mode);
}

static __inline s32 port_fx_tex_bind_ex(GfxPrim* prim, GameTexBuf* tex, u32 mode, u32 a, u32 b, u32 c, u32 d)
{
    return prim_set_tex(prim, (PortGameTexBuf*)port_fx_tex_real((unsigned)(uintptr_t)tex), mode, a, b, c, d);
}

static __inline void port_fx_tex_copy(GameTexBuf* tex, u8 clear, u8 sync)
{
    efb_tex_capture((PortGameTexBuf*)port_fx_tex_real((unsigned)(uintptr_t)tex), clear, sync);
}

/*
 * model_capture_simple (draw a model slot into a screen copy) returns the texture it drew into, a real pointer. fx_flare_draw keeps
 * it in `w->tex` (a 32-bit GameTexBuf*): the value must be a handle, or the upper half of the pointer is lost and the
 * prim built from it names garbage (the self test died with "unsupported primitive type 192" in Aurora's FIFO).
 */
static __inline void* port_fx_model_tex(s32 slot, s32 flag)
{
    return (void*)(uintptr_t)port_fx_tex_handle(model_capture_simple(slot, flag));
}

/*
 * What a module asks of the models (port/docs/effects.md, "What a module asks of the models"): the joint it gives an attachment point
 * (battle_model_set_attach_joint through a battle handle, model_set_attach_joint on a model slot) and the points it reads back (battle_model_attach_pos). The game's own
 * functions already refuse a joint the model does not have (model_get_joint checks the joint count; the point then reads as missing), so
 * nothing here changes the result: the wrappers only note it, so that a module run on another model (a mod's basic_effect, a new
 * monster) says which point it did not get.
 */
static __inline s32 port_fx_attach_point(s32 handle, s32 index, Vec* out)
{
    s32 r = battle_model_attach_pos(handle, index, out);

    port_fx_note_point(index, r != 0);
    return r;
}

static __inline s32 port_fx_attach_joint(s32 handle, s32 index, s32 value)
{
    s32 r = battle_model_set_attach_joint(handle, index, value);

    port_fx_note_joint(index, value, r != 0);
    return r;
}

static __inline s32 port_fx_slot_joint(s32 slot, s32 index, s32 value)
{
    s32 r = model_set_attach_joint(slot, index, value);

    port_fx_note_joint(index, value, r != 0);
    return r;
}

/* The afterimage of a target model (battle_model_afterimage -> model_spawn_afterimage) fades between two colours: a skin's tint applies to them unless the skin
 * has tint_models = false. */
static __inline s32 port_fx_afterimage(s32 mask, u16 life, s32 blend, GXColor* color_from, GXColor* color_to, u8* part_mask, s32 flag)
{
    GXColor from, to;

    if (color_from != NULL) {
        from = *color_from;
        port_fx_skin_tint_model_rgba(&from.r);
        color_from = &from;
    }
    if (color_to != NULL) {
        to = *color_to;
        port_fx_skin_tint_model_rgba(&to.r);
        color_to = &to;
    }
    return battle_model_afterimage(mask, life, blend, color_from, color_to, part_mask, flag);
}

#define asset_get_image port_fx_tex_lookup
#define fx_tex_slot_get port_fx_slot_tex
#define prim_set_tex_keep_mode port_fx_tex_bind
#define prim_set_tex port_fx_tex_bind_ex
#define efb_tex_capture port_fx_tex_copy
#define model_capture_simple port_fx_model_tex
#define battle_model_attach_pos port_fx_attach_point
#define battle_model_set_attach_joint port_fx_attach_joint
#define model_set_attach_joint port_fx_slot_joint
#define battle_model_afterimage port_fx_afterimage

#endif
