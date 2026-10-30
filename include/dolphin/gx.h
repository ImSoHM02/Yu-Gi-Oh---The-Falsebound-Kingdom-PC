/*
 * Port shim over Aurora's <dolphin/gx.h>: the places where the decomp's
 * (Melee-derived, original Dolphin SDK) GX API differs from Aurora's.
 *
 *  - GXSetArray(attr, base, stride): Aurora's PC build needs the array size and
 *    an endianness flag (the draw happens later, on another thread, from the
 *    recorded pointer). HSD's vertex descriptor lists carry neither, so the call
 *    is routed to port_GXSetArray, which looks the size up (see port/src).
 *  - GXCallDisplayList(list, nbytes): the same signature; port_GXCallDisplayList checks (diagnostics only) that a model's
 *    display list still lies in a loaded archive before handing it to Aurora, which copies it into its command stream.
 *  - GXTevClampMode lives in the GXEnum.h shim.
 *  - GXWaitDrawDone and GXInitFogAdjTable (video.c, fog.c) are not declared by
 *    Aurora's headers.
 *  - GXSetChanMatColor / GXSetChanAmbColor(GX_COLOR0 / GX_ALPHA0 ...): per-component semantics of the SDK
 *    (port_GXSetChanMatColor and port_GXSetChanAmbColor, port/src/gx_chan.c, port/docs/lighting.md).
 *  - GXSetTexCopyDst / GXCopyTex: a copy of the EFB into a depth-format texture is dropped while multisampling is on, because
 *    Aurora aborts on it (port_GXSetTexCopyDst and port_GXCopyTex, port/src/port_gx_copy.c, port/docs/effects.md).
 *  - GXSetTexCopySrc: a copy source below row 480 (the shadow map's 512x512) opens an offscreen framebuffer for the pass, which
 *    the clearing GXCopyTex closes (port_GXSetTexCopySrc, port/src/port_gx_copy.c, port/docs/lighting.md cause 6).
 *  - GXDrawDone: the game ends every frame with it (HSD_VIGXSetDrawDone). With a frame rate above 30 the port holds the tick's
 *    commands back and presents them more than once, so port_GXDrawDone takes them instead of waiting for them
 *    (port/src/port_framegen.c, port/docs/frame-rate.md); at 30 Hz it is Aurora's GXDrawDone.
 */
#ifndef PORT_DOLPHIN_GX_H
#define PORT_DOLPHIN_GX_H

#include_next <dolphin/gx.h>

#ifdef __cplusplus
extern "C" {
#endif

void port_GXSetArray(GXAttr attr, const void* base, u8 stride);
void port_GXCallDisplayList(const void* list, u32 nbytes);

void GXWaitDrawDone(void);
void GXInitFogAdjTable(GXFogAdjTable* table, u16 width, f32 projmtx[4][4]);

/* The SDK updates only the RGB part of a channel's colour register for GX_COLOR0/1 and only the alpha part for
 * GX_ALPHA0/1 (HSD sets them in two calls); Aurora's versions overwrite the whole register. port/src/gx_chan.c. */
void port_GXSetChanMatColor(GXChannelID chan, GXColor color);
void port_GXSetChanAmbColor(GXChannelID chan, GXColor color);

/* Widescreen and HUD anchoring (port/src/port_display_gx.c, port/docs/display.md): projection, viewport and scissor go through
 * the display layer, which widens perspective cameras (Hor+) and places the 2D layer; with the 4:3 setting they pass through. */
void port_GXSetProjection(f32 mtx[4][4], GXProjectionType type);
void port_GXSetViewport(f32 left, f32 top, f32 width, f32 height, f32 nearz, f32 farz);
void port_GXSetScissor(u32 left, u32 top, u32 width, u32 height);
void port_GXGetProjectionv(f32* p);
void port_GXBegin(GXPrimitive type, GXVtxFmt fmt, u16 nverts); /* draw-order barrier of the HUD layer: port_hud_barrier.h */
void port_GXDrawDone(void);                                   /* frame generation: port_framegen.h */
void port_GXSetTexCopySrc(u16 left, u16 top, u16 width, u16 height); /* port_gx_copy.c */
int port_gx_copy_needs_offscreen(u16 left, u16 top, u16 width, u16 height); /* 1 when the source does not fit the PC's 640x480 EFB */
void port_GXSetTexCopyDst(u16 width, u16 height, GXTexFmt fmt, GXBool mipmap); /* port_gx_copy.c */
void port_GXCopyTex(void* dest, GXBool clear);
unsigned port_gx_copy_skipped(void); /* depth copies dropped so far */
int port_gx_copy_would_skip(GXTexFmt fmt);      /* 1 when a copy into a texture of this format is dropped (depth format with MSAA on) */
void port_gx_copy_set_msaa_for_test(unsigned samples); /* self test: 0 = the real sample count */

#ifdef __cplusplus
}
#endif

#define GXSetArray(attr, base, stride) port_GXSetArray((attr), (base), (stride))
#define GXCallDisplayList(list, nbytes) port_GXCallDisplayList((list), (nbytes))
#define GXSetChanMatColor port_GXSetChanMatColor
#define GXSetChanAmbColor port_GXSetChanAmbColor
#define GXSetProjection port_GXSetProjection
#define GXSetViewport port_GXSetViewport
#define GXSetScissor port_GXSetScissor
#define GXGetProjectionv port_GXGetProjectionv
#define GXBegin port_GXBegin
#define GXDrawDone port_GXDrawDone
#define GXSetTexCopySrc port_GXSetTexCopySrc
#define GXSetTexCopyDst port_GXSetTexCopyDst
#define GXCopyTex port_GXCopyTex

/* PORT_TRACE_GX3D: logging wrappers for the state calls of 3D drawing (port/include/port_gx3d.h, C only). */
#include "port_gx3d.h"

#endif
