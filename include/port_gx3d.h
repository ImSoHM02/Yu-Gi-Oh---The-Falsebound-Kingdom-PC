/*
 * PORT_TRACE_GX3D: a trace of the GX state calls the decompiled game makes while it draws 3D (channels, lights,
 * TEV, fog, matrices, z and alpha modes), for comparing the state a scene reaches Aurora with against what the code
 * intends and against Dolphin (docs/lighting.md).
 *
 * How it hooks in without touching the decomp: the shim <dolphin/gx.h> (include/dolphin/gx.h) includes this
 * header after Aurora's, and every traced GX function becomes a macro for a static inline wrapper below that logs and
 * then calls the real function. Only calls made from decomp sources (and port files that include <dolphin/gx.h>) are
 * seen; display lists are not decoded. The wrappers cost one load and one branch per call when the trace is off.
 *
 * Switch: PORT_TRACE_GX3D=<frame> or <first>-<last> (game frames, as counted by the port's main loop) prints the calls
 * of those frames to stdout with a "[gx3d]" prefix. port_gx3d_begin_frame() is called by port_loop.c.
 */
#ifndef PORT_GX3D_H
#define PORT_GX3D_H

#if defined(PORT_GX3D_TRACE) && !defined(__cplusplus)

#include "port_hud_barrier.h" /* each wrapper first draws the HUD prims that are waiting */


extern int port_gx3d_force_nolight; /* experiment: PORT_GX3D_NOLIGHT=1 turns lighting off in every channel */
extern int port_gx3d_force_nofog;   /* experiment: PORT_GX3D_NOFOG=1 turns fog off (every GXSetFog becomes GX_FOG_NONE) */
extern int port_gx3d_active; /* 1 while the current game frame is inside the traced range */
void port_gx3d_begin_frame(int game_frame);
int port_gx3d_dl_skip(void); /* PORT_DL_RANGE (diagnostic): 1 = leave this display list out */
void port_gx3d_log(const char* fmt, ...);
void port_texmtx_loaded(const f32* m, u32 id, int type); /* port_shadow_gx.c: called after every GXLoadTexMtxImm */
/* Prints the decoded contents of a light object (Aurora's private layout, trace only). */
void port_gx3d_log_lightobj(const char* what, const GXLightObj* obj, int id);

/* Online versus, the guest's turned view (src/port_vs_view.c, lane OV6): the 3D camera's matrices and lights on their way to GX. */
extern int port_vs_mirror_on;
int port_vs_mirror_pos_mtx(const float in[3][4], float out[3][4], unsigned int id);
int port_vs_mirror_nrm_mtx(const float in[3][4], float out[3][4], unsigned int id);
void port_vs_mirror_light_pos(float* x, float* y, float* z);
void port_vs_mirror_light_dir(float* x, float* y, float* z);

#define PGX_ON() (port_gx3d_active)
#define PGX_C(c) (c).r, (c).g, (c).b, (c).a

