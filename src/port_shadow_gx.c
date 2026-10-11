/*
 * Marks the shadow texture matrices the game loads, for frame generation (port/docs/frame-rate.md, "Shadows").
 *
 * tobj.c (TObjSetupMtx, TEX_COORD_SHADOW) builds the matrix a shadow receiver reads its shadow map with as
 * `tobj->mtx * inverse(current camera view)` and loads it with GXLoadTexMtxImm into a post-transform texture matrix slot, where the
 * texture matrices of every UV scroll go too. The command stream does not tell the two apart, and the matrix has to be interpolated
 * with the shadow pass that renders the map, so it is marked where it is made: the one place in tobj.c that asks for the inverse
 * view is the shadow case, so port/CMakeLists.txt compiles tobj.c with HSD_CObjGetInvViewingMtxPtrDirect redirected to
 * port_shadow_inv_view (below), which only remembers that the next texture matrix load is a shadow matrix; the wrapper of
 * GXLoadTexMtxImm (port/include/port_gx3d.h) reports each load to port_texmtx_loaded, which hands that one to the frame
 * generator (port_framegen_note_shadow_mtx). No decomp source is changed.
 */
#include <dolphin/gx.h>
#include <dolphin/types.h>

#include <sysdolphin/baselib/cobj.h>

#include "port_framegen.h"

static int s_shadow_pending; /* the last asker for an inverse view was tobj.c's shadow case and its matrix has not been loaded yet */

MtxPtr port_shadow_inv_view(HSD_CObj* cobj)
{
    s_shadow_pending = 1;
    return HSD_CObjGetInvViewingMtxPtrDirect(cobj);
}

/* Every GXLoadTexMtxImm of the decomp sources calls this after the load (port_gx3d.h). */
void port_texmtx_loaded(const f32* m, u32 id, int type)
{
    if (!s_shadow_pending) {
        return;
    }
    s_shadow_pending = 0;
    if (type == (int)GX_MTX3x4 && id >= (u32)GX_PTTEXMTX0) {
        port_framegen_note_shadow_mtx(m);
    }
}
