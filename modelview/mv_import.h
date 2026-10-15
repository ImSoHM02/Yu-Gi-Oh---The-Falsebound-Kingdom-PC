/*
 * Model import: a glTF (as fk_modelview exports it, edited in Blender) back into the game's model archive, on the donor's
 * skeleton and animations; and the archive round trip that proves the writer. See port/docs/model-import.md.
 */
#ifndef MV_IMPORT_H
#define MV_IMPORT_H

#include "mv_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MvRoundtrip {
    uint32_t file_size;
    int blocks, pointers;
    int tail_zero;          /* the record is zero after the archive (MONSTER.MRG slots) */
    int identical;          /* written back in the original layout: byte for byte */
    uint32_t first_diff, written_size;
    int moved_relocs_ok;    /* every block moved: every relocation right */
    int moved_equivalent;   /* ... and the converter decodes the same model */
    char msg[200];
} MvRoundtrip;

int mv_roundtrip_entry(MvDisc* disc, const MvEntry* e, MvRoundtrip* r);
int mv_scene_equal(const MvModel* a, const MvModel* b, char* why, int why_size);

typedef struct MvImportOptions {
    int tex_format;          /* -1 automatic (CMPR for opaque, RGB5A3 with alpha), else a GXTexFmt (14 CMPR, 5 RGB5A3, 6 RGBA8) */
    int keep_matanim;        /* keep the material animations of joints whose meshes are replaced (they apply by DObj order) */
    int pos_s16;             /* 1 = positions as 16-bit fixed point (smaller), 0 = float, -1 automatic (float unless over the cap) */
    uint32_t size_cap;       /* refuse an archive larger than this (0x80000 for MONSTER.MRG records) */
} MvImportOptions;

typedef struct MvImportReport {
    int meshes, prims, verts, tris, dobjs, pobjs, materials_reused, materials_new, textures_reused, textures_new;
    int envelopes, rigid_prims, skinned_prims;
    int dropped_blocks;
    int matanim_dropped;     /* joints whose material animation was detached */
    uint32_t old_size, new_size;
    float max_weight_drop;   /* the largest weight a vertex lost to the GX limits (0 = none) */
    char log[4096];          /* warnings, one per line */
} MvImportReport;

/* Imports `gltf_path` onto the donor model `donor` (loaded with mv_model_load; its MvScene gives the joint numbering the exporter
 * used). Returns the new archive (malloc'd, `*out_size` bytes) or NULL and a message in `err` (what cannot be imported). */
uint8_t* mv_import_gltf(MvModel* donor, const char* gltf_path, const MvImportOptions* opt, size_t* out_size, MvImportReport* rep, char* err,
                        int err_size);

#ifdef __cplusplus
}
#endif

#endif