static inline void pgx_GXSetNumChans(u8 n)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetNumChans %u", (unsigned)n);
    GXSetNumChans(n);
}
static inline void pgx_GXSetChanCtrl(GXChannelID chan, GXBool enable, GXColorSrc amb, GXColorSrc mat, u32 mask,
                                     GXDiffuseFn diff, GXAttnFn attn)
{
    port_hud_barrier();
    if (PGX_ON())
        port_gx3d_log("GXSetChanCtrl chan %d enable %d amb_src %d mat_src %d lights %02x diff %d attn %d", (int)chan,
                      (int)enable, (int)amb, (int)mat, (unsigned)mask, (int)diff, (int)attn);
    if (port_gx3d_force_nolight == 1 && enable) {
        enable = GX_DISABLE;
    } else if (port_gx3d_force_nolight == 2 && enable) {
        attn = GX_AF_NONE;
    } else if (port_gx3d_force_nolight == 3 && enable) {
        diff = GX_DF_NONE;
    }
    GXSetChanCtrl(chan, enable, amb, mat, mask, diff, attn);
}
static inline void pgx_GXSetChanAmbColor(GXChannelID chan, GXColor c)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetChanAmbColor chan %d  %02x %02x %02x %02x", (int)chan, PGX_C(c));
    GXSetChanAmbColor(chan, c);
}
static inline void pgx_GXSetChanMatColor(GXChannelID chan, GXColor c)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetChanMatColor chan %d  %02x %02x %02x %02x", (int)chan, PGX_C(c));
    GXSetChanMatColor(chan, c);
}
static inline void pgx_GXInitLightColor(GXLightObj* o, GXColor c)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXInitLightColor %p  %02x %02x %02x %02x", (void*)o, PGX_C(c));
    GXInitLightColor(o, c);
}
static inline void pgx_GXInitLightPos(GXLightObj* o, f32 x, f32 y, f32 z)
{
    port_hud_barrier();
    if (port_vs_mirror_on) port_vs_mirror_light_pos(&x, &y, &z);
    if (PGX_ON()) port_gx3d_log("GXInitLightPos %p  %g %g %g", (void*)o, x, y, z);
    GXInitLightPos(o, x, y, z);
}
static inline void pgx_GXInitLightDir(GXLightObj* o, f32 x, f32 y, f32 z)
{
    port_hud_barrier();
    if (port_vs_mirror_on) port_vs_mirror_light_dir(&x, &y, &z);
    if (PGX_ON()) port_gx3d_log("GXInitLightDir %p  %g %g %g", (void*)o, x, y, z);
    GXInitLightDir(o, x, y, z);
}
static inline void pgx_GXInitLightAttn(GXLightObj* o, f32 a0, f32 a1, f32 a2, f32 k0, f32 k1, f32 k2)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXInitLightAttn %p  a %g %g %g  k %g %g %g", (void*)o, a0, a1, a2, k0, k1, k2);
    GXInitLightAttn(o, a0, a1, a2, k0, k1, k2);
}
static inline void pgx_GXInitLightDistAttn(GXLightObj* o, f32 d, f32 b, GXDistAttnFn fn)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXInitLightDistAttn %p  ref_dist %g ref_br %g fn %d", (void*)o, d, b, (int)fn);
    GXInitLightDistAttn(o, d, b, fn);
}
static inline void pgx_GXInitLightSpot(GXLightObj* o, f32 cutoff, GXSpotFn fn)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXInitLightSpot %p  cutoff %g fn %d", (void*)o, cutoff, (int)fn);
    GXInitLightSpot(o, cutoff, fn);
}
static inline void pgx_GXLoadLightObjImm(GXLightObj* o, GXLightID id)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log_lightobj("GXLoadLightObjImm", o, (int)id);
    GXLoadLightObjImm(o, id);
}
static inline void pgx_GXSetTevColor(GXTevRegID id, GXColor c)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetTevColor reg %d  %02x %02x %02x %02x", (int)id, PGX_C(c));
    GXSetTevColor(id, c);
}
static inline void pgx_GXSetTevKColor(GXTevKColorID id, GXColor c)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetTevKColor k%d  %02x %02x %02x %02x", (int)id, PGX_C(c));
    GXSetTevKColor(id, c);
}
static inline void pgx_GXSetNumTevStages(u8 n)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetNumTevStages %u", (unsigned)n);
    GXSetNumTevStages(n);
}
static inline void pgx_GXSetTevOrder(GXTevStageID s, GXTexCoordID coord, GXTexMapID map, GXChannelID color)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetTevOrder stage %d coord %d map %d chan %d", (int)s, (int)coord, (int)map, (int)color);
    GXSetTevOrder(s, coord, map, color);
}
static inline void pgx_GXSetTevColorIn(GXTevStageID s, GXTevColorArg a, GXTevColorArg b, GXTevColorArg c, GXTevColorArg d)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetTevColorIn stage %d  a %d b %d c %d d %d", (int)s, (int)a, (int)b, (int)c, (int)d);
    GXSetTevColorIn(s, a, b, c, d);
}
static inline void pgx_GXSetTevAlphaIn(GXTevStageID s, GXTevAlphaArg a, GXTevAlphaArg b, GXTevAlphaArg c, GXTevAlphaArg d)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetTevAlphaIn stage %d  a %d b %d c %d d %d", (int)s, (int)a, (int)b, (int)c, (int)d);
    GXSetTevAlphaIn(s, a, b, c, d);
}
static inline void pgx_GXSetTevColorOp(GXTevStageID s, GXTevOp op, GXTevBias bias, GXTevScale scale, GXBool clamp,
                                       GXTevRegID out)
{
    port_hud_barrier();
    if (PGX_ON())
        port_gx3d_log("GXSetTevColorOp stage %d  op %d bias %d scale %d clamp %d out %d", (int)s, (int)op, (int)bias,
                      (int)scale, (int)clamp, (int)out);
    GXSetTevColorOp(s, op, bias, scale, clamp, out);
}
static inline void pgx_GXSetTevAlphaOp(GXTevStageID s, GXTevOp op, GXTevBias bias, GXTevScale scale, GXBool clamp,
                                       GXTevRegID out)
{
    port_hud_barrier();
    if (PGX_ON())
        port_gx3d_log("GXSetTevAlphaOp stage %d  op %d bias %d scale %d clamp %d out %d", (int)s, (int)op, (int)bias,
                      (int)scale, (int)clamp, (int)out);
    GXSetTevAlphaOp(s, op, bias, scale, clamp, out);
}
static inline void pgx_GXSetTevKColorSel(GXTevStageID s, GXTevKColorSel sel)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetTevKColorSel stage %d sel %d", (int)s, (int)sel);
    GXSetTevKColorSel(s, sel);
}
static inline void pgx_GXSetTevKAlphaSel(GXTevStageID s, GXTevKAlphaSel sel)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetTevKAlphaSel stage %d sel %d", (int)s, (int)sel);
    GXSetTevKAlphaSel(s, sel);
}
static inline void pgx_GXSetNumTexGens(u8 n)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetNumTexGens %u", (unsigned)n);
    GXSetNumTexGens(n);
}
static inline void pgx_GXSetTexCoordGen2(GXTexCoordID dst, GXTexGenType fn, GXTexGenSrc src, u32 mtx, GXBool norm,
                                         u32 post)
{
    port_hud_barrier();
    if (PGX_ON())
        port_gx3d_log("GXSetTexCoordGen2 coord %d type %d src %d mtx %u norm %d post %u", (int)dst, (int)fn, (int)src,
                      (unsigned)mtx, (int)norm, (unsigned)post);
    GXSetTexCoordGen2(dst, fn, src, mtx, norm, post);
}
static inline void pgx_GXLoadTexObj(GXTexObj* o, GXTexMapID id)
{
    port_hud_barrier();
    if (PGX_ON()) {
        const u8* d = (const u8*)GXGetTexObjData(o);
        unsigned h = 2166136261u;
        int i;

        for (i = 0; d != NULL && i < 64; i++) h = (h ^ d[i]) * 16777619u;
        port_gx3d_log("GXLoadTexObj %p map %d  data %p (hash64 %08x) %ux%u fmt %d wrap %d/%d tlut %u", (void*)o, (int)id, (const void*)d, h,
                      (unsigned)GXGetTexObjWidth(o), (unsigned)GXGetTexObjHeight(o), (int)GXGetTexObjFmt(o), (int)GXGetTexObjWrapS(o),
                      (int)GXGetTexObjWrapT(o), (unsigned)GXGetTexObjTlut(o));
    }
    GXLoadTexObj(o, id);
}
static inline void pgx_GXSetFog(GXFogType type, f32 start, f32 end, f32 nearz, f32 farz, GXColor c)
{
    port_hud_barrier();
    if (PGX_ON())
        port_gx3d_log("GXSetFog type %d start %g end %g near %g far %g  %02x %02x %02x %02x", (int)type, start, end,
                      nearz, farz, PGX_C(c));
    if (port_gx3d_force_nofog) type = GX_FOG_NONE;
    GXSetFog(type, start, end, nearz, farz, c);
}
static inline void pgx_GXSetCullMode(GXCullMode m)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetCullMode %d", (int)m);
    GXSetCullMode(m);
}
static inline void pgx_GXSetZMode(GXBool en, GXCompare fn, GXBool upd)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetZMode enable %d func %d update %d", (int)en, (int)fn, (int)upd);
    GXSetZMode(en, fn, upd);
}
static inline void pgx_GXSetAlphaCompare(GXCompare c0, u8 r0, GXAlphaOp op, GXCompare c1, u8 r1)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetAlphaCompare %d %u  op %d  %d %u", (int)c0, (unsigned)r0, (int)op, (int)c1, (unsigned)r1);
    GXSetAlphaCompare(c0, r0, op, c1, r1);
}
static inline void pgx_GXSetBlendMode(GXBlendMode t, GXBlendFactor s, GXBlendFactor d, GXLogicOp op)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetBlendMode type %d src %d dst %d op %d", (int)t, (int)s, (int)d, (int)op);
    GXSetBlendMode(t, s, d, op);
}
static inline void pgx_GXLoadNrmMtxImm(f32 m[3][4], u32 id)
{
    f32 mirrored[3][4];

    port_hud_barrier();
    if (port_vs_mirror_on && port_vs_mirror_nrm_mtx((const float(*)[4])m, mirrored, id)) m = mirrored;
    if (PGX_ON())
        port_gx3d_log("GXLoadNrmMtxImm id %u  [%g %g %g | %g %g %g | %g %g %g]", (unsigned)id, m[0][0], m[0][1], m[0][2],
                      m[1][0], m[1][1], m[1][2], m[2][0], m[2][1], m[2][2]);
    GXLoadNrmMtxImm(m, id);
}
static inline void pgx_GXLoadPosMtxImm(f32 m[3][4], u32 id)
{
    f32 mirrored[3][4];

    port_hud_barrier();
    if (port_vs_mirror_on && port_vs_mirror_pos_mtx((const float(*)[4])m, mirrored, id)) m = mirrored;
    if (PGX_ON())
        port_gx3d_log("GXLoadPosMtxImm id %u  [%g %g %g %g | %g %g %g %g | %g %g %g %g]", (unsigned)id, m[0][0], m[0][1],
                      m[0][2], m[0][3], m[1][0], m[1][1], m[1][2], m[1][3], m[2][0], m[2][1], m[2][2], m[2][3]);
    GXLoadPosMtxImm(m, id);
}
static inline void pgx_GXSetProjection(f32 m[4][4], GXProjectionType t)
{
    port_hud_barrier();
    if (PGX_ON())
        port_gx3d_log("GXSetProjection type %d  [%g %g %g %g | %g %g %g %g | %g %g %g %g | %g %g %g %g]", (int)t, m[0][0],
                      m[0][1], m[0][2], m[0][3], m[1][0], m[1][1], m[1][2], m[1][3], m[2][0], m[2][1], m[2][2], m[2][3],
                      m[3][0], m[3][1], m[3][2], m[3][3]);
    GXSetProjection(m, t);
}
static inline void pgx_GXSetViewport(f32 l, f32 t, f32 w, f32 h, f32 n, f32 f)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetViewport %g %g %g %g near %g far %g", l, t, w, h, n, f);
    GXSetViewport(l, t, w, h, n, f);
}
static inline void pgx_GXSetCurrentMtx(u32 id)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetCurrentMtx %u", (unsigned)id);
    GXSetCurrentMtx(id);
}

