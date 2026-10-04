/*
 * Port shim over Aurora's <dolphin/gx/GXEnum.h>: the SDK's GXTevClampMode
 * (GX_TC_*) is missing from Aurora; HSD's texp.h/tobj.c/shadow.c use it.
 */
#ifndef PORT_DOLPHIN_GX_GXENUM_H
#define PORT_DOLPHIN_GX_GXENUM_H

#include_next <dolphin/gx/GXEnum.h>

typedef enum _GXTevClampMode {
    GX_TC_LINEAR,
    GX_TC_GE,
    GX_TC_EQ,
    GX_TC_LE,
    GX_MAX_TEVCLAMPMODE
} GXTevClampMode;

#endif
