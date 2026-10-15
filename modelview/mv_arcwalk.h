/*
 * Model import: the model structures of an HSD archive walked on the raw graph (mv_hsdarc.h) with the offsets of the decomp's
 * descriptor types (src/sysdolphin/baselib, include/game/model.h). The joint and material numbering is the same as the viewer's
 * scene (mv_scene.c), which is what the glTF exporter names nodes ("joint_N") and materials ("mat_N") after.
 */
#ifndef MV_ARCWALK_H
#define MV_ARCWALK_H

#include <stdio.h>

#include "mv_hsdarc.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AwRef {
    int b;       /* block, -1 = NULL */
    uint32_t o;  /* offset inside it */
} AwRef;

/* descriptor offsets (big-endian archive layout) */
enum {
    SD_MODELS = 0x0,
    MS_JOINT = 0x0, MS_ANIM = 0x4, MS_MATANIM = 0x8, MS_SHAPEANIM = 0xC,
    JD_FLAGS = 0x4, JD_CHILD = 0x8, JD_NEXT = 0xC, JD_DOBJ = 0x10, JD_MTX = 0x38, JD_SIZE = 0x40,
    DD_NEXT = 0x4, DD_MOBJ = 0x8, DD_POBJ = 0xC, DD_SIZE = 0x10,
    PD_NEXT = 0x4, PD_VERTS = 0x8, PD_FLAGS = 0xC, PD_NDISPLAY = 0xE, PD_DISPLAY = 0x10, PD_U = 0x14, PD_SIZE = 0x18,
    VD_ATTR = 0x0, VD_ATTRTYPE = 0x4, VD_COMPCNT = 0x8, VD_COMPTYPE = 0xC, VD_FRAC = 0x10, VD_STRIDE = 0x12, VD_VERTEX = 0x14, VD_SIZE = 0x18,
    MD_RENDERMODE = 0x4, MD_TEXDESC = 0x8, MD_MAT = 0xC, MD_SIZE = 0x18,
    MAT_DIFFUSE = 0x4, MAT_ALPHA = 0xC,
    TD_NEXT = 0x4, TD_ID = 0x8, TD_SRC = 0xC, TD_BLEND = 0x40, TD_IMAGE = 0x4C, TD_TLUT = 0x50, TD_SIZE = 0x5C,
    ID_IMAGE = 0x0, ID_W = 0x4, ID_H = 0x6, ID_FMT = 0x8, ID_MIPMAP = 0xC, ID_MINLOD = 0x10, ID_MAXLOD = 0x14, ID_SIZE = 0x18,
    TL_LUT = 0x0, TL_N = 0xC,
    MAJ_CHILD = 0x0, MAJ_NEXT = 0x4, MAJ_ANIM = 0x8,
};

typedef struct AwNode {
    AwRef joint;
    int parent, set;
    uint32_t flags;
    int dup, hidden, instance;
} AwNode;

typedef struct AwMat {
    AwRef mobj;
    int texedge, cull_back;
} AwMat;

typedef struct AwModel {
    HaArc* a;
    AwRef scene;
    AwRef sets[16];
    int n_sets;
    AwNode* nodes;
    int n_nodes, cap_nodes;
    AwMat* mats;
    int n_mats, cap_mats;
} AwModel;

AwRef aw_ptr(const HaArc* a, AwRef at);                   /* the pointer stored at `at` (b = -1 when NULL) */
uint32_t aw_u32(const HaArc* a, AwRef at);
int aw_null(AwRef r);
AwRef aw_add(AwRef r, uint32_t off);

/* Walks scene_data: model sets, joints (the viewer's numbering, instance copies included), materials (the exporter's numbering);
 * glues every display list and texel block so they never split. 0 on failure. */
int aw_walk(HaArc* a, AwModel* m, char* err, int err_size);
void aw_free(AwModel* m);
/* Prints the joints, DObjs, PObjs (flags, display list, vertex descriptors, envelopes) of a walked model. */
void aw_dump(const AwModel* m, FILE* f);

/* GX texture buffer size (GXGetTexBufferSize), levels = mip levels. */
uint32_t aw_tex_size(int w, int h, int fmt, int levels);

#ifdef __cplusplus
}
#endif

#endif
