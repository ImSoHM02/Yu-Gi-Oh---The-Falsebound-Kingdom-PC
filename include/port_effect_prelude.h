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
 *     (members, parameters, locals). They are never dereferenced there: a module gets one from fn_8008FC84 or
 *     fn_8009786C, keeps it, compares it with NULL, copies it and passes it back to the game. So the value is a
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

#include <game/asset_path.h> /* TplDescriptor, fn_8008FC84 */
#include <game/gxstate.h>    /* GameTexBuf, fn_8009F914, fn_8009F7DC, fn_8009F260 */
#include <game/model.h>      /* fn_8009786C */

/* The struct as the effect code sees it: pointers to it are 32 bits wide. */
typedef GameTexBuf PortGameTexBuf;
typedef GameTexBuf __attribute__((address_space(271))) PortFxTexObj;
#define GameTexBuf PortFxTexObj

/* Texture handles (effect_host.c): a nonzero 32-bit number standing for a texture pointer of the game, 0 for NULL. */
unsigned port_fx_tex_handle(const void* real);
void* port_fx_tex_real(unsigned handle);

/*
 * The game functions that take or return a texture and that the modules call. A texture an effect holds is a handle:
 * the lookups return one (fn_8008FC84 as a fake TplDescriptor* because fx_sprites_step keeps it in one), and the calls
 * that take one translate it back to the game's pointer. Plain casts only, so no calling convention question arises.
 */
static __inline TplDescriptor* port_fx_tex_lookup(u8 kind, u8 sub, int index)
{
    return (TplDescriptor*)(uintptr_t)port_fx_tex_handle(fn_8008FC84(kind, sub, index));
}

static __inline GameTexBuf* port_fx_slot_tex(s32 index)
{
    return (GameTexBuf*)(uintptr_t)port_fx_tex_handle(fn_8009786C(index));
}

static __inline s32 port_fx_tex_bind(GfxPrim* prim, GameTexBuf* tex, u32 mode)
{
    return fn_8009F914(prim, (PortGameTexBuf*)port_fx_tex_real((unsigned)(uintptr_t)tex), mode);
}

static __inline s32 port_fx_tex_bind_ex(GfxPrim* prim, GameTexBuf* tex, u32 mode, u32 a, u32 b, u32 c, u32 d)
{
    return fn_8009F7DC(prim, (PortGameTexBuf*)port_fx_tex_real((unsigned)(uintptr_t)tex), mode, a, b, c, d);
}

static __inline void port_fx_tex_copy(GameTexBuf* tex, u8 clear, u8 sync)
{
    fn_8009F260((PortGameTexBuf*)port_fx_tex_real((unsigned)(uintptr_t)tex), clear, sync);
}

/*
 * fn_80097990 (draw a model slot into a screen copy) returns the texture it drew into, a real pointer. fx_flare_draw keeps
 * it in `w->tex` (a 32-bit GameTexBuf*): the value must be a handle, or the upper half of the pointer is lost and the
 * prim built from it names garbage (the self test died with "unsupported primitive type 192" in Aurora's FIFO).
 */
static __inline void* port_fx_model_tex(s32 slot, s32 flag)
{
    return (void*)(uintptr_t)port_fx_tex_handle(fn_80097990(slot, flag));
}

#define fn_8008FC84 port_fx_tex_lookup
#define fn_8009786C port_fx_slot_tex
#define fn_8009F914 port_fx_tex_bind
#define fn_8009F7DC port_fx_tex_bind_ex
#define fn_8009F260 port_fx_tex_copy
#define fn_80097990 port_fx_model_tex

#endif
