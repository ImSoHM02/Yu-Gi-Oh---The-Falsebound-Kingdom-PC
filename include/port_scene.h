/*
 * The `scene_data` object of a model archive as the archives store it.
 *
 * The decomp's SceneData (include/game/model.h) lists the two members the game reads,
 * `models` and `camera`. Every one of the 601 model archives on the disc stores four
 * pointers there (scene_data is 16 bytes: HAL's scene description), the other two being
 * a NULL-terminated array of light sets and a fog set. Nothing in the game reads them.
 * This type exists so the loader can describe, and so account for, the relocations they
 * carry (see port/docs/dat-generator.md); its first two members have the host layout of
 * SceneData's, so a pointer to it can be passed where the game wants a SceneData*.
 *
 * The animation lists of lights and fog (`anim`) were not worked out: archives hold them
 * for 83 light sets and 10 fog sets, and their contents are reported as unexplained
 * pointers.
 */
#ifndef PORT_SCENE_H
#define PORT_SCENE_H

#include <dat_macros.h>
#include <game/model.h>
#include <sysdolphin/baselib/fog.h>
#include <sysdolphin/baselib/lobj.h>

typedef struct PortLightSet {
    HSD_LightDesc* light;
    void* anim DAT_UNTYPED;   /* light animation lists: not worked out */
} PortLightSet;

typedef struct PortFogSet {
    HSD_FogDesc* fog;
    void* anim DAT_UNTYPED;   /* fog animation list: not worked out */
} PortFogSet;

typedef struct PortSceneData {
    ModelSetDesc** models DAT_TERMINATED(0);
    SceneCamera* camera;
    PortLightSet** lights DAT_TERMINATED(0);
    PortFogSet* fog;
} PortSceneData;

#endif
