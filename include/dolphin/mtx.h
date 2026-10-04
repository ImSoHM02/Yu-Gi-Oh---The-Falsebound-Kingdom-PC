/*
 * Port shim: Aurora's <dolphin/mtx.h> plus the Melee-derived type aliases the
 * decomp code uses. The decomp's own include/dolphin/mtx.h declares
 * `Vec, Vec3, Point3d` as one struct and has Vec2/IntVec/S8Vec/S32Vec; Aurora
 * only has Vec, Point3d and S16Vec.
 */
#ifndef PORT_DOLPHIN_MTX_H
#define PORT_DOLPHIN_MTX_H

#include_next <dolphin/mtx.h>

typedef Vec Vec3;

typedef struct {
    f32 x, y;
} Vec2, *Vec2Ptr, Point2d, *Point2dPtr;

typedef struct {
    s8 x;
    s8 y;
    s8 z;
} S8Vec, S8Vec3, *S8VecPtr, *S8Vec3Ptr;

typedef S16Vec S16Vec3, *S16Vec3Ptr;

typedef struct {
    s32 x;
    s32 y;
    s32 z;
} S32Vec, S32Vec3, IntVec3, *S32VecPtr, *S32Vec3Ptr, *IntVec3Ptr;

typedef struct {
    s32 x, y;
} S32Vec2, IntVec2, *S32Vec2Ptr, *IntVec2Ptr;

#endif
