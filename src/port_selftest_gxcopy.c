/*
 * Self test of the EFB copy shim (--selftest, called from port_selftest.c): a copy into a depth-format texture is dropped while
 * multisampling is on (Aurora aborts on it) and every other copy is left alone (port/src/port_gx_copy.c,
 * port/docs/effects.md "MSAA and depth copies"). The real abort needs a multisampled Aurora; the process-level check for that is a
 * run of the battle demo with --set graphics.msaa=2x.
 */
#include "port_loop.h"

#include <stdio.h>
#include <stdlib.h>

#include <dolphin/gx.h>

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

int port_selftest_gxcopy(void)
{
    static const GXTexFmt depth[] = { GX_TF_Z8, GX_TF_Z16, GX_TF_Z24X8, GX_CTF_Z4, GX_CTF_Z8M, GX_CTF_Z8L, GX_CTF_Z16L };
    static const GXTexFmt color[] = { GX_TF_I4, GX_TF_IA8, GX_TF_RGB565, GX_TF_RGB5A3, GX_TF_RGBA8, GX_CTF_R4, GX_CTF_RA4, GX_CTF_GB8 };
    unsigned i;
    int depth_all = 1, depth_none = 1, color_none = 1;
    unsigned before;
    char dest[64];

    failures = 0;
    port_gx_copy_set_msaa_for_test(4);
    for (i = 0; i < sizeof(depth) / sizeof(depth[0]); i++) {
        depth_all &= port_gx_copy_would_skip(depth[i]);
    }
    for (i = 0; i < sizeof(color) / sizeof(color[0]); i++) {
        color_none &= !port_gx_copy_would_skip(color[i]);
    }
    check(depth_all, "with MSAA on, a copy into any depth-format texture (Z8, Z16, Z24X8, CTF Z4, Z8M, Z8L, Z16L) is dropped");
    check(color_none, "and a copy into a colour texture is not");
    /* the real entry points, outside a frame: a dropped copy must not reach Aurora (which would abort on a multisampled target) */
    before = port_gx_copy_skipped();
    port_GXSetTexCopyDst(640, 480, GX_TF_Z16, GX_FALSE);
    port_GXCopyTex(dest, GX_FALSE);
    check(port_gx_copy_skipped() == before + 1, "port_GXSetTexCopyDst + port_GXCopyTex with a Z16 destination drop the copy and count it");
    port_gx_copy_set_msaa_for_test(1);
    for (i = 0; i < sizeof(depth) / sizeof(depth[0]); i++) {
        depth_none &= !port_gx_copy_would_skip(depth[i]);
    }
    if (getenv("PORT_SKIP_DEPTH_COPY") == NULL) {
        check(depth_none, "with MSAA off a depth copy goes to Aurora as before");
    }
    port_gx_copy_set_msaa_for_test(0);
    /* the copy sources that need an offscreen pass (port/docs/lighting.md cause 6): only those past the PC's 640x480 EFB */
    check(port_gx_copy_needs_offscreen(0, 0, 512, 512) && port_gx_copy_needs_offscreen(0, 0, 256, 481) &&
              port_gx_copy_needs_offscreen(600, 0, 64, 64),
          "a copy source below row 480 or right of column 640 (the shadow map's 0 0 512 512) is drawn offscreen");
    check(!port_gx_copy_needs_offscreen(0, 0, 640, 480) && !port_gx_copy_needs_offscreen(0, 0, 256, 256) &&
              !port_gx_copy_needs_offscreen(320, 240, 320, 240),
          "and one inside it (screen captures, 256x256 shadow maps) is copied from the EFB as before");
    return failures;
}
