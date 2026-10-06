/*
 * Port shim over Aurora's <dolphin/vi.h>: the SDK macro VIPadFrameBufferWidth
 * (video.c's XFB size) is missing from Aurora.
 */
#ifndef PORT_DOLPHIN_VI_H
#define PORT_DOLPHIN_VI_H

#include_next <dolphin/vi.h>

#define VIPadFrameBufferWidth(width) ((u16)(((u16)(width) + 15) & ~15))

#endif
