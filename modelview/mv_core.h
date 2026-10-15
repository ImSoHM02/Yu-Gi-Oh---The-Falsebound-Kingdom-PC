/*
 * Model viewer and extractor: the C side (catalogue of the disc's archives, loading a model archive through the port's
 * converter, the game's own HSD library for drawing it, the neutral mesh form used by the glTF exporter, texture
 * decoding and PNG output). The window and the Dear ImGui panel are in mv_main.cpp. See port/docs/modelview.md.
 */
#ifndef MV_CORE_H
#define MV_CORE_H

#include <stddef.h>
#include <stdint.h>

#include "mv_disc.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- catalogue ------------------------------------------------------------------------------------------------------ */

typedef enum MvKind {
    MV_KIND_MODEL, /* an HSD model archive (scene_data) */
    MV_KIND_TPL,   /* a Nintendo TPL texture file (one or more images) */
} MvKind;

typedef struct MvEntry {
    int kind;       /* MvKind */
    int group;      /* index into MvCatalog.group_name */
    int id;         /* monster id, member index... (what the group says it is) */
    char label[96]; /* what the list shows */
    char path[40];  /* file on the disc, "Model/MONSTER.MRG" */
    uint32_t offset; /* the member inside it */
    uint32_t size;   /* bytes of the member (a monster record: the 0x80000 slot; the archive's own size is in its first word) */
} MvEntry;

#define MV_MAX_GROUPS 16

typedef struct MvCatalog {
    MvEntry* e;
    int n;
    const char* group_name[MV_MAX_GROUPS];
    int n_groups;
} MvCatalog;

/* Builds the list of everything the viewer can open: monsters by id (named from the text bank), the event scenes, the
 * arena and stage scenery archives, and the TPL texture files. Returns NULL on failure. */
MvCatalog* mv_catalog_build(MvDisc* disc);
void mv_catalog_free(MvCatalog* c);

/* ---- a loaded model archive ----------------------------------------------------------------------------------------- */

typedef struct MvModel MvModel;

/* Reads a model entry, converts it to host layout (the same converter the port uses at load) and keeps it. The returned
 * model owns the archive's bytes and the converted structs. NULL and a message in `err` on failure. */
MvModel* mv_model_load(MvDisc* disc, const MvEntry* entry, char* err, int err_size);
/* The same from an archive image in memory (an imported model, a written test archive). The bytes are copied. */
MvModel* mv_model_load_bytes(const MvEntry* entry, const uint8_t* bytes, size_t n, char* err, int err_size);
/* From now on, mv_model_load of the entry at (path, offset) uses these bytes instead of the disc's (copied); NULL removes it. */
void mv_model_set_override(const char* path, uint32_t offset, const uint8_t* data, size_t size);
/* The archive bytes a model was loaded from (big-endian, the header's file size). */
const uint8_t* mv_model_raw(const MvModel* m, size_t* size);
void mv_model_free(MvModel* m);
const MvEntry* mv_model_entry(const MvModel* m);

/* The animation sets the archive carries (up to 9 are addressed by the game): frames per set (0 = the set does not exist). */
#define MV_MAX_SETS 9
void mv_model_anim_lengths(const MvModel* m, int lens[MV_MAX_SETS]);
/* Counts for the info panel. */
typedef struct MvModelInfo {
    int n_sets;      /* ModelSetDesc entries */
    int joints, dobjs, pobjs, mobjs, tobjs;
    int envelope_pobjs, shape_pobjs;
    int textures;    /* distinct images */
    int has_camera, n_lights, has_fog;
    uint32_t raw_size;
    float bmin[3], bmax[3]; /* bounds of the rest-pose geometry (model space) */
} MvModelInfo;
const MvModelInfo* mv_model_info(const MvModel* m);

/* ---- drawing with the game's HSD library (needs Aurora, window open) ---------------------------------------------------- */

typedef struct MvView {
    float yaw, pitch, dist;   /* orbit camera around `target`, radians and model units */
    float target[3];
    float fov_deg;
    int vp_x, vp_y, vp_w, vp_h; /* viewport in framebuffer pixels */
    float bg[3];              /* clear colour 0..1 */
    int wireframe;
    int lighting;             /* 1 = lit, 0 = flat (no lights: the material colour and textures only) */
    float light_yaw, light_pitch, light_ambient, light_diffuse;
    int light_follows_camera;
    int show_xlu;             /* draw the translucent pass */
    int grid;                 /* draw a ground grid */
} MvView;

