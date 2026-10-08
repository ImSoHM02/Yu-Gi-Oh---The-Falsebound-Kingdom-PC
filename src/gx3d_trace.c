/*
 * PORT_TRACE_GX3D support (port/include/port_gx3d.h, port/docs/lighting.md): decides which game frames are traced and
 * prints the calls the wrappers hand it.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include <dolphin/gx.h>

#include "port_debug.h"

/* Aurora's private light object layout (lib/gx/gx.hpp, GXLightObj_), used only to print what a light holds. */
typedef struct PortGXLightObj {
    GXColor color;
    float a0, a1, a2;
    float k0, k1, k2;
    float px, py, pz;
    float nx, ny, nz;
} PortGXLightObj;

int port_gx3d_active;
int port_gx3d_force_nolight = -1;

static int range_first = -1;
static int range_last = -1;
static int range_parsed;

static void parse_range(void)
{
    const char* v = getenv("PORT_TRACE_GX3D");

    range_parsed = 1;
    if (v == NULL || v[0] == '\0') {
        return;
    }
    range_first = atoi(v);
    range_last = range_first;
    while (*v != '\0' && *v != '-') {
        v++;
    }
    if (*v == '-') {
        range_last = atoi(v + 1);
    }
}

/* The Developer tab's "trace the next frames" button (the same trace as PORT_TRACE_GX3D=<first>-<last>). */
void port_gx3d_trace_frames(int first, int last)
{
    range_first = first;
    range_last = last;
    range_parsed = 1;
}

void port_gx3d_begin_frame(int game_frame)
{
    if (port_gx3d_force_nolight < 0) {
        const char* v = getenv("PORT_GX3D_NOLIGHT");

        port_gx3d_force_nolight = v != NULL ? atoi(v) : 0; /* experiments, see port_gx3d.h */
    }
    if (!range_parsed) {
        parse_range();
    }
    port_gx3d_active = range_first >= 0 && game_frame >= range_first && game_frame <= range_last;
    if (port_gx3d_active) {
        printf("[gx3d] ---- game frame %d ----\n", game_frame);
    }
}

void port_gx3d_log(const char* fmt, ...)
{
    va_list ap;

    printf("[gx3d] ");
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

void port_gx3d_log_lightobj(const char* what, const GXLightObj* obj, int id)
{
    const PortGXLightObj* l = (const PortGXLightObj*)obj;

    printf("[gx3d] %s id %02x  color %02x %02x %02x %02x  cos_att %g %g %g  dist_att %g %g %g  pos %g %g %g  dir %g %g %g\n",
           what, id, l->color.r, l->color.g, l->color.b, l->color.a, l->a0, l->a1, l->a2, l->k0, l->k1, l->k2, l->px,
           l->py, l->pz, l->nx, l->ny, l->nz);
}
