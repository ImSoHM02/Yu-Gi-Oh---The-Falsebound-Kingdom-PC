/*
 * Archive layouts of the HSD descriptor types and the game's scene_data, for
 * dat_convert. File offsets are the GameCube layout (they match the offset
 * comments in src/sysdolphin/baselib/*.h and, with 4-byte pointers, offsetof);
 * host offsets come from offsetof() on the decomp's own structs. Counts,
 * terminators and conditions mirror the DAT_COUNT / DAT_TERMINATED / DAT_IF
 * annotations of those headers.
 *
 * Coverage: the joint tree with DObj/MObj/PObj/TObj, envelopes, the animation
 * sets (joint, material/texture, shape), the camera. Not covered yet (counted as
 * "untyped"): splines, particle lists, RObj expressions/bytecode.
 */
#include <stddef.h>

#include <dolphin/gx.h>
#include <game/model.h>
#include <sysdolphin/baselib/aobj.h>
#include <sysdolphin/baselib/cobj.h>
#include <sysdolphin/baselib/dobj.h>
#include <sysdolphin/baselib/fobj.h>
#include <sysdolphin/baselib/jobj.h>
#include <sysdolphin/baselib/mobj.h>
#include <sysdolphin/baselib/pobj.h>
#include <sysdolphin/baselib/robj.h>
#include <sysdolphin/baselib/spline.h>
#include <sysdolphin/baselib/tobj.h>
#include <sysdolphin/baselib/wobj.h>

#include "dat_hsd_types.h"

