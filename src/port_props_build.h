/*
 * Props (port/docs/props.md): the combined model of one prop group, built as one big-endian HSD archive from the archives of its
 * assets. Pure byte work: no game state, no disc access (the caller reads the assets). The game then loads the result like any
 * scenery piece (model_scene_load_done -> model_parse_archive -> port_HSD_ArchiveParse), so the converter, the extents and the
 * lifetime rules of model_host.c apply unchanged.
 *
 * The archive holds every asset's data block once, then for each prop one model set per model set of its asset: a wrapper joint
 * carrying the prop's transform whose child is the asset's root joint (shared by every copy), and wrapper animation joints whose
 * children are the asset's first animation set (the set the game plays for a scenery piece). A prop with a `part` gets a copy of the
 * joint path from the root to the joint that holds that mesh (DObj), the last copy holding a one-element copy of the DObj description
 * (its material and geometry shared). A public symbol `props_group` marks the archive (port_model_scene_is_props).
 */
#ifndef PORT_PROPS_BUILD_H
#define PORT_PROPS_BUILD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_PROPS_MARKER "props_group"

/* What a scenery archive offers as a prop: its model sets, meshes and the animation set the game would play. */
typedef struct PortPropAssetInfo {
    int model_sets;
    int joints;
    int dobjs;     /* meshes (DObjs), numbered in draw-tree order: model set 0 first, a joint's own DObjs, then its children depth first */
    int anim_set;  /* the first animation set with frames (what a scenery slot plays), -1 = none */
    int has_refs;  /* envelopes, constraints or instance joints (references resolved through HSD's ID table) */
    int anim_refs; /* joint animations that name a joint by its description (HSD_AObjDesc.obj_id) */
    uint32_t dl_bytes; /* display-list bytes of all its meshes: about the vertex bytes one copy puts into Aurora's per-frame
                        * buffers every frame it is drawn */
} PortPropAssetInfo;

/* Reads an asset's header and trees. 1 = usable as a prop; 0 with a reason. */
int port_props_asset_info(const uint8_t* bytes, uint32_t size, PortPropAssetInfo* info, char* why, size_t why_size);

/* Can mesh `part` of the asset stand alone? 1 = yes, and *dl_bytes (if not NULL) = the display-list bytes of that mesh; 0 with a
 * reason (no such mesh, a skinned mesh, a mesh under an IK joint ...). */
int port_props_part_ok(const uint8_t* bytes, uint32_t size, int part, uint32_t* dl_bytes, char* why, size_t why_size);

typedef struct PortPropBuildItem {
    int asset;        /* index into the assets */
    int part;         /* -1 = the whole asset */
    float pos[3];     /* in the model units of the slot (the caller divides by the map's scale on a stage) */
    float rot[3];     /* radians, XYZ as HSD joints (T * Rz * Ry * Rx * S) */
    float scale[3];
} PortPropBuildItem;

typedef struct PortPropBuildAsset {
    const uint8_t* bytes;
    uint32_t size;
} PortPropBuildAsset;

/* Builds the group's archive into a malloc'd buffer (*out, *out_size). 1 = built; 0 with a reason (nothing allocated). */
int port_props_build(const PortPropBuildAsset* assets, int n_assets, const PortPropBuildItem* items, int n_items, uint8_t** out,
                     uint32_t* out_size, char* why, size_t why_size);

#ifdef __cplusplus
}
#endif

#endif