static inline void pgx_GXClearVtxDesc(void)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXClearVtxDesc");
    GXClearVtxDesc();
}
static inline void pgx_GXSetVtxDesc(GXAttr attr, GXAttrType type)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetVtxDesc attr %d type %d", (int)attr, (int)type);
    GXSetVtxDesc(attr, type);
}
static inline void pgx_GXSetVtxAttrFmt(GXVtxFmt fmt, GXAttr attr, GXCompCnt cnt, GXCompType type, u8 frac)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetVtxAttrFmt fmt %d attr %d cnt %d type %d frac %u", (int)fmt, (int)attr, (int)cnt, (int)type, (unsigned)frac);
    GXSetVtxAttrFmt(fmt, attr, cnt, type, frac);
}

static inline void pgx_GXInitTlutObj(GXTlutObj* o, const void* data, GXTlutFmt fmt, u16 n)
{
    port_hud_barrier();
    if (PGX_ON()) {
        const u8* d = (const u8*)data;
        unsigned h = 2166136261u;
        unsigned i;

        for (i = 0; d != NULL && i < (unsigned)n * 2u; i++) h = (h ^ d[i]) * 16777619u;
        port_gx3d_log("GXInitTlutObj %p data %p fmt %d entries %u hash %08x", (void*)o, data, (int)fmt, (unsigned)n, h);
    }
    GXInitTlutObj(o, data, fmt, n);
}
static inline void pgx_GXLoadTlut(const GXTlutObj* o, u32 idx)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXLoadTlut %p name %u", (const void*)o, (unsigned)idx);
    GXLoadTlut(o, idx);
}
static inline void pgx_GXLoadTexMtxImm(f32 m[][4], u32 id, GXTexMtxType type)
{
    port_hud_barrier();
    if (PGX_ON()) {
        if (type == GX_MTX3x4)
            port_gx3d_log("GXLoadTexMtxImm id %u 3x4 [%g %g %g %g | %g %g %g %g | %g %g %g %g]", (unsigned)id, m[0][0], m[0][1], m[0][2],
                          m[0][3], m[1][0], m[1][1], m[1][2], m[1][3], m[2][0], m[2][1], m[2][2], m[2][3]);
        else
            port_gx3d_log("GXLoadTexMtxImm id %u 2x4 [%g %g %g %g | %g %g %g %g]", (unsigned)id, m[0][0], m[0][1], m[0][2], m[0][3],
                          m[1][0], m[1][1], m[1][2], m[1][3]);
    }
    GXLoadTexMtxImm(m, id, type);
    port_texmtx_loaded(&m[0][0], id, (int)type); /* marks the shadow matrices for frame generation (src/port_shadow_gx.c) */
}
static inline void pgx_GXCopyTex(void* dest, GXBool clear)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXCopyTex dest %p clear %d", dest, (int)clear);
    GXCopyTex(dest, clear);
}
static inline void pgx_GXSetTexCopySrc(u16 l, u16 t, u16 w, u16 h)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetTexCopySrc %u %u %u %u", (unsigned)l, (unsigned)t, (unsigned)w, (unsigned)h);
    GXSetTexCopySrc(l, t, w, h);
}
static inline void pgx_GXSetTexCopyDst(u16 w, u16 h, GXTexFmt fmt, GXBool mip)
{
    port_hud_barrier();
    if (PGX_ON()) port_gx3d_log("GXSetTexCopyDst %u %u fmt %d mip %d", (unsigned)w, (unsigned)h, (int)fmt, (int)mip);
    GXSetTexCopyDst(w, h, fmt, mip);
}


