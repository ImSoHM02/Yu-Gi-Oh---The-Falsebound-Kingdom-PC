/*
 * Port shim over Aurora's <dolphin/gx.h>: the places where the decomp's
 * (Melee-derived, original Dolphin SDK) GX API differs from Aurora's.
 *
 *  - GXSetArray(attr, base, stride): Aurora's PC build needs the array size and
 *    an endianness flag (the draw happens later, on another thread, from the
 *    recorded pointer). HSD's vertex descriptor lists carry neither, so the call
 *    is routed to port_GXSetArray, which looks the size up (see port/src).
 *  - GXTevClampMode lives in the GXEnum.h shim.
 */
#ifndef PORT_DOLPHIN_GX_H
#define PORT_DOLPHIN_GX_H

#include_next <dolphin/gx.h>

#ifdef __cplusplus
extern "C" {
#endif

void port_GXSetArray(GXAttr attr, const void* base, u8 stride);

#ifdef __cplusplus
}
#endif

#define GXSetArray(attr, base, stride) port_GXSetArray((attr), (base), (stride))

#endif
