/* Model viewer and extractor, private: the loaded model's state, shared by mv_model.c and mv_export.c. */
#ifndef MV_MODEL_PRIV_H
#define MV_MODEL_PRIV_H

#include "mv_scene.h"

struct MvModel {
    MvEntry entry;
    uint8_t* raw;            /* the archive's bytes, big-endian, kept: the converted structs point into it */
    size_t raw_size;
    DatCtx* ctx;
    SceneData* scene;
    int anim_len[MV_MAX_SETS];
    MvModelInfo info;
    MvScene* sc;             /* the neutral scene (built at load) */
    /* runtime (needs mv_gfx_init) */
    HSD_JObj* root;
    int cur_set;
    int rate_zero;
};

/* Largest difference between the exporter's rest-pose world matrices and the ones HSD computes for the same joints (needs mv_gfx_init). */
float mv_model_check_world(MvModel* m, int* worst_node);

/* One baked animation clip of an animation set: for each sample, each node's translation (3), rotation quaternion (4) and scale (3). */
typedef struct MvAnimClip {
    int set;
    int n_frames;     /* samples */
    float fps;        /* samples per second of game time */
    float* trs;       /* n_frames * n_nodes * 10 */
} MvAnimClip;

/* Samples the animation sets of the model with the game's HSD animation code (needs mv_gfx_init). Returns the clips (free with
 * mv_anim_clips_free), or NULL. `fps` samples per second of game time (the game steps one frame per 1/30 s). */
MvAnimClip* mv_model_bake(MvModel* m, int fps, int* n_clips);
void mv_anim_clips_free(MvAnimClip* c, int n);

#endif
