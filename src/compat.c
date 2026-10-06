/*
 * Port-side glue for the places where the decomp's SDK/CodeWarrior assumptions
 * meet the host. Spike quality: each function says what the real version needs.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>

#include <dolphin/types.h>
#include <dolphin/gx.h>
#include <dolphin/card.h>

#include "dat_convert.h"

#undef GXSetArray
#undef CARDInit

/*
 * CodeWarrior __frsqrte: PowerPC reciprocal square root *estimate* (12 bits).
 * src/game/math.c refines it with three Newton steps, so a true rsqrt gives the
 * same converged result to float precision; bit-exact replay would need the
 * hardware's table.
 */
double __frsqrte(double x)
{
    return 1.0 / sqrt(x);
}

/* ---- GX vertex arrays ---------------------------------------------------- */

/*
 * Aurora's GXSetArray needs (size, little-endian flag); HSD only passes (attr, base, stride).
 * Vertex arrays that come out of a model archive stay in the archive's byte order (big-endian,
 * the GPU path reads them as the console does) and the archive loader (dat_convert) records how
 * far each one extends (dat_blob_extent: up to the next thing the archive points at; checked
 * against the display lists of every model on the disc by `archive_test --check-extents`).
 * An array that is not one of those (built by game code at run time, which would be host order)
 * is not known here: it keeps the spike's guess of 64 KiB, little-endian. UNVERIFIED: nothing
 * has drawn through Aurora yet.
 */
void port_GXSetArray(GXAttr attr, const void* base, u8 stride)
{
    size_t extent = dat_blob_extent(base);

    if (extent != 0) {
        GXSetArray(attr, base, (u32)extent, stride, false);
    } else {
        GXSetArray(attr, base, 0x10000u, stride, true);
    }
}

void port_CARDInit(void)
{
    CARDInit("GYFE", "A4");
}