#define SC(T, m, off, kind, n) { (off), (uint16_t)offsetof(T, m), (kind), (n), 0, NULL, NULL, NULL, #m }
#define SCC(T, m, off, kind, n, cond) { (off), (uint16_t)offsetof(T, m), (kind), (n), 0, NULL, NULL, (cond), #m }
#define PT(T, m, off, mode, target, count, cond) \
    { (off), (uint16_t)offsetof(T, m), DK_PTR, 1, (mode), (target), (count), (cond), #m }
#define PTX(T, m, off, mode, target) \
    { (off), (uint16_t)offsetof(T, m), DK_PTR, 1, (mode), (target), NULL, NULL, #m, 1 }
#define TYPE(name, fsize, T, fields, endfn) \
    const DatType name = { #T, (fsize), (uint16_t)sizeof(T), fields, (int)(sizeof(fields) / sizeof((fields)[0])), endfn }

#define ISEND_WORD0(name, val) static int name(const uint8_t* e) { return ((uint32_t)e[0] << 24 | (uint32_t)e[1] << 16 | (uint32_t)e[2] << 8 | e[3]) == (val); }

/* ---- forward declarations of the types -------------------------------------- */
extern const DatType T_Joint, T_DObjDesc, T_MObjDesc, T_Material, T_PEDesc, T_TObjDesc, T_ImageDesc, T_TlutDesc,
    T_TexLODDesc, T_TObjTevDesc, T_PObjDesc, T_VtxDesc, T_EnvelopeDesc, T_ShapeSetDesc, T_AnimJoint, T_AObjDesc,
    T_FObjDesc, T_RObjAnimJoint, T_MatAnimJoint, T_MatAnim, T_TexAnim, T_RenderAnim, T_ChanAnim, T_ShapeAnimJoint,
    T_ShapeAnimDObj, T_ShapeAnim, T_RObjDesc, T_IKHintDesc, T_CObjDesc, T_WObjDesc, T_CameraAnim, T_WObjAnim,
    T_Mtx, T_Vec3, T_ModelSetDesc, T_SceneCamera, T_SceneData, T_RvalueList, T_ExpDesc, T_ByteCodeExpDesc, T_Spline, T_F32, T_F32x5;

/* ---- small helper types ----------------------------------------------------- */
static const DatField F_Vec3[] = { SC(Vec3, x, 0, DK_F32, 3) };
TYPE(T_Vec3, 0xC, Vec3, F_Vec3, NULL);

typedef struct HostMtx { Mtx m; } HostMtx;
static const DatField F_Mtx[] = { SC(HostMtx, m, 0, DK_F32, 12) };
TYPE(T_Mtx, 0x30, HostMtx, F_Mtx, NULL);

/* ---- splines (path animation): control points and arc-length tables of unknown length -------------- */
typedef struct HostF32 { f32 v; } HostF32;
typedef struct HostF32x5 { f32 v[5]; } HostF32x5;
static const DatField F_F32[] = { SC(HostF32, v, 0, DK_F32, 1) };
TYPE(T_F32, 4, HostF32, F_F32, NULL);
static const DatField F_F32x5[] = { SC(HostF32x5, v, 0, DK_F32, 5) };
TYPE(T_F32x5, 0x14, HostF32x5, F_F32x5, NULL);
/* element counts follow how splGetSplinePoint / splArcLength* index the arrays */
static int c_spline_cv(const void* p)
{
    const HSD_Spline* sp = (const HSD_Spline*)p;
    switch (sp->type) {
    case 0: return sp->numcv;
    case 1: return (sp->numcv - 1) * 3 + 1;   /* bezier: 3 control points per segment, plus the first */
    default: return sp->numcv + 2;            /* b-spline, cardinal: one before and one after the span */
    }
}
static int c_spline_seglen(const void* p) { return ((const HSD_Spline*)p)->numcv; }
static int c_spline_segpoly(const void* p) { return ((const HSD_Spline*)p)->numcv - 1; }
static const DatField F_Spline[] = {
    SC(HSD_Spline, type, 0x00, DK_U8, 1),
    SC(HSD_Spline, numcv, 0x02, DK_S16, 1),
    SC(HSD_Spline, tension, 0x04, DK_F32, 1),
    PT(HSD_Spline, cv, 0x08, DP_OBJ_ARRAY, &T_Vec3, c_spline_cv, NULL),
    SC(HSD_Spline, totalLength, 0x0C, DK_F32, 1),
    PT(HSD_Spline, segLength, 0x10, DP_OBJ_ARRAY, &T_F32, c_spline_seglen, NULL),
    PT(HSD_Spline, segPoly, 0x14, DP_OBJ_ARRAY, &T_F32x5, c_spline_segpoly, NULL),
};
TYPE(T_Spline, 0x18, HSD_Spline, F_Spline, NULL);

/* ---- joint tree -------------------------------------------------------------- */
static int c_joint_dobj(const void* p) { return !(((const HSD_Joint*)p)->flags & (JOBJ_PTCL | JOBJ_SPLINE)); }
static int c_joint_spline(const void* p) { return (((const HSD_Joint*)p)->flags & JOBJ_SPLINE) != 0; }
static int c_joint_ptcl(const void* p) { return (((const HSD_Joint*)p)->flags & JOBJ_PTCL) != 0; }
static const DatField F_Joint[] = {
    PT(HSD_Joint, class_name, 0x00, DP_STRING, NULL, NULL, NULL),
    SC(HSD_Joint, flags, 0x04, DK_U32, 1),
    PT(HSD_Joint, child, 0x08, DP_OBJ, &T_Joint, NULL, NULL),
    PT(HSD_Joint, next, 0x0C, DP_OBJ, &T_Joint, NULL, NULL),
    PT(HSD_Joint, u.dobjdesc, 0x10, DP_OBJ, &T_DObjDesc, NULL, c_joint_dobj),
    PT(HSD_Joint, u.spline, 0x10, DP_OBJ, &T_Spline, NULL, c_joint_spline),
    PT(HSD_Joint, u.ptcl, 0x10, DP_UNTYPED, NULL, NULL, c_joint_ptcl),
    SC(HSD_Joint, rotation, 0x14, DK_F32, 3),
    SC(HSD_Joint, scale, 0x20, DK_F32, 3),
    SC(HSD_Joint, position, 0x2C, DK_F32, 3),
    PT(HSD_Joint, mtx, 0x38, DP_OBJ, &T_Mtx, NULL, NULL),
    PT(HSD_Joint, robjdesc, 0x3C, DP_OBJ, &T_RObjDesc, NULL, NULL),
};
TYPE(T_Joint, 0x40, HSD_Joint, F_Joint, NULL);

static const DatField F_DObjDesc[] = {
    PT(HSD_DObjDesc, class_name, 0x00, DP_STRING, NULL, NULL, NULL),
    PT(HSD_DObjDesc, next, 0x04, DP_OBJ, &T_DObjDesc, NULL, NULL),
    PT(HSD_DObjDesc, mobjdesc, 0x08, DP_OBJ, &T_MObjDesc, NULL, NULL),
    PT(HSD_DObjDesc, pobjdesc, 0x0C, DP_OBJ, &T_PObjDesc, NULL, NULL),
};
TYPE(T_DObjDesc, 0x10, HSD_DObjDesc, F_DObjDesc, NULL);

/* ---- material ---------------------------------------------------------------- */
static const DatField F_MObjDesc[] = {
    PT(HSD_MObjDesc, class_name, 0x00, DP_STRING, NULL, NULL, NULL),
    SC(HSD_MObjDesc, rendermode, 0x04, DK_U32, 1),
    PT(HSD_MObjDesc, texdesc, 0x08, DP_OBJ, &T_TObjDesc, NULL, NULL),
    PT(HSD_MObjDesc, mat, 0x0C, DP_OBJ, &T_Material, NULL, NULL),
    PT(HSD_MObjDesc, renderdesc, 0x10, DP_UNTYPED, NULL, NULL, NULL),
    PT(HSD_MObjDesc, pedesc, 0x14, DP_OBJ, &T_PEDesc, NULL, NULL),
};
TYPE(T_MObjDesc, 0x18, HSD_MObjDesc, F_MObjDesc, NULL);

static const DatField F_Material[] = {
    SC(HSD_Material, ambient, 0x00, DK_U8, 4),
    SC(HSD_Material, diffuse, 0x04, DK_U8, 4),
    SC(HSD_Material, specular, 0x08, DK_U8, 4),
    SC(HSD_Material, alpha, 0x0C, DK_F32, 1),
    SC(HSD_Material, shininess, 0x10, DK_F32, 1),
};
TYPE(T_Material, 0x14, HSD_Material, F_Material, NULL);

static const DatField F_PEDesc[] = { SC(HSD_PEDesc, flags, 0x00, DK_U8, 12) };
TYPE(T_PEDesc, 0x0C, HSD_PEDesc, F_PEDesc, NULL);

static const DatField F_TObjDesc[] = {
    PT(HSD_TObjDesc, class_name, 0x00, DP_STRING, NULL, NULL, NULL),
    PT(HSD_TObjDesc, next, 0x04, DP_OBJ, &T_TObjDesc, NULL, NULL),
    SC(HSD_TObjDesc, id, 0x08, DK_U32, 1),
    SC(HSD_TObjDesc, src, 0x0C, DK_U32, 1),
    SC(HSD_TObjDesc, rotate, 0x10, DK_F32, 3),
    SC(HSD_TObjDesc, scale, 0x1C, DK_F32, 3),
    SC(HSD_TObjDesc, translate, 0x28, DK_F32, 3),
    SC(HSD_TObjDesc, wrap_s, 0x34, DK_U32, 1),
    SC(HSD_TObjDesc, wrap_t, 0x38, DK_U32, 1),
    SC(HSD_TObjDesc, repeat_s, 0x3C, DK_U8, 1),
    SC(HSD_TObjDesc, repeat_t, 0x3D, DK_U8, 1),
    SC(HSD_TObjDesc, blend_flags, 0x40, DK_U32, 1),
    SC(HSD_TObjDesc, blending, 0x44, DK_F32, 1),
    SC(HSD_TObjDesc, magFilt, 0x48, DK_U32, 1),
    PT(HSD_TObjDesc, imagedesc, 0x4C, DP_OBJ, &T_ImageDesc, NULL, NULL),
    PT(HSD_TObjDesc, tlutdesc, 0x50, DP_OBJ, &T_TlutDesc, NULL, NULL),
    PT(HSD_TObjDesc, lod, 0x54, DP_OBJ, &T_TexLODDesc, NULL, NULL),
    PT(HSD_TObjDesc, tev, 0x58, DP_OBJ, &T_TObjTevDesc, NULL, NULL),
};
TYPE(T_TObjDesc, 0x5C, HSD_TObjDesc, F_TObjDesc, NULL);

/* Texel bytes of an image: GXGetTexBufferSize without the SDK (tile sizes of each format). */
static int c_image_bytes(const void* p)
{
    const struct HSD_ImageDesc* d = (const struct HSD_ImageDesc*)p;
    int w = d->width, h = d->height, tw = 4, th = 4, bpt = 32, levels = 1, l, total = 0;
    switch (d->format) {
    case 0: case 8: case 14: tw = 8; th = 8; break;   /* I4, C4, CMPR */
    case 1: case 2: case 9: tw = 8; th = 4; break;    /* I8, IA4, C8 */
    case 6: bpt = 64; break;                          /* RGBA8 */
    default: break;                                   /* IA8, RGB565, RGB5A3, C14X2 */
    }
    if (d->mipmap) levels = (int)d->maxLOD + 1;
    for (l = 0; l < levels; l++) {
        total += ((w + tw - 1) / tw) * ((h + th - 1) / th) * bpt;
        w = w > 1 ? w >> 1 : 1;
        h = h > 1 ? h >> 1 : 1;
    }
    return total;
}
static const DatField F_ImageDesc[] = {
    PT(struct HSD_ImageDesc, image_ptr, 0x00, DP_BLOB, NULL, c_image_bytes, NULL),
    SC(struct HSD_ImageDesc, width, 0x04, DK_U16, 1),
    SC(struct HSD_ImageDesc, height, 0x06, DK_U16, 1),
    SC(struct HSD_ImageDesc, format, 0x08, DK_U32, 1),
    SC(struct HSD_ImageDesc, mipmap, 0x0C, DK_U32, 1),
    SC(struct HSD_ImageDesc, minLOD, 0x10, DK_F32, 1),
    SC(struct HSD_ImageDesc, maxLOD, 0x14, DK_F32, 1),
};
TYPE(T_ImageDesc, 0x18, struct HSD_ImageDesc, F_ImageDesc, NULL);

static int c_tlut_bytes(const void* p) { return ((const HSD_TlutDesc*)p)->n_entries * 2; }
static const DatField F_TlutDesc[] = {
    PT(HSD_TlutDesc, lut, 0x00, DP_BLOB, NULL, c_tlut_bytes, NULL),
    SC(HSD_TlutDesc, fmt, 0x04, DK_U32, 1),
    SC(HSD_TlutDesc, tlut_name, 0x08, DK_U32, 1),
    SC(HSD_TlutDesc, n_entries, 0x0C, DK_U16, 1),
};
TYPE(T_TlutDesc, 0x10, HSD_TlutDesc, F_TlutDesc, NULL);

static const DatField F_TexLODDesc[] = {
    SC(HSD_TexLODDesc, minFilt, 0x00, DK_U32, 1),
    SC(HSD_TexLODDesc, LODBias, 0x04, DK_F32, 1),
    SC(HSD_TexLODDesc, bias_clamp, 0x08, DK_U8, 1),
    SC(HSD_TexLODDesc, edgeLODEnable, 0x09, DK_U8, 1),
    SC(HSD_TexLODDesc, max_anisotropy, 0x0C, DK_U32, 1),
};
TYPE(T_TexLODDesc, 0x10, HSD_TexLODDesc, F_TexLODDesc, NULL);

static const DatField F_TObjTevDesc[] = {
    SC(HSD_TObjTevDesc, color_op, 0x00, DK_U8, 16),
    SC(HSD_TObjTevDesc, konst, 0x10, DK_U8, 4),
    SC(HSD_TObjTevDesc, tev0, 0x14, DK_U8, 4),
    SC(HSD_TObjTevDesc, tev1, 0x18, DK_U8, 4),
    SC(HSD_TObjTevDesc, active, 0x1C, DK_U32, 1),
};
TYPE(T_TObjTevDesc, 0x20, HSD_TObjTevDesc, F_TObjTevDesc, NULL);

/* ---- geometry ---------------------------------------------------------------- */
static int c_pobj_display(const void* p) { return ((const HSD_PObjDesc*)p)->n_display << 5; }
static int c_pobj_skin(const void* p) { return (((const HSD_PObjDesc*)p)->flags & 0x3000) == POBJ_SKIN; }
static int c_pobj_shape(const void* p) { return (((const HSD_PObjDesc*)p)->flags & 0x3000) == POBJ_SHAPEANIM; }
static int c_pobj_env(const void* p) { return (((const HSD_PObjDesc*)p)->flags & 0x3000) == POBJ_ENVELOPE; }
static const DatField F_PObjDesc[] = {
    PT(HSD_PObjDesc, class_name, 0x00, DP_STRING, NULL, NULL, NULL),
    PT(HSD_PObjDesc, next, 0x04, DP_OBJ, &T_PObjDesc, NULL, NULL),
    PT(HSD_PObjDesc, verts, 0x08, DP_OBJ_ARRAY, &T_VtxDesc, NULL, NULL),
    SC(HSD_PObjDesc, flags, 0x0C, DK_U16, 1),
    SC(HSD_PObjDesc, n_display, 0x0E, DK_U16, 1),
    PT(HSD_PObjDesc, display, 0x10, DP_BLOB, NULL, c_pobj_display, NULL),
    PT(HSD_PObjDesc, u.joint, 0x14, DP_OBJ, &T_Joint, NULL, c_pobj_skin),
    PT(HSD_PObjDesc, u.shape_set, 0x14, DP_OBJ, &T_ShapeSetDesc, NULL, c_pobj_shape),
    PT(HSD_PObjDesc, u.envelope_p, 0x14, DP_PTR_ARRAY_OF_ARRAYS, &T_EnvelopeDesc, NULL, c_pobj_env),
};
TYPE(T_PObjDesc, 0x18, HSD_PObjDesc, F_PObjDesc, NULL);

ISEND_WORD0(is_end_vtx, 0xFF)   /* GX_VA_NULL */
static const DatField F_VtxDesc[] = {
    SC(HSD_VtxDescList, attr, 0x00, DK_U32, 1),
    SC(HSD_VtxDescList, attr_type, 0x04, DK_U32, 1),
    SC(HSD_VtxDescList, comp_cnt, 0x08, DK_U32, 1),
    SC(HSD_VtxDescList, comp_type, 0x0C, DK_U32, 1),
    SC(HSD_VtxDescList, frac, 0x10, DK_U8, 1),
    SC(HSD_VtxDescList, stride, 0x12, DK_U16, 1),
    PT(HSD_VtxDescList, vertex, 0x14, DP_BLOB, NULL, NULL, NULL),   /* extent unknown: see report */
};
TYPE(T_VtxDesc, 0x18, HSD_VtxDescList, F_VtxDesc, is_end_vtx);

ISEND_WORD0(is_end_null, 0)
#define ISEND_WORD1(name) static int name(const uint8_t* e) { return ((uint32_t)e[4] << 24 | (uint32_t)e[5] << 16 | (uint32_t)e[6] << 8 | e[7]) == 0; }
static const DatField F_EnvelopeDesc[] = {
    PT(HSD_EnvelopeDesc, joint, 0x00, DP_OBJ, &T_Joint, NULL, NULL),
    SC(HSD_EnvelopeDesc, weight, 0x04, DK_F32, 1),
};
TYPE(T_EnvelopeDesc, 0x08, HSD_EnvelopeDesc, F_EnvelopeDesc, is_end_null);

static int c_shape_n(const void* p) { return ((const HSD_ShapeSetDesc*)p)->nb_shape; }
static const DatField F_ShapeSetDesc[] = {
    SC(HSD_ShapeSetDesc, flags, 0x00, DK_U16, 1),
    SC(HSD_ShapeSetDesc, nb_shape, 0x02, DK_U16, 1),
    SC(HSD_ShapeSetDesc, nb_vertex_index, 0x04, DK_S32, 1),
    PT(HSD_ShapeSetDesc, vertex_desc, 0x08, DP_OBJ_ARRAY, &T_VtxDesc, NULL, NULL),
    PT(HSD_ShapeSetDesc, vertex_idx_list, 0x0C, DP_PTR_ARRAY, NULL, c_shape_n, NULL),
    SC(HSD_ShapeSetDesc, nb_normal_index, 0x10, DK_S32, 1),
    PT(HSD_ShapeSetDesc, normal_desc, 0x14, DP_OBJ_ARRAY, &T_VtxDesc, NULL, NULL),
    PT(HSD_ShapeSetDesc, normal_idx_list, 0x18, DP_PTR_ARRAY, NULL, c_shape_n, NULL),
};
TYPE(T_ShapeSetDesc, 0x1C, HSD_ShapeSetDesc, F_ShapeSetDesc, NULL);

/* ---- animation --------------------------------------------------------------- */
static const DatField F_AnimJoint[] = {
    PT(HSD_AnimJoint, child, 0x00, DP_OBJ, &T_AnimJoint, NULL, NULL),
    PT(HSD_AnimJoint, next, 0x04, DP_OBJ, &T_AnimJoint, NULL, NULL),
    PT(HSD_AnimJoint, aobjdesc, 0x08, DP_OBJ, &T_AObjDesc, NULL, NULL),
    PT(HSD_AnimJoint, robj_anim, 0x0C, DP_OBJ, &T_RObjAnimJoint, NULL, NULL),
    SC(HSD_AnimJoint, flags, 0x10, DK_U32, 1),
};
TYPE(T_AnimJoint, 0x14, HSD_AnimJoint, F_AnimJoint, NULL);

static const DatField F_AObjDesc[] = {
    SC(HSD_AObjDesc, flags, 0x00, DK_U32, 1),
    SC(HSD_AObjDesc, end_frame, 0x04, DK_F32, 1),
    PT(HSD_AObjDesc, fobjdesc, 0x08, DP_OBJ, &T_FObjDesc, NULL, NULL),
    PT(HSD_AObjDesc, obj_id, 0x0C, DP_ID, NULL, NULL, NULL),
};
TYPE(T_AObjDesc, 0x10, HSD_AObjDesc, F_AObjDesc, NULL);

static int c_fobj_len(const void* p) { return (int)((const HSD_FObjDesc*)p)->length; }
static const DatField F_FObjDesc[] = {
    PT(HSD_FObjDesc, next, 0x00, DP_OBJ, &T_FObjDesc, NULL, NULL),
    SC(HSD_FObjDesc, length, 0x04, DK_U32, 1),
    SC(HSD_FObjDesc, startframe, 0x08, DK_F32, 1),
    SC(HSD_FObjDesc, type, 0x0C, DK_U8, 4),   /* type, frac_value, frac_slope, dummy0 */
    PT(HSD_FObjDesc, ad, 0x10, DP_BLOB, NULL, c_fobj_len, NULL),   /* byte-order-independent stream (explicit byte shifts in fobj.c) */
};
TYPE(T_FObjDesc, 0x14, HSD_FObjDesc, F_FObjDesc, NULL);

static const DatField F_RObjAnimJoint[] = {
    PT(HSD_RObjAnimJoint, next, 0x00, DP_OBJ, &T_RObjAnimJoint, NULL, NULL),
    PT(HSD_RObjAnimJoint, aobjdesc, 0x04, DP_OBJ, &T_AObjDesc, NULL, NULL),
};
TYPE(T_RObjAnimJoint, 0x08, HSD_RObjAnimJoint, F_RObjAnimJoint, NULL);

static const DatField F_MatAnimJoint[] = {
    PT(HSD_MatAnimJoint, child, 0x00, DP_OBJ, &T_MatAnimJoint, NULL, NULL),
    PT(HSD_MatAnimJoint, next, 0x04, DP_OBJ, &T_MatAnimJoint, NULL, NULL),
    PT(HSD_MatAnimJoint, matanim, 0x08, DP_OBJ, &T_MatAnim, NULL, NULL),
};
TYPE(T_MatAnimJoint, 0x0C, HSD_MatAnimJoint, F_MatAnimJoint, NULL);

static const DatField F_MatAnim[] = {
    PT(HSD_MatAnim, next, 0x00, DP_OBJ, &T_MatAnim, NULL, NULL),
    PT(HSD_MatAnim, aobjdesc, 0x04, DP_OBJ, &T_AObjDesc, NULL, NULL),
    PT(HSD_MatAnim, texanim, 0x08, DP_OBJ, &T_TexAnim, NULL, NULL),
    PT(HSD_MatAnim, renderanim, 0x0C, DP_OBJ, &T_RenderAnim, NULL, NULL),
};
TYPE(T_MatAnim, 0x10, HSD_MatAnim, F_MatAnim, NULL);

static int c_texanim_images(const void* p) { return ((const HSD_TexAnim*)p)->n_imagetbl; }
static int c_texanim_tluts(const void* p) { return ((const HSD_TexAnim*)p)->n_tluttbl; }
static const DatField F_TexAnim[] = {
    PT(HSD_TexAnim, next, 0x00, DP_OBJ, &T_TexAnim, NULL, NULL),
    SC(HSD_TexAnim, id, 0x04, DK_U32, 1),
    PT(HSD_TexAnim, aobjdesc, 0x08, DP_OBJ, &T_AObjDesc, NULL, NULL),
    PT(HSD_TexAnim, imagetbl, 0x0C, DP_PTR_ARRAY, &T_ImageDesc, c_texanim_images, NULL),
    PT(HSD_TexAnim, tluttbl, 0x10, DP_PTR_ARRAY, &T_TlutDesc, c_texanim_tluts, NULL),
    SC(HSD_TexAnim, n_imagetbl, 0x14, DK_U16, 1),
    SC(HSD_TexAnim, n_tluttbl, 0x16, DK_U16, 1),
};
TYPE(T_TexAnim, 0x18, HSD_TexAnim, F_TexAnim, NULL);

/* HSD_ChanAnim and HSD_TevRegAnim have the same layout */
static const DatField F_ChanAnim[] = {
    PT(HSD_ChanAnim, next, 0x00, DP_OBJ, &T_ChanAnim, NULL, NULL),
    PT(HSD_ChanAnim, aobjdesc, 0x04, DP_OBJ, &T_AObjDesc, NULL, NULL),
};
TYPE(T_ChanAnim, 0x08, HSD_ChanAnim, F_ChanAnim, NULL);

static const DatField F_RenderAnim[] = {
    PT(HSD_RenderAnim, chananim, 0x00, DP_OBJ, &T_ChanAnim, NULL, NULL),
    PT(HSD_RenderAnim, reganim, 0x04, DP_OBJ, &T_ChanAnim, NULL, NULL),
};
TYPE(T_RenderAnim, 0x08, HSD_RenderAnim, F_RenderAnim, NULL);

static const DatField F_ShapeAnimJoint[] = {
    PT(HSD_ShapeAnimJoint, child, 0x00, DP_OBJ, &T_ShapeAnimJoint, NULL, NULL),
    PT(HSD_ShapeAnimJoint, next, 0x04, DP_OBJ, &T_ShapeAnimJoint, NULL, NULL),
    PT(HSD_ShapeAnimJoint, shapeanimdobj, 0x08, DP_OBJ, &T_ShapeAnimDObj, NULL, NULL),
};
TYPE(T_ShapeAnimJoint, 0x0C, HSD_ShapeAnimJoint, F_ShapeAnimJoint, NULL);

static const DatField F_ShapeAnimDObj[] = {
    PT(HSD_ShapeAnimDObj, next, 0x00, DP_OBJ, &T_ShapeAnimDObj, NULL, NULL),
    PT(HSD_ShapeAnimDObj, shapeanim, 0x04, DP_OBJ, &T_ShapeAnim, NULL, NULL),
};
TYPE(T_ShapeAnimDObj, 0x08, HSD_ShapeAnimDObj, F_ShapeAnimDObj, NULL);

static const DatField F_ShapeAnim[] = {
    PT(HSD_ShapeAnim, next, 0x00, DP_OBJ, &T_ShapeAnim, NULL, NULL),
    PT(HSD_ShapeAnim, aobjdesc, 0x04, DP_OBJ, &T_AObjDesc, NULL, NULL),
};
TYPE(T_ShapeAnim, 0x08, HSD_ShapeAnim, F_ShapeAnim, NULL);

/* ---- reference objects (constraints) ----------------------------------------- */
#define RTYPE(p) (((const HSD_RObjDesc*)(p))->flags & ROBJ_TYPE_MASK)
static int c_robj_exp(const void* p) { return RTYPE(p) == REFTYPE_EXP; }
static int c_robj_bc(const void* p) { return RTYPE(p) == REFTYPE_BYTECODE; }
static int c_robj_ik(const void* p) { return RTYPE(p) == REFTYPE_IKHINT; }
static int c_robj_joint(const void* p) { return RTYPE(p) == REFTYPE_JOBJ; }
static int c_robj_limit(const void* p) { return RTYPE(p) == REFTYPE_LIMIT; }
static const DatField F_RObjDesc[] = {
    PT(HSD_RObjDesc, next, 0x00, DP_OBJ, &T_RObjDesc, NULL, NULL),
    SC(HSD_RObjDesc, flags, 0x04, DK_U32, 1),
    PT(HSD_RObjDesc, u.exp, 0x08, DP_OBJ, &T_ExpDesc, NULL, c_robj_exp),
    PT(HSD_RObjDesc, u.bcexp, 0x08, DP_OBJ, &T_ByteCodeExpDesc, NULL, c_robj_bc),
    PT(HSD_RObjDesc, u.ik_hint, 0x08, DP_OBJ, &T_IKHintDesc, NULL, c_robj_ik),
    PT(HSD_RObjDesc, u.joint, 0x08, DP_ID, NULL, NULL, c_robj_joint),
    SCC(HSD_RObjDesc, u.limit, 0x08, DK_F32, 1, c_robj_limit),
};
TYPE(T_RObjDesc, 0x0C, HSD_RObjDesc, F_RObjDesc, NULL);

/* Constraint inputs: array of {flags, joint} until joint == NULL. The joint is an ID key (HSD_IDGetData). */
ISEND_WORD1(is_end_rvalue)
static const DatField F_RvalueList[] = {
    SC(HSD_RvalueList, flags, 0x00, DK_U32, 1),
    PT(HSD_RvalueList, joint, 0x04, DP_ID, NULL, NULL, NULL),
};
TYPE(T_RvalueList, 0x08, HSD_RvalueList, F_RvalueList, is_end_rvalue);

static const DatField F_ExpDesc[] = {
    PT(HSD_ExpDesc, func, 0x00, DP_UNTYPED, NULL, NULL, NULL),   /* host function pointer: not stored in the archive */
    PT(HSD_ExpDesc, rvalue, 0x04, DP_OBJ_ARRAY, &T_RvalueList, NULL, NULL),
};
TYPE(T_ExpDesc, 0x08, HSD_ExpDesc, F_ExpDesc, NULL);

static const DatField F_ByteCodeExpDesc[] = {
    PT(HSD_ByteCodeExpDesc, bytecode, 0x00, DP_BLOB, NULL, NULL, NULL),   /* byte stream (operands built with shifts in bytecode.c) */
    PT(HSD_ByteCodeExpDesc, rvalue, 0x04, DP_OBJ_ARRAY, &T_RvalueList, NULL, NULL),
};
TYPE(T_ByteCodeExpDesc, 0x08, HSD_ByteCodeExpDesc, F_ByteCodeExpDesc, NULL);

static const DatField F_IKHintDesc[] = { SC(HSD_IKHintDesc, bone_length, 0x00, DK_F32, 2) };
TYPE(T_IKHintDesc, 0x08, HSD_IKHintDesc, F_IKHintDesc, NULL);

/* ---- camera ------------------------------------------------------------------ */
#define CTYPE(p) (((const HSD_CObjDesc*)(p))->common.projection_type)
static int c_cam_frustum(const void* p) { return CTYPE(p) == PROJ_FRUSTUM || CTYPE(p) == PROJ_ORTHO; }
static int c_cam_persp(const void* p) { return CTYPE(p) == PROJ_PERSPECTIVE; }
static const DatField F_CObjDesc[] = {
    PT(HSD_CObjDesc, common.class_name, 0x00, DP_STRING, NULL, NULL, NULL),
    SC(HSD_CObjDesc, common.flags, 0x04, DK_U16, 1),
    SC(HSD_CObjDesc, common.projection_type, 0x06, DK_U16, 1),
    SC(HSD_CObjDesc, common.viewport, 0x08, DK_S16, 4),
    SC(HSD_CObjDesc, common.scissor, 0x10, DK_U16, 4),
    PT(HSD_CObjDesc, common.eyepos, 0x18, DP_OBJ, &T_WObjDesc, NULL, NULL),
    PT(HSD_CObjDesc, common.interest, 0x1C, DP_OBJ, &T_WObjDesc, NULL, NULL),
    SC(HSD_CObjDesc, common.roll, 0x20, DK_F32, 1),
    PT(HSD_CObjDesc, common.up_vector, 0x24, DP_OBJ, &T_Vec3, NULL, NULL),
    SC(HSD_CObjDesc, common.nnear, 0x28, DK_F32, 1),
    SC(HSD_CObjDesc, common.ffar, 0x2C, DK_F32, 1),
    SCC(HSD_CObjDesc, frustum.top, 0x30, DK_F32, 4, c_cam_frustum),   /* top, bottom, left, right */
    SCC(HSD_CObjDesc, perspective.fov, 0x30, DK_F32, 2, c_cam_persp), /* fov, aspect */
};
TYPE(T_CObjDesc, 0x40, HSD_CObjDesc, F_CObjDesc, NULL);

static const DatField F_WObjDesc[] = {
    PT(HSD_WObjDesc, class_name, 0x00, DP_STRING, NULL, NULL, NULL),
    SC(HSD_WObjDesc, pos, 0x04, DK_F32, 3),
    PT(HSD_WObjDesc, robjdesc, 0x10, DP_OBJ, &T_RObjDesc, NULL, NULL),
};
TYPE(T_WObjDesc, 0x14, HSD_WObjDesc, F_WObjDesc, NULL);

static const DatField F_CameraAnim[] = {
    PT(HSD_CameraAnim, aobjdesc, 0x00, DP_OBJ, &T_AObjDesc, NULL, NULL),
    PT(HSD_CameraAnim, eye_anim, 0x04, DP_OBJ, &T_WObjAnim, NULL, NULL),
    PT(HSD_CameraAnim, interest_anim, 0x08, DP_OBJ, &T_WObjAnim, NULL, NULL),
};
TYPE(T_CameraAnim, 0x0C, HSD_CameraAnim, F_CameraAnim, NULL);

static const DatField F_WObjAnim[] = {
    PT(HSD_WObjAnim, aobjdesc, 0x00, DP_OBJ, &T_AObjDesc, NULL, NULL),
    PT(HSD_WObjAnim, robjanim, 0x04, DP_OBJ, &T_RObjAnimJoint, NULL, NULL),
};
TYPE(T_WObjAnim, 0x08, HSD_WObjAnim, F_WObjAnim, NULL);

/* ---- the game's scene_data --------------------------------------------------- */
static const DatField F_ModelSetDesc[] = {
    PT(ModelSetDesc, joint, 0x00, DP_OBJ, &T_Joint, NULL, NULL),
    PT(ModelSetDesc, anim, 0x04, DP_PTR_ARRAY, &T_AnimJoint, NULL, NULL),
    PT(ModelSetDesc, matanim, 0x08, DP_PTR_ARRAY, &T_MatAnimJoint, NULL, NULL),
    PT(ModelSetDesc, shapeanim, 0x0C, DP_PTR_ARRAY, &T_ShapeAnimJoint, NULL, NULL),
};
TYPE(T_ModelSetDesc, 0x10, ModelSetDesc, F_ModelSetDesc, NULL);

static const DatField F_SceneCamera[] = {
    PT(SceneCamera, cobj, 0x00, DP_OBJ, &T_CObjDesc, NULL, NULL),
    PT(SceneCamera, anim, 0x04, DP_PTR_ARRAY, &T_CameraAnim, NULL, NULL),
};
TYPE(T_SceneCamera, 0x08, SceneCamera, F_SceneCamera, NULL);

static const DatField F_SceneData[] = {
    PT(SceneData, models, 0x00, DP_PTR_ARRAY, &T_ModelSetDesc, NULL, NULL),
    PT(SceneData, camera, 0x04, DP_OBJ, &T_SceneCamera, NULL, NULL),
};
TYPE(T_SceneData, 0x08, SceneData, F_SceneData, NULL);

const DatType* const dat_hsd_all_types[] = {
    &T_Joint, &T_DObjDesc, &T_MObjDesc, &T_Material, &T_PEDesc, &T_TObjDesc, &T_ImageDesc, &T_TlutDesc,
    &T_TexLODDesc, &T_TObjTevDesc, &T_PObjDesc, &T_VtxDesc, &T_EnvelopeDesc, &T_ShapeSetDesc, &T_AnimJoint, &T_AObjDesc,
    &T_FObjDesc, &T_RObjAnimJoint, &T_MatAnimJoint, &T_MatAnim, &T_TexAnim, &T_RenderAnim, &T_ChanAnim, &T_ShapeAnimJoint,
    &T_ShapeAnimDObj, &T_ShapeAnim, &T_RObjDesc, &T_IKHintDesc, &T_CObjDesc, &T_WObjDesc, &T_CameraAnim, &T_WObjAnim,
    &T_Mtx, &T_Vec3, &T_ModelSetDesc, &T_SceneCamera, &T_SceneData, &T_RvalueList, &T_ExpDesc, &T_ByteCodeExpDesc, &T_Spline, &T_F32, &T_F32x5,
};
const int dat_hsd_all_types_count = (int)(sizeof(dat_hsd_all_types) / sizeof(dat_hsd_all_types[0]));