/* Initialises HSD (allocators, GX state) once Aurora is up. Returns 0 on failure. */
int mv_gfx_init(void);
/* Builds the joint tree of the model (a root with the joint tree of every model set as a child, as the game's loader does). */
int mv_model_build(MvModel* m);
/* Poses the model: animation set `set` (-1 = none, the rest pose of the file) at `frame`. */
void mv_model_pose(MvModel* m, int set, float frame);
/* Box around the joints of the current pose (their world positions; cheap, used by the follow camera). 0 when there is no pose yet. */
int mv_model_pose_bounds(MvModel* m, float bmin[3], float bmax[3]);
/* Draws the model with the view's camera. Call between aurora_begin_frame and aurora_end_frame. */
void mv_model_draw(MvModel* m, const MvView* v);
/* Draws a ground grid (no model needed). */
void mv_draw_clear(const MvView* v);

/* ---- textures ---------------------------------------------------------------------------------------------------------- */

/* A decoded image (RGBA8, top row first). */
typedef struct MvImage {
    int w, h;
    int format;        /* GXTexFmt of the source */
    uint8_t* rgba;     /* w * h * 4, malloc'd */
} MvImage;

/* Decodes one GX texture (the big-endian texel data of a TPL image or of an HSD ImageDesc) at mip level 0. `pal` is the
 * big-endian palette (n_pal entries of `pal_fmt`: 0 IA8, 1 RGB565, 2 RGB5A3) for the C4/C8/C14X2 formats. 0 on failure. */
int mv_gx_decode(const uint8_t* data, size_t avail, int w, int h, int fmt, const uint8_t* pal, int n_pal, int pal_fmt, MvImage* out);
void mv_image_free(MvImage* im);

/* PNG with real compression, RGBA8. Returns 0 on failure. */
int mv_png_write(const char* path, const uint8_t* rgba, int w, int h);

/* ---- TPL files ----------------------------------------------------------------------------------------------------------- */

/* Number of images of a TPL entry and the image `i` decoded (reads the member from the disc). */
typedef struct MvTpl MvTpl;
MvTpl* mv_tpl_load(MvDisc* disc, const MvEntry* e, char* err, int err_size);
void mv_tpl_free(MvTpl* t);
int mv_tpl_count(const MvTpl* t);
int mv_tpl_image(const MvTpl* t, int i, MvImage* out);

/* ---- export ------------------------------------------------------------------------------------------------------------- */

typedef struct MvExportStats {
    int nodes, meshes, prims, verts, tris, materials, textures, skins, animations;
    int skinned_prims, shape_prims_skipped, unsupported_prims;
    int dropped_weights;      /* envelopes with more than four joints */
    float skin_bind_error;    /* max |jointWorld * inverseBind - I| of the joints a vertex uses, in the rest pose */
    int rest_differs;         /* nodes whose HSD rest matrix is not the plain translation/rotation/scale of the file (IK joints, classical scaling): exported from HSD's matrices */
    int bind_pose_mismatch;   /* skinned primitives whose joints are not at their bind pose in the file's rest pose */
    int right_matrix_prims;   /* envelope pobjs under a joint that is not the skeleton root: the matrix HSD adds is baked at the rest pose */
    int anim_clips;           /* animation clips written */
} MvExportStats;

typedef struct MvExportOptions {
    int animations;           /* write the animation sets as baked glTF animations */
    int bake_fps;             /* samples per second of game time (the game runs 30 frames a second) */
} MvExportOptions;

/* Writes `<dir>/<base>.gltf`, `<base>.bin` and `<base>_tex<N>.png` for the model. Returns 0 and a message on failure. */
int mv_export_gltf(MvModel* m, const char* dir, const char* base, const MvExportOptions* opt, MvExportStats* st, char* err, int err_size);
/* Writes all the model's distinct textures as PNG ("<dir>/<base>_tex<N>.png"), returns how many. */
int mv_export_textures(MvModel* m, const char* dir, const char* base);

int mv_mkdir(const char* dir);

#ifdef __cplusplus
}
#endif

#endif
