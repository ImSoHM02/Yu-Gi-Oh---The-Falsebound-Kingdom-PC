/*
 * Model viewer and extractor, private: the neutral form of a model (skeleton, meshes, materials, textures) built by walking
 * the converted HSD descriptors of an archive. The glTF exporter and the info panel read it; nothing here needs a window.
 */
#ifndef MV_SCENE_H
#define MV_SCENE_H

#include "mv_core.h"

#include <game/model.h>
#include <sysdolphin/baselib/dobj.h>
#include <sysdolphin/baselib/jobj.h>
#include <sysdolphin/baselib/mobj.h>
#include <sysdolphin/baselib/pobj.h>
#include <sysdolphin/baselib/tobj.h>

#include "dat_convert.h"

typedef struct MvNode {
    const HSD_Joint* joint;
    int parent;       /* node index or -1 */
    int model_set;    /* index of the ModelSetDesc the node belongs to */
    float t[3], q[4], s[3]; /* rest pose, glTF order (q = x y z w) */
    uint32_t flags;   /* HSD_Joint.flags */
    int has_ibm;
    float ibm[12];    /* HSD_Joint.mtx (3x4 row-major): the inverse bind matrix of envelope models */
    float world[16];  /* rest-pose world matrix, column-major 4x4 */
    float ibm4[16];   /* the inverse bind matrix glTF gets (column-major 4x4): the file's, or inverse(world) for joints without one */
    int hidden;       /* JOBJ_HIDDEN in the file */
    int instance;     /* JOBJ_INSTANCE: its child pointer is another tree; the exporter gives it a copy of that tree as its only child */
    int dup;          /* the node belongs to such a copy */
    int dup_root;     /* ... and is the copy's root (it takes the instance's place: identity local transform) */
} MvNode;

typedef struct MvTexture {
    const HSD_ImageDesc* img;
    const HSD_TlutDesc* tlut; /* palette (C4/C8/C14X2), may be NULL */
    int w, h, fmt;
    int has_alpha;            /* the format can carry alpha (IA4, IA8, RGB5A3, RGBA8, CMPR) */
} MvTexture;

#define MV_MAX_LAYERS 4

typedef struct MvMaterial {
    float base[4];            /* base colour factor (diffuse x alpha) */
    int tex;                  /* texture of the first UV layer, -1 */
    int wrap_s, wrap_t;       /* GXTexWrapMode */
    uint32_t rendermode;      /* HSD_MObj rendermode */
    int blend;                /* RENDER_XLU */
    int texedge;              /* the joint says TEXEDGE (alpha cut-out) */
    int double_sided;
    int vertex_color;         /* the material takes the vertex colour */
    int n_layers;
    struct { int tex; int coord; int colormap; int lightmap; float scale[3]; float trans[3]; } layer[MV_MAX_LAYERS];
    const HSD_MObjDesc* mobj;
} MvMaterial;

typedef struct MvPrim {
    int node;                 /* the node the mesh hangs off (rigid) or the skin's owner */
    int skinned;              /* envelope weights: JOINTS_0 / WEIGHTS_0 are valid */
    int material;
    int dobj_index, pobj_index;
    uint32_t nv, ni;
    float* pos;               /* nv * 3 */
    float* nrm;               /* nv * 3 or NULL */
    float* uv;                /* nv * 2 or NULL (TEX0) */
    uint8_t* col;             /* nv * 4 or NULL */
    uint16_t* joints;         /* nv * 4 (node indices) */
    float* weights;           /* nv * 4 */
    uint32_t* idx;            /* ni triangle-list indices */
    int bad_vertices;         /* indices past the array extent (clamped) */
} MvPrim;

typedef struct MvScene {
    MvNode* nodes;
    int n_nodes;
    MvPrim* prims;
    int n_prims;
    MvMaterial* mats;
    int n_mats;
    MvTexture* texs;
    int n_texs;
    /* statistics */
    int n_dobjs, n_pobjs, n_mobjs, n_tobjs, n_envelope_pobjs, n_shape_pobjs, n_hidden_pobjs, n_unsupported;
    int dropped_weights, right_matrix_prims;
    int n_rest_differs;       /* nodes whose HSD rest matrix is not the plain translation/rotation/scale of the descriptor (IK, classical scale) */
    float bmin[3], bmax[3];
    int n_sets;
    int* set_first_node;      /* per model set: the first node index (the sets' trees are consecutive) */
} MvScene;

/* `runtime_first`: the first joint of the game's own runtime tree built from the same descriptors (HSD_JObjLoadJoint), or NULL. With it the
 * rest pose of every node is decomposed from HSD's matrices (IK and classical scaling included). */
MvScene* mv_scene_build(const SceneData* sd, const HSD_JObj* runtime_first);
void mv_scene_free(MvScene* sc);

/* Decomposes the current pose of a runtime joint tree (HSD matrices, after HSD_JObjAnimAll) into per-node translation, rotation and
 * scale (trs_out: n_nodes * 10) and rest/world matrices (world_out: n_nodes * 16, column-major). The tree must be the one built from
 * the scene's descriptors; instance copies are followed as the scene builder numbered them. */
void mv_scene_pose(const MvScene* sc, const HSD_JObj* first, float* trs_out, float* world_out);

/* Decodes texture `i` of the scene (mip level 0). */
int mv_scene_texture(const MvScene* sc, int i, MvImage* out);

#endif
