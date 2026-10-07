/*
 * GX symbols that Aurora does not define (link bring-up). All four are about the console's EFB/XFB
 * hardware path, which the native renderer does not have.
 */
#include <string.h>

#include <dolphin/gx.h>

/* EFB-to-XFB copy clamp (which border lines of the copy are cut). TODO(port-runtime): video.c sets
 * TOP/BOTTOM around its field copies; the native renderer has no interlaced fields, so nothing to do. */
void GXSetCopyClamp(GXFBClamp clamp)
{
    (void)clamp;
}

/* Rarely used hardware knobs; sys_init.c calls it once with GX_MT_XF_FLUSH. No host equivalent. */
void GXSetMisc(GXMiscToken token, u32 val)
{
    (void)token;
    (void)val;
}

/*
 * TODO(port-runtime): HSD's video.c calls this after the EFB copy and expects all queued drawing to be
 * finished. Aurora records GX commands and draws them from aurora_end_frame, so nothing is pending
 * to wait for; the draw-done callback path (GXSetDrawDoneCallback/GXDrawDone) is Aurora's.
 */
void GXWaitDrawDone(void)
{
}

/*
 * Range-adjusted fog table for GXSetFogRangeAdj (fog.c, only when a fog object enables range
 * adjustment). TODO(port-runtime): the SDK fills ten 12-bit factors from the projection matrix; the
 * native renderer's fog is per pixel and ignores the table, so it is zeroed.
 */
void GXInitFogAdjTable(GXFogAdjTable* table, u16 width, f32 projmtx[4][4])
{
    (void)width;
    (void)projmtx;
    memset(table, 0, sizeof(*table));
}
