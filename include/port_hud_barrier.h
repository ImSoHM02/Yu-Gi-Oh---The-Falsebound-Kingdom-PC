/*
 * Draw-order barrier of the HUD layer (port/src/port_display_gx.c, port/docs/display.md "HUD anchoring").
 *
 * On a widescreen display the prims of the 2D pass are not drawn as the game submits them: gxstate_host.c keeps them until
 * the pass has shown which of them belong together (a window frame, its text and its icons must get the same anchor), and draws
 * them all at once. Anything else that draws or changes GX state in the meantime must see the prims drawn first, in submission
 * order, so every such call site runs port_hud_barrier() before it: the GX shims (port/include/dolphin/gx.h), the traced state
 * wrappers (port_gx3d.h), display lists, the cached state setters and EFB copies of gxstate.c, and the pass boundaries.
 * With nothing pending it is a load and a branch.
 */
#ifndef PORT_HUD_BARRIER_H
#define PORT_HUD_BARRIER_H

#ifdef __cplusplus
extern "C" {
#endif

extern int port_hud_pending;       /* prims are waiting (port_display_gx.c) */
void port_hud_flush_deferred(void); /* draws them (gxstate_host.c) */
/* The prim waiting last is the one with this box (HUD units): it was drawn over a 3D object (a battle target marker), so it follows
 * the 3D view instead of being anchored (PortHudPrim.track). Nothing happens when the last prim has another box or nothing waits. */
void port_hud_track_last_prim(float x0, float y0, float x1, float y1);

static inline void port_hud_barrier(void)
{
    if (port_hud_pending) {
        port_hud_flush_deferred();
    }
}

#ifdef __cplusplus
}
#endif

#endif
