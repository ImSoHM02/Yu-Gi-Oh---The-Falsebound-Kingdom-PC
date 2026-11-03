/*
 * Marks the shadow texture matrices the game loads, for frame generation (docs/frame-rate.md, "Shadows").
 *
 * tobj.c (TObjSetupMtx, TEX_COORD_SHADOW) builds the matrix a shadow receiver reads its shadow map with as
 * `tobj->mtx * inverse(current camera view)` and loads it with GXLoadTexMtxImm into a post-transform texture matrix slot, where the
 * texture matrices of every UV scroll go too. The command stream does not tell the two apart, and the matrix has to be interpolated
 * with the shadow pass that renders the map, so it is marked where it is made: the one place in tobj.c that asks for the inverse
 * view is the shadow case, so CMakeLists.txt compiles tobj.c with HSD_CObjGetInvViewingMtxPtrDirect redirected to
 * port_shadow_inv_view (below), which only remembers that the next texture matrix load is a shadow matrix; the wrapper of
 * GXLoadTexMtxImm (include/port_gx3d.h) reports each load to port_texmtx_loaded, which hands that one to the frame
 * generator (port_framegen_note_shadow_mtx). No decomp source is changed.
 */
#include <dolphin/gx.h>
#include <dolphin/types.h>

#include <sysdolphin/baselib/cobj.h>

#include "port_framegen.h"
#include "port_vs_view.h"

static int s_shadow_pending; /* the last asker for an inverse view was tobj.c's shadow case and its matrix has not been loaded yet */

MtxPtr port_shadow_inv_view(HSD_CObj* cobj)
{
    static Mtx turned;

    s_shadow_pending = 1;
    if (port_vs_mirror_on && port_vs_mirror_inv_view((const float(*)[4])HSD_CObjGetInvViewingMtxPtrDirect(cobj), turned)) {
        return turned; /* online versus, the guest's turned view (port_vs_view.c): a copy, the camera's own matrix is not touched */
    }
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