#define GXInitTlutObj pgx_GXInitTlutObj
#define GXLoadTlut pgx_GXLoadTlut
#define GXLoadTexMtxImm pgx_GXLoadTexMtxImm
#undef GXCopyTex /* the shim redirected these three to port_GX* (src/port_gx_copy.c); the wrappers call those */
#undef GXSetTexCopySrc
#undef GXSetTexCopyDst
#define GXCopyTex pgx_GXCopyTex
#define GXSetTexCopySrc pgx_GXSetTexCopySrc
#define GXSetTexCopyDst pgx_GXSetTexCopyDst
#define GXSetNumChans pgx_GXSetNumChans
#define GXSetChanCtrl pgx_GXSetChanCtrl
#undef GXSetChanAmbColor /* the shim redirected both to port_GXSetChan*Color (src/gx_chan.c); the wrappers call those */
#undef GXSetChanMatColor
#define GXSetChanAmbColor pgx_GXSetChanAmbColor
#define GXSetChanMatColor pgx_GXSetChanMatColor
#define GXInitLightColor pgx_GXInitLightColor
#define GXInitLightPos pgx_GXInitLightPos
#define GXInitLightDir pgx_GXInitLightDir
#define GXInitLightAttn pgx_GXInitLightAttn
#define GXInitLightDistAttn pgx_GXInitLightDistAttn
#define GXInitLightSpot pgx_GXInitLightSpot
#define GXLoadLightObjImm pgx_GXLoadLightObjImm
#define GXSetTevColor pgx_GXSetTevColor
#define GXSetTevKColor pgx_GXSetTevKColor
#define GXSetNumTevStages pgx_GXSetNumTevStages
#define GXSetTevOrder pgx_GXSetTevOrder
#define GXSetTevColorIn pgx_GXSetTevColorIn
#define GXSetTevAlphaIn pgx_GXSetTevAlphaIn
#define GXSetTevColorOp pgx_GXSetTevColorOp
#define GXSetTevAlphaOp pgx_GXSetTevAlphaOp
#define GXSetTevKColorSel pgx_GXSetTevKColorSel
#define GXSetTevKAlphaSel pgx_GXSetTevKAlphaSel
#define GXSetNumTexGens pgx_GXSetNumTexGens
#define GXSetTexCoordGen2 pgx_GXSetTexCoordGen2
#define GXLoadTexObj pgx_GXLoadTexObj
#define GXSetFog pgx_GXSetFog
#define GXSetCullMode pgx_GXSetCullMode
#define GXSetZMode pgx_GXSetZMode
#define GXSetAlphaCompare pgx_GXSetAlphaCompare
#define GXSetBlendMode pgx_GXSetBlendMode
#define GXLoadNrmMtxImm pgx_GXLoadNrmMtxImm
#define GXLoadPosMtxImm pgx_GXLoadPosMtxImm
#undef GXSetProjection /* the shim redirected these two to port_GX* (src/port_display_gx.c); the wrappers call those */
#undef GXSetViewport
#define GXSetProjection pgx_GXSetProjection
#define GXSetViewport pgx_GXSetViewport
#define GXSetCurrentMtx pgx_GXSetCurrentMtx
#define GXClearVtxDesc pgx_GXClearVtxDesc
#define GXSetVtxDesc pgx_GXSetVtxDesc
#define GXSetVtxAttrFmt pgx_GXSetVtxAttrFmt

#endif /* PORT_GX3D_TRACE, C only */
#endif /* PORT_GX3D_H */
