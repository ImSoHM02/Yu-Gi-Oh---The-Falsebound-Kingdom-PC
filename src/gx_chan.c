/*
 * GXSetChanMatColor / GXSetChanAmbColor with the Dolphin SDK's per-component semantics (port/docs/lighting.md).
 *
 * The SDK keeps one RGBA register per channel pair (XF registers 0x100A to 0x100D) and a call with GX_COLOR0 or
 * GX_COLOR1 updates only the RGB part of it, one with GX_ALPHA0 or GX_ALPHA1 only the alpha part; only
 * GX_COLOR0A0 / GX_COLOR1A1 set all four components. HSD (tev.c, HSD_SetupChannel) relies on that: it sets
 * a material colour on GX_COLOR0A0 or GX_COLOR0 and then sets GX_ALPHA0 separately, with {0, 0, 0, alpha}.
 *
 * Aurora's versions (lib/dolphin/gx/GXLighting.cpp, commit 77997d4) write the whole packed colour of the call to
 * the register for either channel, so the GX_ALPHA0 call overwrote the RGB the previous call had set with black.
 * Every lit 3D surface was black (or dark where only the specular channel or an ambient term lit it). This file
 * keeps the four registers as a shadow and always hands Aurora the complete merged colour on GX_COLOR0A0 /
 * GX_COLOR1A1, for which both of its code paths agree.
 *
 * The shim <dolphin/gx.h> redirects the two functions here for every decomp source. The shadow is the register
 * file as the game has written it, starting from what GXInit sets.
 */
#include <dolphin/types.h>
#include <dolphin/gx.h>

#undef GXSetChanMatColor
#undef GXSetChanAmbColor

/* The values GXInit leaves (white material, black ambient; Aurora's GXInit sets the same through its own calls). */
static GXColor s_mat[2] = { { 255, 255, 255, 255 }, { 255, 255, 255, 255 } };
static GXColor s_amb[2] = { { 0, 0, 0, 0 }, { 0, 0, 0, 0 } };

static void set_channel(GXColor shadow[2], GXChannelID chan, GXColor c, void (*real)(GXChannelID, GXColor))
{
    int pair;

    switch (chan) {
    case GX_COLOR0:
    case GX_ALPHA0:
    case GX_COLOR0A0:
        pair = 0;
        break;
    case GX_COLOR1:
    case GX_ALPHA1:
    case GX_COLOR1A1:
        pair = 1;
        break;
    default:
        real(chan, c); /* not a lighting channel: let Aurora report it */
        return;
    }
    if (chan == GX_COLOR0A0 || chan == GX_COLOR1A1) {
        shadow[pair] = c;
    } else if (chan == GX_COLOR0 || chan == GX_COLOR1) {
        shadow[pair].r = c.r;
        shadow[pair].g = c.g;
        shadow[pair].b = c.b;
    } else {
        shadow[pair].a = c.a;
    }
    real(pair == 0 ? GX_COLOR0A0 : GX_COLOR1A1, shadow[pair]);
}

void port_GXSetChanMatColor(GXChannelID chan, GXColor color)
{
    set_channel(s_mat, chan, color, GXSetChanMatColor);
}

void port_GXSetChanAmbColor(GXChannelID chan, GXColor color)
{
    set_channel(s_amb, chan, color, GXSetChanAmbColor);
}
