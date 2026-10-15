/*
 * Model viewer and extractor: the small amount of platform glue the game's HSD library needs when it runs outside the game.
 *
 * The decomp headers (through the port's <dolphin/gx.h> shim, port/include/dolphin/gx.h) redirect a handful of GX calls to port_*
 * functions that live in the game port (widescreen layer, frame generation, HUD ordering). The viewer has none of those layers, so
 * they are plain pass-throughs here, except the two that matter for correct 3D: GXSetArray gets the extent of the vertex array from
 * the archive converter (the arrays stay big-endian, as the console's GPU reads them) and the channel colour calls keep the SDK's
 * per-component semantics (port/src/gx_chan.c is compiled in as it is). The retrace and the trace hooks are inert.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/gx.h>
#include <dolphin/os.h>
#include <dolphin/vi.h>

#include "dat_convert.h"

/* the shim's macros stand for the port functions defined below; this file needs Aurora's own functions */
#undef GXSetArray
#undef GXCallDisplayList
#undef GXSetProjection
#undef GXSetViewport
#undef GXSetScissor
#undef GXGetProjectionv
#undef GXBegin
#undef GXDrawDone
#undef GXSetTexCopyDst
#undef GXCopyTex
#undef GXSetChanMatColor
#undef GXSetChanAmbColor

/* ---- GX shims ------------------------------------------------------------------------------------------------------ */

void port_GXSetArray(GXAttr attr, const void* base, u8 stride)
{
    size_t extent = dat_blob_extent(base);

    if (extent == 0) {
        extent = 0x10000u; /* an array the converter did not register: the model code only points arrays at archive data */
    }
    GXSetArray(attr, base, (u32)extent, stride, false);
}

void port_GXCallDisplayList(const void* list, u32 nbytes)
{
    GXCallDisplayList(list, nbytes);
}

void port_GXSetProjection(f32 mtx[4][4], GXProjectionType type)
{
    GXSetProjection(mtx, type);
}

void port_GXSetViewport(f32 left, f32 top, f32 width, f32 height, f32 nearz, f32 farz)
{
    GXSetViewport(left, top, width, height, nearz, farz);
}

void port_GXSetScissor(u32 left, u32 top, u32 width, u32 height)
{
    GXSetScissor(left, top, width, height);
}

void port_GXGetProjectionv(f32* p)
{
    GXGetProjectionv(p);
}

void port_GXBegin(GXPrimitive type, GXVtxFmt fmt, u16 nverts)
{
    GXBegin(type, fmt, nverts);
}

void port_GXDrawDone(void)
{
    GXDrawDone();
}

void port_GXSetTexCopyDst(u16 width, u16 height, GXTexFmt fmt, GXBool mipmap)
{
    GXSetTexCopyDst(width, height, fmt, mipmap);
}

void port_GXCopyTex(void* dest, GXBool clear)
{
    GXCopyTex(dest, clear);
}

/* ---- hooks of the port's trace and HUD layers (inert) ---------------------------------------------------------------- */

int port_gx3d_active;
int port_gx3d_force_nolight;
int port_gx3d_force_nofog;

int port_hud_pending; /* port_hud_barrier.h: never set, there is no HUD layer here */

void port_hud_flush_deferred(void)
{
}

void port_hud_track_last_prim(float x0, float y0, float x1, float y1)
{
    (void)x0;
    (void)y0;
    (void)x1;
    (void)y1;
}

void port_display_note_draw(const char* what)
{
    (void)what;
}

void port_gx3d_begin_frame(int game_frame)
{
    (void)game_frame;
}

int port_gx3d_dl_skip(void)
{
    return 0;
}

void port_gx3d_log(const char* fmt, ...)
{
    (void)fmt;
}

void port_texmtx_loaded(const f32* m, u32 id, int type)
{
    (void)m;
    (void)id;
    (void)type;
}

void port_gx3d_log_lightobj(const char* what, const GXLightObj* obj, int id)
{
    (void)what;
    (void)obj;
    (void)id;
}

/* ---- CodeWarrior's reciprocal square root estimate (port/src/compat.c) ---------------------------------------------- */

#include <math.h>

double __frsqrte(double x)
{
    return 1.0 / sqrt(x);
}

/* ---- VI: no retrace, no XFB (port/src/sdk_vi.c is the game's paced version) ------------------------------------------ */

static u32 g_retrace;
static VIRetraceCallback g_pre, g_post;

u32 VIGetRetraceCount(void)
{
    return g_retrace;
}

VIRetraceCallback VISetPreRetraceCallback(VIRetraceCallback cb)
{
    VIRetraceCallback old = g_pre;

    g_pre = cb;
    return old;
}

VIRetraceCallback VISetPostRetraceCallback(VIRetraceCallback cb)
{
    VIRetraceCallback old = g_post;

    g_post = cb;
    return old;
}

/* HSD_InitComponent waits for a retrace once; nothing waits here. */
void VIWaitForRetrace(void)
{
    g_retrace++;
}

void VISetNextFrameBuffer(void* fb)
{
    (void)fb;
}

void VISetBlack(BOOL black)
{
    (void)black;
}

/* HSD's camera uses GXSetViewportJitter(..., VIGetNextField()) for the interlaced render mode; field 0 moves the viewport up by half a
 * pixel (top = -0.5 for a full-screen camera), which Aurora's native viewport does not accept (nothing is drawn). 1 = no shift. */
u32 VIGetNextField(void)
{
    return 1;
}

/* ---- HSD_Synth_804D6018 (port/src/hsd_glue.c) and HSD_JObjSetupMatrix ---------------------------------------------------- */

#include <game/hsd/jobj.h>
#include <sysdolphin/baselib/synth.h>

void HSD_JObjSetupMatrix(HSD_JObj* jobj)
{
    if (!jobj || !HSD_JObjMtxIsDirty_inline(jobj)) {
        return;
    }
    HSD_JObjSetupMatrixSub(jobj);
}

OSHeapHandle HSD_Synth_804D6018;

/* tobj.c is compiled with HSD_CObjGetInvViewingMtxPtrDirect redirected to this (the game port marks shadow matrices there). */
#include <sysdolphin/baselib/cobj.h>

MtxPtr port_shadow_inv_view(HSD_CObj* cobj)
{
    return HSD_CObjGetInvViewingMtxPtrDirect(cobj);
}

/* sdk_os.c tells the sound host when interrupts are enabled again; there is no sound here. */
void port_snd_interrupts_enabled(void)
{
}
