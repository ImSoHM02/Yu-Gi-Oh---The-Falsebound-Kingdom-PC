/*
 * EFB copies into textures (GXSetTexCopyDst + GXCopyTex) and multisampling (port/docs/effects.md, "MSAA and depth copies").
 *
 * Aurora cannot copy the depth buffer of a multisampled EFB into a texture: the copy reaches its render worker thread, which logs
 * "Depth tex copies from multisampled EFB targets are not supported" at fatal level and aborts (lib/gfx/encoding.cpp, `Log.fatal`).
 * With graphics.msaa at 2x or more, a game that asks for a depth-format copy (a texture copy whose destination format is one of
 * GX_TF_Z8, GX_TF_Z16, GX_TF_Z24X8 or GX_CTF_Z*) therefore killed the process, the first time in the title's battle demo.
 *
 * The shim <dolphin/gx.h> redirects GXSetTexCopyDst and GXCopyTex here for every decomp source. A depth-format copy with MSAA on
 * is not forwarded to Aurora: the destination texture stays as it was (see the doc for what that costs the player), and the
 * first occurrence per caller is logged. Every other copy, and every copy with MSAA off, goes through unchanged. The
 * upstream fix (a multisampled-depth variant of Aurora's depth conversion shader) is proposed in port/docs/effects.md.
 *
 * GXSetTexCopySrc comes here too: a copy source that reaches below row 480 or right of column 640 cannot come from the PC's EFB
 * (the window's 640x480 frame; the console's EFB has 528 rows). HSD's shadow map pass sets its source (0 0 512 512) before it draws,
 * so such a source opens an offscreen framebuffer of the source's extent, where the pass draws as on the console, and the copy that
 * clears it closes it again (port_display_offscreen_begin, port/docs/lighting.md cause 6).
 */
#include <stdio.h>
#include <stdlib.h>

#include <dolphin/types.h>
#include <dolphin/gx.h>

#include "crash_handler.h"
#include "port_display.h"
#include "port_display_gx.h"
#include "port_loop.h" /* g_port_game_frame */

#undef GXSetTexCopySrc
#undef GXSetTexCopyDst
#undef GXCopyTex

/* The PC's EFB in the game's logical units (Aurora's configured framebuffer, the render mode's 640x480). */
#define PC_EFB_W 640
#define PC_EFB_H 480

/* Aurora's gx::is_depth_format (lib/gx/gx.hpp). */
static int is_depth_format(GXTexFmt fmt)
{
    return fmt == GX_TF_Z8 || fmt == GX_TF_Z16 || fmt == GX_TF_Z24X8 || fmt == GX_CTF_Z4 || fmt == GX_CTF_Z8M || fmt == GX_CTF_Z8L ||
           fmt == GX_CTF_Z16L;
}

static int s_force_skip = -1;      /* PORT_SKIP_DEPTH_COPY=1: drop depth copies with MSAA off too (compare against the MSAA-off picture) */
static unsigned s_msaa_override;   /* self test: pretend Aurora runs with this many samples (0 = the real value) */
static int s_skip;                 /* the destination set by the last GXSetTexCopyDst is a depth format and MSAA is on: the copy is dropped */
static unsigned s_skipped_total;   /* depth copies dropped since the start */
static unsigned s_logged;
static void* s_seen_callers[16];

unsigned port_gx_copy_skipped(void)
{
    return s_skipped_total;
}

static unsigned msaa_samples(void)
{
    return s_msaa_override != 0 ? s_msaa_override : port_display_msaa_samples();
}

int port_gx_copy_would_skip(GXTexFmt fmt)
{
    if (s_force_skip < 0) {
        const char* v = getenv("PORT_SKIP_DEPTH_COPY");

        s_force_skip = v != NULL && v[0] != '\0' && v[0] != '0';
    }
    return is_depth_format(fmt) && (msaa_samples() > 1 || s_force_skip);
}

void port_gx_copy_set_msaa_for_test(unsigned samples)
{
    s_msaa_override = samples;
}

int port_gx_copy_needs_offscreen(u16 left, u16 top, u16 width, u16 height)
{
    return (unsigned)left + width > PC_EFB_W || (unsigned)top + height > PC_EFB_H;
}

void port_GXSetTexCopySrc(u16 left, u16 top, u16 width, u16 height)
{
    static int s_offscreen = -1; /* PORT_COPY_OFFSCREEN=0: draw such passes into the EFB as before (a comparison) */

    if (s_offscreen < 0) {
        const char* v = getenv("PORT_COPY_OFFSCREEN");

        s_offscreen = !(v != NULL && v[0] == '0');
    }
    if (s_offscreen && port_gx_copy_needs_offscreen(left, top, width, height) && !port_display_offscreen_active()) {
        port_display_offscreen_begin(left + width, top + height);
    }
    GXSetTexCopySrc(left, top, width, height);
}

void port_GXSetTexCopyDst(u16 width, u16 height, GXTexFmt fmt, GXBool mipmap)
{
    s_skip = port_gx_copy_would_skip(fmt);
    if (s_skip) {
        return; /* neither this nor the GXCopyTex that follows reaches Aurora */
    }
    GXSetTexCopyDst(width, height, fmt, mipmap);
}

void port_GXCopyTex(void* dest, GXBool clear)
{
    if (s_skip) {
        void* caller[4];
        unsigned i;
        int n = port_stack_addresses(caller, 4);
        void* key = n > 1 ? caller[1] : (n > 0 ? caller[0] : NULL); /* [0] is the shared copy helper (efb_tex_capture), [1] the code that asked for it */
        int seen = 0;

        s_skipped_total++;
        if (s_skipped_total <= 6) {
            printf("[gx] depth-format EFB copy #%u dropped at game frame %d\n", s_skipped_total, g_port_game_frame);
        }
        for (i = 0; i < s_logged; i++) {
            seen |= s_seen_callers[i] == key;
        }
        if (!seen) {
            char names[4][96] = { "?", "?", "?", "?" };
            int k;

            if (s_logged < sizeof(s_seen_callers) / sizeof(s_seen_callers[0])) {
                s_seen_callers[s_logged++] = key;
            }
            for (k = 0; k < n; k++) {
                port_symbol_name(caller[k], names[k], 96);
            }
            printf("[gx] depth-format EFB copy skipped (MSAA %ux; Aurora cannot copy depth from a multisampled target): dest %p, from %s <- %s <- %s <- %s\n",
                   msaa_samples(), dest, names[0], names[1], names[2], names[3]);
        }
        s_skip = 0;
    } else {
        GXCopyTex(dest, clear);
    }
    if (clear) {
        port_display_offscreen_end(); /* the copy that clears the pass ends it (nothing when no offscreen pass is open) */
    }
}
